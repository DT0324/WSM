#include "wsm/services.hpp"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <functiondiscoverykeys_devpkey.h>
#include <wrl/client.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <thread>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "user32.lib")

namespace wsm::services {

using Microsoft::WRL::ComPtr;

namespace {
std::string wide_to_utf8(const wchar_t* s) {
    if (!s || !*s) return {};
    int len = WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr);
    if (len <= 1) return {};
    std::string out(static_cast<size_t>(len - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), len, nullptr, nullptr);
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return {};
    std::wstring out(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
    return out;
}
} // namespace

// ============================================================================
// ClipboardBridge
// ============================================================================
// Windows' clipboard is open in one program at a time, and the program that just copied, Windows'
// clipboard history and clipboard managers all open it right after a change. One try lost the
// text in either direction ("can't copy-paste between Windows and WSM", issue #163): try for up
// to a second.
static bool open_clipboard_retry(HWND hwnd) {
    for (int i = 0; i < 40; ++i) {
        if (OpenClipboard(hwnd)) return true;
        Sleep(25);
    }
    return false;
}

struct ClipboardBridge::Impl {
    TextCallback on_change;
    std::atomic<bool> running{false};
    std::atomic<bool> enabled{true};
    std::atomic<DWORD> own_sequence{0};   // the clipboard as set_host_text left it
    DWORD read_sequence = 0;
    // WSM used to open the clipboard the moment anything was copied, and a paste (or the copying
    // program itself) that needed it just then got nothing (#338). Windows' programs come first: read
    // it once it has been left alone for a second, or as soon as a Mac window gets the focus.
    static constexpr UINT_PTR kReadTimer = 1;
    static constexpr UINT kReadDelayMs = 1000;
    static constexpr UINT WM_FLUSH = WM_APP + 1;

    void read_clipboard() {
        if (!enabled.load() || !on_change) return;
        const DWORD now = GetClipboardSequenceNumber();
        if (now == read_sequence || now == own_sequence.load()) return;
        // Both without opening it. Password managers mark what must not be passed on.
        static const UINT private_format = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
        if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || IsClipboardFormatAvailable(private_format)) { read_sequence = now; return; }
        if (!OpenClipboard(hwnd)) { SetTimer(hwnd, kReadTimer, 200, nullptr); return; }
        std::string text;
        bool got = false;
        if (HANDLE data = GetClipboardData(CF_UNICODETEXT)) {
            if (auto* psz = static_cast<const wchar_t*>(GlobalLock(data))) {
                text = wide_to_utf8(psz);
                got = true;
                GlobalUnlock(data);
            }
        }
        CloseClipboard();
        read_sequence = now;
        if (got) on_change(text);
    }
    HWND hwnd = nullptr;
    std::thread thread;

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self && msg == WM_CLIPBOARDUPDATE) {
            SetTimer(hwnd, kReadTimer, kReadDelayMs, nullptr);   // starts over at every change
            return 0;
        }
        if (self && ((msg == WM_TIMER && wParam == kReadTimer) || msg == WM_FLUSH)) {
            KillTimer(hwnd, kReadTimer);
            self->read_clipboard();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
};

ClipboardBridge::ClipboardBridge() : impl_(std::make_unique<Impl>()) {}
ClipboardBridge::~ClipboardBridge() { stop(); }

bool ClipboardBridge::start(TextCallback on_host_clipboard_change) {
    if (impl_->running.load()) return true;
    impl_->on_change = std::move(on_host_clipboard_change);
    std::atomic<bool> ready{false};

    impl_->thread = std::thread([this, &ready]() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = Impl::WndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"WsmClipboardMonitorClass";
        RegisterClassExW(&wc);

        impl_->hwnd = CreateWindowExW(
            0, L"WsmClipboardMonitorClass", L"WsmClip", 0,
            0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr
        );
        SetWindowLongPtrW(impl_->hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl_.get()));
        AddClipboardFormatListener(impl_->hwnd);
        impl_->running.store(true);
        ready.store(true);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (impl_->hwnd) {
            RemoveClipboardFormatListener(impl_->hwnd);
            DestroyWindow(impl_->hwnd);
            impl_->hwnd = nullptr;
        }
        impl_->running.store(false);
    });

    while (!ready.load()) Sleep(1);
    return true;
}

void ClipboardBridge::stop() {
    if (!impl_->running.load()) return;
    if (impl_->hwnd) PostMessageW(impl_->hwnd, WM_QUIT, 0, 0);
    if (impl_->thread.joinable()) impl_->thread.join();
}

void ClipboardBridge::flush() {
    if (impl_->hwnd) PostMessageW(impl_->hwnd, Impl::WM_FLUSH, 0, 0);
}
void ClipboardBridge::set_enabled(bool on) { impl_->enabled.store(on); }
bool ClipboardBridge::enabled() const { return impl_->enabled.load(); }

bool ClipboardBridge::set_host_text(const std::string& utf8_text) {
    if (!impl_->enabled.load()) return false;
    std::wstring w = utf8_to_wide(utf8_text);
    if (!open_clipboard_retry(impl_->hwnd)) return false;
    EmptyClipboard();
    size_t bytes = (w.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        CloseClipboard();
        return false;
    }
    void* dst = GlobalLock(hMem);
    std::memcpy(dst, w.c_str(), bytes);
    GlobalUnlock(hMem);
    if (!SetClipboardData(CF_UNICODETEXT, hMem)) {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    impl_->own_sequence.store(GetClipboardSequenceNumber());
    return true;
}

std::string ClipboardBridge::get_host_text() const {
    if (!open_clipboard_retry(nullptr)) return {};
    std::string res;
    HANDLE hData = GetClipboardData(CF_UNICODETEXT);
    if (hData) {
        auto* psz = static_cast<const wchar_t*>(GlobalLock(hData));
        if (psz) {
            res = wide_to_utf8(psz);
            GlobalUnlock(hData);
        }
    }
    CloseClipboard();
    return res;
}

// ============================================================================
// WasapiAudioBridge
// ============================================================================
struct WasapiAudioBridge::Impl {
    bool initialized = false;
    bool com_inited = false;
    uint32_t sample_rate = 48000;
    uint16_t channels = 2;
    uint32_t buffer_frames = 0;
    std::string device_name;

    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioClient> audio_client;
    ComPtr<IAudioRenderClient> render_client;
    std::mutex mutex;
};

WasapiAudioBridge::WasapiAudioBridge() : impl_(std::make_unique<Impl>()) {}
WasapiAudioBridge::~WasapiAudioBridge() { shutdown(); }

bool WasapiAudioBridge::initialize(uint32_t sample_rate, uint16_t channels) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->initialized) return true;

    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(hr)) impl_->com_inited = true;

    hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                          IID_PPV_ARGS(&impl_->enumerator));
    if (FAILED(hr)) return false;

    hr = impl_->enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &impl_->device);
    if (FAILED(hr)) return false;

    ComPtr<IPropertyStore> props;
    if (SUCCEEDED(impl_->device->OpenPropertyStore(STGM_READ, &props))) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(props->GetValue(PKEY_Device_FriendlyName, &pv)) && pv.vt == VT_LPWSTR) {
            impl_->device_name = wide_to_utf8(pv.pwszVal);
        }
        PropVariantClear(&pv);
    }

    hr = impl_->device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                 reinterpret_cast<void**>(impl_->audio_client.GetAddressOf()));
    if (FAILED(hr)) return false;

    WAVEFORMATEX* mix_fmt = nullptr;
    hr = impl_->audio_client->GetMixFormat(&mix_fmt);
    if (FAILED(hr) || !mix_fmt) return false;

    impl_->sample_rate = mix_fmt->nSamplesPerSec;
    impl_->channels = mix_fmt->nChannels;
    (void)sample_rate;
    (void)channels;

    // 20ms low-latency shared-mode buffer
    REFERENCE_TIME duration = 200000;
    hr = impl_->audio_client->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, duration, 0, mix_fmt, nullptr);
    CoTaskMemFree(mix_fmt);
    if (FAILED(hr)) return false;

    impl_->audio_client->GetBufferSize(&impl_->buffer_frames);
    hr = impl_->audio_client->GetService(IID_PPV_ARGS(&impl_->render_client));
    if (FAILED(hr)) return false;

    hr = impl_->audio_client->Start();
    if (FAILED(hr)) return false;

    impl_->initialized = true;
    return true;
}

void WasapiAudioBridge::shutdown() {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->audio_client) impl_->audio_client->Stop();
    impl_->render_client.Reset();
    impl_->audio_client.Reset();
    impl_->device.Reset();
    impl_->enumerator.Reset();
    if (impl_->com_inited) {
        CoUninitialize();
        impl_->com_inited = false;
    }
    impl_->initialized = false;
}

bool WasapiAudioBridge::write_float_pcm(const float* interleaved_samples, uint32_t frame_count) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (!impl_->initialized || !interleaved_samples || frame_count == 0) return false;

    UINT32 padding = 0;
    if (FAILED(impl_->audio_client->GetCurrentPadding(&padding))) return false;
    UINT32 avail = impl_->buffer_frames - padding;
    if (avail == 0) return false;

    UINT32 to_write = (frame_count < avail) ? frame_count : avail;
    BYTE* dst = nullptr;
    if (FAILED(impl_->render_client->GetBuffer(to_write, &dst))) return false;
    std::memcpy(dst, interleaved_samples, static_cast<size_t>(to_write) * impl_->channels * sizeof(float));
    impl_->render_client->ReleaseBuffer(to_write, 0);
    return true;
}

std::string WasapiAudioBridge::device_name() const { return impl_->device_name; }
bool WasapiAudioBridge::is_initialized() const noexcept { return impl_->initialized; }

// ============================================================================
// SharedFolderManager
// ============================================================================
bool SharedFolderManager::add_mapping(const SharedFolderMapping& mapping, std::string& err) {
    if (mapping.id.empty() || mapping.host_path.empty()) {
        err = "Mapping id and host_path are required.";
        return false;
    }
    std::error_code ec;
    auto canon = std::filesystem::weakly_canonical(mapping.host_path, ec);
    if (ec) {
        err = "Invalid host_path: " + ec.message();
        return false;
    }
    // Security rule: never allow mapping the entire system drive root
    std::string s = canon.string();
    if (s == "C:\\" || s == "c:\\") {
        err = "Mapping the entire C:\\ system drive is disallowed by WSM security policy.";
        return false;
    }
    for (const auto& m : mappings_) {
        if (m.id == mapping.id) {
            err = "Duplicate mapping id: " + mapping.id;
            return false;
        }
    }
    SharedFolderMapping clean = mapping;
    clean.host_path = s;
    mappings_.push_back(std::move(clean));
    return true;
}

bool SharedFolderManager::remove_mapping(const std::string& id) {
    for (auto it = mappings_.begin(); it != mappings_.end(); ++it) {
        if (it->id == id) {
            mappings_.erase(it);
            return true;
        }
    }
    return false;
}

std::vector<SharedFolderMapping> SharedFolderManager::list() const { return mappings_; }

bool SharedFolderManager::resolve_safe_host_path(const std::string& mapping_id,
                                                 const std::string& rel_path,
                                                 std::string& out_path) const {
    for (const auto& m : mappings_) {
        if (m.id != mapping_id) continue;
        std::error_code ec;
        auto base = std::filesystem::weakly_canonical(m.host_path, ec);
        if (ec) return false;
        auto combined = std::filesystem::weakly_canonical(base / rel_path, ec);
        if (ec) return false;
        std::string b = base.string();
        std::string c = combined.string();
        if (c.size() >= b.size() && c.compare(0, b.size(), b) == 0) {
            out_path = c;
            return true;
        }
        return false; // Path traversal blocked
    }
    return false;
}

} // namespace wsm::services

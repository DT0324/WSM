#pragma once
// Which part of the Windows drives macOS gets at ~/Windows (#337): everything, or only the folders
// the user picked, and optionally read-only. WebDavServer applies it to every request, so nothing
// inside macOS can get around it.
#include <windows.h>
#include <istream>
#include <string>
#include <vector>

namespace wsm::runtime {

struct ShareScope {
    enum class Access { None, Through, Inside };   // Through: a folder on the way to a shared one
    bool all = true;
    bool read_only = false;
    std::vector<std::wstring> folders;             // used when !all; full paths, "D:\" for a drive

    // The path as Windows resolves it (trailing dots and spaces, "..", "/"), without the last '\'.
    static std::wstring normal(const std::wstring& path) {
        wchar_t buf[32768];
        const DWORD n = GetFullPathNameW(path.c_str(), 32768, buf, nullptr);
        std::wstring p = n > 0 && n < 32768 ? std::wstring(buf, n) : std::wstring();
        while (!p.empty() && p.back() == L'\\') p.pop_back();
        return p;
    }
    // `path` is `folder` or lies in it.
    static bool within(const std::wstring& path, const std::wstring& folder) {
        return !folder.empty() && path.size() >= folder.size() &&
               CompareStringOrdinal(path.c_str(), static_cast<int>(folder.size()), folder.c_str(),
                                    static_cast<int>(folder.size()), TRUE) == CSTR_EQUAL &&
               (path.size() == folder.size() || path[folder.size()] == L'\\');
    }
    Access access(const std::wstring& path) const {
        if (all) return Access::Inside;
        const std::wstring p = normal(path);
        if (p.empty()) return Access::None;
        Access best = Access::None;
        for (const auto& f : folders) {
            const std::wstring folder = normal(f);
            if (within(p, folder)) return Access::Inside;
            if (within(folder, p)) best = Access::Through;
        }
        return best;
    }
    // A shared folder itself: macOS may change what is in it, not remove or rename it.
    bool is_shared_folder(const std::wstring& path) const {
        if (all) return false;
        const std::wstring p = normal(path);
        for (const auto& f : folders) if (within(p, normal(f)) && within(normal(f), p)) return true;
        return false;
    }

    // runtime\config\share-scope.txt, UTF-8.
    static ShareScope load(std::istream& in) {
        ShareScope s;
        for (std::string line; std::getline(in, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (line == "mode=selected") s.all = false;
            else if (line == "read-only=on") s.read_only = true;
            else if (line.rfind("folder=", 0) == 0) {
                const std::string u = line.substr(7);
                std::wstring w(u.size(), L'\0');
                w.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, u.c_str(), static_cast<int>(u.size()), w.data(), static_cast<int>(w.size()))));
                if (!w.empty()) s.folders.push_back(w);
            }
        }
        return s;
    }
    static std::string utf8(const std::wstring& w) {
        std::string u(w.size() * 3, '\0');
        u.resize(static_cast<size_t>(w.empty() ? 0 : WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), u.data(), static_cast<int>(u.size()), nullptr, nullptr)));
        return u;
    }
    std::string text() const {
        std::string out = std::string("mode=") + (all ? "all" : "selected") + "\nread-only=" + (read_only ? "on" : "off") + "\n";
        for (const auto& f : folders) out += "folder=" + utf8(f) + "\n";
        return out;
    }
};

} // namespace wsm::runtime

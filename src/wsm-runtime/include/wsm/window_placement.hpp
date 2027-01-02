#pragma once
// Where Mac app windows open when the PC has more than one monitor, and which ones were left on a
// monitor that is gone. Plain geometry (no Windows calls), so the tests can cover every layout.
#include <algorithm>
#include <cstdlib>
#include <istream>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace wsm::runtime {

struct Area {
    int left = 0, top = 0, right = 0, bottom = 0;
    bool contains(int x, int y) const { return x >= left && x < right && y >= top && y < bottom; }
    bool operator==(const Area& o) const { return left == o.left && top == o.top && right == o.right && bottom == o.bottom; }
};
// `full`: the whole monitor; `work`: without the taskbar.
struct Monitor {
    Area full, work;
    bool operator==(const Monitor& o) const { return full == o.full && work == o.work; }
};

// Settings > Open Mac apps on. runtime\config\open-on; no file: Pointer.
enum class OpenOn { Pointer, Main, Last };
inline OpenOn open_on_of(const std::string& s) { return s == "main" ? OpenOn::Main : s == "last" ? OpenOn::Last : OpenOn::Pointer; }
inline const char* open_on_name(OpenOn o) { return o == OpenOn::Main ? "main" : o == OpenOn::Last ? "last" : "pointer"; }

// Moves the position (x, y) of a w x h window into the area; a window too big for it keeps its top
// left corner inside, where the title bar is.
inline std::pair<int, int> keep_inside(int x, int y, int w, int h, const Area& a) {
    if (x + w > a.right) x = a.right - w;
    if (y + h > a.bottom) y = a.bottom - h;
    return {std::max(x, a.left), std::max(y, a.top)};
}

// Windows position minus runtime position for an app's first window: the same place on the monitor
// as on the Mac's screen, kept inside its work area.
inline std::pair<int, int> first_offset(int x, int y, int w, int h, const Monitor& m) {
    const auto p = keep_inside(m.full.left + x, m.full.top + y, w, h, m.work);
    return {p.first - x, p.second - y};
}

// Whether the user can still reach a window's title bar: a piece of it at least 60 wide is on a monitor.
inline bool title_reachable(int x, int y, int w, const std::vector<Monitor>& monitors) {
    for (const auto& m : monitors) {
        const int from = std::max(x, m.full.left), to = std::min(x + w, m.full.right);
        if (y >= m.full.top - 4 && y + 12 < m.full.bottom && to - from >= std::min(60, w)) return true;
    }
    return false;
}

// The monitor nearest to a point.
inline const Monitor* nearest_monitor(int x, int y, const std::vector<Monitor>& monitors) {
    const Monitor* best = nullptr;
    long long best_d = 0;
    for (const auto& m : monitors) {
        const long long dx = x < m.full.left ? m.full.left - x : x >= m.full.right ? x - m.full.right + 1 : 0;
        const long long dy = y < m.full.top ? m.full.top - y : y >= m.full.bottom ? y - m.full.bottom + 1 : 0;
        const long long d = dx * dx + dy * dy;
        if (!best || d < best_d) { best = &m; best_d = d; }
    }
    return best;
}

// Windows parks a minimized window at (-32000, -32000); reject parked coordinates.
inline bool valid_window_move_coords(int x, int y) noexcept { return x > -10000 && y > -10000; }

// Consistent >2 pt tolerance across all four edges when dragging a guest window to target bounds.
inline bool should_drag_edge(int current, int target, bool grow, bool is_start_edge) noexcept {
    if (std::abs(current - target) <= 2) return false;
    return is_start_edge ? ((target < current) == grow) : ((target > current) == grow);
}

inline bool is_native_fullscreen_rect(int x, int y, int w, int h, int screen_w, int screen_h) noexcept {
    return screen_w > 0 && screen_h > 0 && x == 0 && y == 0 && w >= screen_w && h >= screen_h;
}

inline bool is_place_generation_current(unsigned long long active_gen, unsigned long long request_gen) noexcept {
    return request_gen == 0 || active_gen == request_gen;
}

// Where each app's window was last (Windows points), one "x y bundle" per line.
inline std::map<std::string, std::pair<int, int>> load_places(std::istream& in) {
    std::map<std::string, std::pair<int, int>> places;
    int x = 0, y = 0;
    std::string bundle;
    while (places.size() < 500 && in >> x >> y >> bundle) places[bundle] = {x, y};
    return places;
}
inline std::string places_text(const std::map<std::string, std::pair<int, int>>& places) {
    std::string out;
    for (const auto& [bundle, p] : places)
        out += std::to_string(p.first) + " " + std::to_string(p.second) + " " + bundle + "\n";
    return out;
}

} // namespace wsm::runtime

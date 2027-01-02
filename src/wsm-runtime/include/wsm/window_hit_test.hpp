#pragma once
// Scale-aware traffic-light button scanning and hit-testing for streamed macOS windows.
// Pure pixel/coordinate math (no Windows calls), so tests can cover any backing scale.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace wsm::runtime {

struct TrafficLightButtons {
    int min_x = 49, min_y = 26;       // macOS minimize ("yellow") button centre, framebuffer px
    int zoom_x = 72, zoom_y = 26;     // zoom ("green") button centre, framebuffer px
    double min_scale = 1.0;           // o.scale at which min_x/min_y were recorded
    double zoom_scale = 1.0;          // o.scale at which zoom_x/zoom_y were recorded
};

struct TrafficLightScanResult {
    bool min_found = false;
    int min_x = 0, min_y = 0;
    bool zoom_found = false;
    int zoom_x = 0, zoom_y = 0;
    double scale = 1.0;
};

inline double clamp_hit_scale(double scale) noexcept {
    return std::max(0.5, scale);
}

inline int traffic_light_scan_width(double scale) noexcept {
    return std::max(1, static_cast<int>(std::lround(110.0 * clamp_hit_scale(scale))));
}

inline int traffic_light_scan_height(double scale) noexcept {
    return std::max(1, static_cast<int>(std::lround(56.0 * clamp_hit_scale(scale))));
}

inline long traffic_light_min_pixels(double scale) noexcept {
    const double s = clamp_hit_scale(scale);
    return std::max<long>(30, static_cast<long>(std::lround(30.0 * s * s)));
}

inline double traffic_light_hit_radius(double scale) noexcept {
    return 9.0 * clamp_hit_scale(scale);
}

inline TrafficLightScanResult scan_traffic_lights(
    const uint8_t* bgra, int pw, int ph, int dirty_y0, bool full, double scale) noexcept {
    const double s = clamp_hit_scale(scale);
    TrafficLightScanResult result;
    result.scale = s;
    const int scan_h = traffic_light_scan_height(s);
    const int scan_w = traffic_light_scan_width(s);
    if (!bgra || pw <= 0 || ph <= 0 || (!full && dirty_y0 >= scan_h)) {
        return result;
    }

    long long yx = 0, yy = 0, gx = 0, gy = 0;
    long yn = 0, gn = 0;
    const int y_end = std::min(ph, scan_h);
    const int x_end = std::min(pw, scan_w);
    for (int ry = 0; ry < y_end; ++ry) {
        for (int rx = 0; rx < x_end; ++rx) {
            const uint8_t* q = &bgra[(static_cast<size_t>(ry) * static_cast<size_t>(pw) + static_cast<size_t>(rx)) * 4];
            if (q[3] < 200) continue;
            if (q[2] > 220 && q[1] > 150 && q[1] < 215 && q[0] < 110) {
                yx += rx;
                yy += ry;
                ++yn;
            } else if ((q[1] > 160 && q[2] < 130 && q[0] < 130) ||
                       (q[1] > 130 && q[1] >= q[2] + 45 && q[1] >= q[0] + 45)) {
                gx += rx;
                gy += ry;
                ++gn;
            }
        }
    }

    const long min_px = traffic_light_min_pixels(s);
    if (yn > min_px) {
        result.min_found = true;
        result.min_x = static_cast<int>(yx / yn);
        result.min_y = static_cast<int>(yy / yn);
    }
    if (gn > min_px) {
        result.zoom_found = true;
        result.zoom_x = static_cast<int>(gx / gn);
        result.zoom_y = static_cast<int>(gy / gn);
    }
    return result;
}

inline void apply_traffic_light_scan(TrafficLightButtons& buttons, const TrafficLightScanResult& scan) noexcept {
    const double s = clamp_hit_scale(scan.scale);
    if (scan.min_found) {
        buttons.min_x = scan.min_x;
        buttons.min_y = scan.min_y;
        buttons.min_scale = s;
    }
    if (scan.zoom_found) {
        buttons.zoom_x = scan.zoom_x;
        buttons.zoom_y = scan.zoom_y;
        buttons.zoom_scale = s;
    }
}

inline int hit_traffic_light_button(int px, int py, double frame_scale, const TrafficLightButtons& buttons) noexcept {
    const double s = clamp_hit_scale(frame_scale);
    const double r = traffic_light_hit_radius(s);
    const double r2 = r * r;
    auto close_to = [&](int cx, int cy, double stored_scale) noexcept {
        const double factor = s / clamp_hit_scale(stored_scale);
        const double dx = static_cast<double>(px) - static_cast<double>(cx) * factor;
        const double dy = static_cast<double>(py) - static_cast<double>(cy) * factor;
        return dx * dx + dy * dy <= r2;
    };
    if (close_to(buttons.min_x, buttons.min_y, buttons.min_scale)) return 8;    // HTMINBUTTON
    if (close_to(buttons.zoom_x, buttons.zoom_y, buttons.zoom_scale)) return 9; // HTMAXBUTTON
    return 0;
}

} // namespace wsm::runtime

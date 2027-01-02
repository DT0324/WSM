#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wsm::compositor {
struct WindowViewport { float x = 0, y = 0, width = 0, height = 0; };
inline WindowViewport window_viewport(int client_w, int client_h, int source_w, int source_h, bool fullscreen) {
    if (client_w <= 0 || client_h <= 0 || source_w <= 0 || source_h <= 0) return {};
    if (!fullscreen) return {0, 0, static_cast<float>(client_w), static_cast<float>(client_h)};
    const float scale = std::min(static_cast<float>(client_w) / source_w, static_cast<float>(client_h) / source_h);
    const float w = source_w * scale, h = source_h * scale;
    return {(client_w - w) / 2, (client_h - h) / 2, w, h};
}
inline bool viewport_point(WindowViewport view, int source_w, int source_h, int& x, int& y) {
    if (view.width <= 0 || view.height <= 0 || source_w <= 0 || source_h <= 0) return false;
    const bool inside = x >= view.x && y >= view.y && x < view.x + view.width && y < view.y + view.height;
    x = std::clamp(static_cast<int>(std::floor((x - view.x) * source_w / view.width)), 0, source_w - 1);
    y = std::clamp(static_cast<int>(std::floor((y - view.y) * source_h / view.height)), 0, source_h - 1);
    return inside;
}
struct MoveGuardState {
    bool applying = false;
    bool fullscreen = false;
    bool sizing_edge = false;
    bool menu = false;
    bool scaled = false;
    bool iconic = false;
};
inline bool should_forward_move(const MoveGuardState& state) noexcept {
    return !state.applying && !state.fullscreen && !state.sizing_edge && !state.menu && !state.scaled && !state.iconic;
}
struct SizeGuardState {
    bool applying = false;
    bool in_move = false;
    bool fullscreen = false;
    bool menu = false;
    bool scaled = false;
    bool minimized = false;
};
inline bool should_forward_size(const SizeGuardState& state) noexcept {
    return !state.applying && !state.in_move && !state.fullscreen && !state.menu && !state.scaled && !state.minimized;
}
inline bool should_layout_on_update(bool window_resized, bool bounds_changed, bool fullscreen, bool scaled) noexcept {
    return window_resized || bounds_changed || (!fullscreen && !scaled);
}
struct FrameLayout {
    WindowViewport view{};
    float scale_x = 1.0f;
    float scale_y = 1.0f;
    bool clip = false;
    float clip_right = 0.0f;
    float clip_bottom = 0.0f;
};
inline FrameLayout compute_frame_layout(int client_w, int client_h, int bounds_w, int bounds_h,
                                        uint32_t surface_w, uint32_t surface_h,
                                        float drawn_scale, float frame_density,
                                        bool fullscreen, bool scaled,
                                        bool anchor_right, bool anchor_bottom) noexcept {
    if (scaled || fullscreen) {
        const int sw = surface_w ? static_cast<int>(surface_w) : bounds_w;
        const int sh = surface_h ? static_cast<int>(surface_h) : bounds_h;
        const auto view = window_viewport(client_w, client_h, sw, sh, true);
        const float sx = surface_w ? (view.width / static_cast<float>(surface_w)) : 1.0f;
        const float sy = surface_h ? (view.height / static_cast<float>(surface_h)) : 1.0f;
        return {view, sx, sy, false, 0.0f, 0.0f};
    }
    const float k = std::max(0.25f, drawn_scale);
    const float d = std::max(0.25f, frame_density);
    const float scale = k / d;
    if (client_w <= 0 || client_h <= 0) {
        return {{}, scale, scale, false, 0.0f, 0.0f};
    }
    const float nat_w = surface_w ? static_cast<float>(surface_w) * scale
                                  : (bounds_w > 0 ? static_cast<float>(bounds_w) * k : static_cast<float>(client_w));
    const float nat_h = surface_h ? static_cast<float>(surface_h) * scale
                                  : (bounds_h > 0 ? static_cast<float>(bounds_h) * k : static_cast<float>(client_h));
    WindowViewport v{0.0f, 0.0f, std::min(static_cast<float>(client_w), nat_w),
                     std::min(static_cast<float>(client_h), nat_h)};
    if (anchor_right) v.x = std::max(0.0f, static_cast<float>(client_w) - v.width);
    if (anchor_bottom) v.y = std::max(0.0f, static_cast<float>(client_h) - v.height);
    const bool clip = surface_w > 0 && surface_h > 0 &&
                      (v.width + 0.01f < nat_w || v.height + 0.01f < nat_h);
    const float clip_right = clip ? std::min(static_cast<float>(surface_w), v.width / scale) : 0.0f;
    const float clip_bottom = clip ? std::min(static_cast<float>(surface_h), v.height / scale) : 0.0f;
    return {v, scale, scale, clip, clip_right, clip_bottom};
}
template<typename Rect>
inline bool apply_or_defer_bounds(bool in_move, Rect& bounds, Rect& pending_bounds,
                                  bool& has_pending_bounds, const Rect& incoming) noexcept {
    if (in_move) {
        pending_bounds = incoming;
        has_pending_bounds = true;
        return false;
    }
    bounds = incoming;
    has_pending_bounds = false;
    return true;
}
template<typename Rect>
inline bool defer_rescale_if_moving(bool in_move, const Rect& bounds, Rect& pending_bounds,
                                    bool& has_pending_bounds) noexcept {
    if (!in_move) return false;
    if (!has_pending_bounds) {
        pending_bounds = bounds;
        has_pending_bounds = true;
    }
    return true;
}
template<typename Rect>
inline bool finish_size_move_sync(bool& in_move, bool was_sizing_edge, Rect& bounds,
                                  const Rect& pending_bounds, bool& has_pending_bounds,
                                  bool preserve_drop_origin, int32_t cur_x_pt, int32_t cur_y_pt) noexcept {
    in_move = false;
    if (was_sizing_edge) {
        has_pending_bounds = false;
        return false;
    }
    if (!has_pending_bounds) {
        if (preserve_drop_origin) {
            bounds.x = cur_x_pt;
            bounds.y = cur_y_pt;
        }
        return false;
    }
    bounds = pending_bounds;
    has_pending_bounds = false;
    if (preserve_drop_origin) {
        bounds.x = cur_x_pt;
        bounds.y = cur_y_pt;
    }
    return true;
}
}

// Regression tests for window move/size guards, aspect-preserving frame layout & move-drag deferral,
// and scale-aware traffic-light scanning & hit-testing (window_viewport.hpp, window_placement.hpp,
// window_hit_test.hpp). Pure C++20 with no Windows headers.
#include "wsm/window_hit_test.hpp"
#include "wsm/window_placement.hpp"
#include "wsm/window_viewport.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <vector>

namespace {

using namespace wsm::compositor;
using namespace wsm::runtime;

int g_checks = 0;
int g_failures = 0;
int g_cases_passed = 0;
int g_cases_total = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::cerr << "FAIL line " << __LINE__ << ": " #cond "\n";                    \
            ++g_failures;                                                                \
            return false;                                                                \
        }                                                                                \
    } while (0)

bool approx(float a, float b, float eps = 1e-3f) noexcept {
    return std::fabs(a - b) <= eps;
}

bool approx_d(double a, double b, double eps = 1e-6) noexcept {
    return std::fabs(a - b) <= eps;
}

struct TestRect {
    int32_t x = 0;
    int32_t y = 0;
    int32_t width = 0;
    int32_t height = 0;
    bool operator==(const TestRect& o) const noexcept {
        return x == o.x && y == o.y && width == o.width && height == o.height;
    }
};

void fill_bgra_circle(std::vector<uint8_t>& buf, int pw, int ph, int cx, int cy, int r,
                      uint8_t b, uint8_t g, uint8_t red, uint8_t a = 255) {
    const int r2 = r * r;
    for (int y = std::max(0, cy - r); y <= std::min(ph - 1, cy + r); ++y) {
        for (int x = std::max(0, cx - r); x <= std::min(pw - 1, cx + r); ++x) {
            const int dx = x - cx;
            const int dy = y - cy;
            if (dx * dx + dy * dy <= r2) {
                uint8_t* p = &buf[(static_cast<size_t>(y) * static_cast<size_t>(pw) + static_cast<size_t>(x)) * 4];
                p[0] = b;
                p[1] = g;
                p[2] = red;
                p[3] = a;
            }
        }
    }
}

void fill_bgra_rect(std::vector<uint8_t>& buf, int pw, int ph, int x0, int y0, int w, int h,
                    uint8_t b, uint8_t g, uint8_t red, uint8_t a = 255) {
    for (int y = std::max(0, y0); y < std::min(ph, y0 + h); ++y) {
        for (int x = std::max(0, x0); x < std::min(pw, x0 + w); ++x) {
            uint8_t* p = &buf[(static_cast<size_t>(y) * static_cast<size_t>(pw) + static_cast<size_t>(x)) * 4];
            p[0] = b;
            p[1] = g;
            p[2] = red;
            p[3] = a;
        }
    }
}

// ---------------------------------------------------------------------------
// Cut 1: WM_MOVE / WM_SIZE guards & parked-coordinate rejection
// ---------------------------------------------------------------------------

bool test_cut1_should_forward_move() {
    // Normal app window (including during a user title-bar move drag: in_move is not a blocker).
    CHECK(should_forward_move(MoveGuardState{}));

    // Each guard individually blocks forwarding.
    { MoveGuardState s{}; s.applying = true; CHECK(!should_forward_move(s)); }
    { MoveGuardState s{}; s.fullscreen = true; CHECK(!should_forward_move(s)); }
    { MoveGuardState s{}; s.sizing_edge = true; CHECK(!should_forward_move(s)); }
    { MoveGuardState s{}; s.menu = true; CHECK(!should_forward_move(s)); }
    { MoveGuardState s{}; s.scaled = true; CHECK(!should_forward_move(s)); }
    { MoveGuardState s{}; s.iconic = true; CHECK(!should_forward_move(s)); }

    // Combined guards block forwarding.
    CHECK(!should_forward_move(MoveGuardState{true, true, false, false, false, false}));
    CHECK(!should_forward_move(MoveGuardState{false, false, true, true, false, false}));
    CHECK(!should_forward_move(MoveGuardState{false, false, false, false, true, true}));
    CHECK(!should_forward_move(MoveGuardState{true, true, true, true, true, true}));
    return true;
}

bool test_cut1_should_forward_size() {
    // Normal app window allows forwarding Windows-initiated sizes (Snap/Maximize/Win+arrows).
    CHECK(should_forward_size(SizeGuardState{}));

    // Each guard individually blocks forwarding.
    { SizeGuardState s{}; s.applying = true; CHECK(!should_forward_size(s)); }
    { SizeGuardState s{}; s.in_move = true; CHECK(!should_forward_size(s)); }
    { SizeGuardState s{}; s.fullscreen = true; CHECK(!should_forward_size(s)); }
    { SizeGuardState s{}; s.menu = true; CHECK(!should_forward_size(s)); }
    { SizeGuardState s{}; s.scaled = true; CHECK(!should_forward_size(s)); }
    { SizeGuardState s{}; s.minimized = true; CHECK(!should_forward_size(s)); }

    // Combined guards block forwarding.
    CHECK(!should_forward_size(SizeGuardState{true, true, false, false, false, false}));
    CHECK(!should_forward_size(SizeGuardState{false, false, true, false, true, false}));
    CHECK(!should_forward_size(SizeGuardState{false, false, false, true, false, true}));
    CHECK(!should_forward_size(SizeGuardState{true, true, true, true, true, true}));
    return true;
}

bool test_cut1_valid_window_move_coords() {
    // Windows parked coordinates for minimized windows and boundary values <= -10000.
    CHECK(!valid_window_move_coords(-32000, -32000));
    CHECK(!valid_window_move_coords(-32000, 100));
    CHECK(!valid_window_move_coords(100, -32000));
    CHECK(!valid_window_move_coords(-10000, 0));
    CHECK(!valid_window_move_coords(0, -10000));
    CHECK(!valid_window_move_coords(-10000, -10000));
    CHECK(!valid_window_move_coords(-10001, 500));
    CHECK(!valid_window_move_coords(500, -10001));

    // Valid coordinates, including negative multi-monitor coordinates.
    CHECK(valid_window_move_coords(-9999, -9999));
    CHECK(valid_window_move_coords(-1920, 100));
    CHECK(valid_window_move_coords(-2560, -1440));
    CHECK(valid_window_move_coords(0, 0));
    CHECK(valid_window_move_coords(2560, 1440));
    return true;
}

// ---------------------------------------------------------------------------
// Cut 2: Uniform aspect-preserving frame layout & move-drag bounds deferral
// ---------------------------------------------------------------------------

bool test_cut2_frame_layout_steady_state() {
    // Steady state 1x: k=1.0, d=1.0 -> scale=1.0.
    {
        const auto fl = compute_frame_layout(800, 600, 800, 600, 800, 600, 1.0f, 1.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 1.0f) && approx(fl.scale_y, 1.0f));
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 800.0f) && approx(fl.view.height, 600.0f));
        CHECK(!fl.clip && approx(fl.clip_right, 0.0f) && approx(fl.clip_bottom, 0.0f));
    }

    // HiDPI 2x at 150% UI scale: k=1.5, d=2.0 -> scale=0.75.
    {
        const auto fl = compute_frame_layout(1200, 900, 800, 600, 1600, 1200, 1.5f, 2.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 0.75f) && approx(fl.scale_y, 0.75f));
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 1200.0f) && approx(fl.view.height, 900.0f));
        CHECK(!fl.clip && approx(fl.clip_right, 0.0f) && approx(fl.clip_bottom, 0.0f));
    }

    // HiDPI 2x at 100% UI scale: k=1.0, d=2.0 -> scale=0.5.
    {
        const auto fl = compute_frame_layout(800, 600, 800, 600, 1600, 1200, 1.0f, 2.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 0.5f) && approx(fl.scale_y, 0.5f));
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 800.0f) && approx(fl.view.height, 600.0f));
        CHECK(!fl.clip);
    }
    return true;
}

bool test_cut2_frame_layout_overflow_clipping() {
    // Stale 1920x1080 surface in narrow 300x1080 strip: clipped, never squashed.
    {
        const auto fl = compute_frame_layout(300, 1080, 300, 1080, 1920, 1080, 1.0f, 1.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 1.0f) && approx(fl.scale_y, 1.0f));
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 300.0f) && approx(fl.view.height, 1080.0f));
        CHECK(fl.clip);
        CHECK(approx(fl.clip_right, 300.0f) && approx(fl.clip_bottom, 1080.0f));
    }

    // Stale 1920x1080 surface in 800x600 window: both axes clipped at uniform 1x scale.
    {
        const auto fl = compute_frame_layout(800, 600, 800, 600, 1920, 1080, 1.0f, 1.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 1.0f) && approx(fl.scale_y, 1.0f));
        CHECK(approx(fl.view.width, 800.0f) && approx(fl.view.height, 600.0f));
        CHECK(fl.clip);
        CHECK(approx(fl.clip_right, 800.0f) && approx(fl.clip_bottom, 600.0f));
    }

    // 2x HiDPI (k=1.5, d=2.0 -> scale=0.75): 1600x1200 surface in 900x900 client.
    {
        const auto fl = compute_frame_layout(900, 900, 600, 600, 1600, 1200, 1.5f, 2.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 0.75f) && approx(fl.scale_y, 0.75f));
        CHECK(approx(fl.view.width, 900.0f) && approx(fl.view.height, 900.0f));
        CHECK(fl.clip);
        CHECK(approx(fl.clip_right, 1200.0f) && approx(fl.clip_bottom, 1200.0f));
    }

    // 2x HiDPI vertical overflow only: 1600x1200 surface in 1200x600 client.
    {
        const auto fl = compute_frame_layout(1200, 600, 800, 400, 1600, 1200, 1.5f, 2.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 0.75f) && approx(fl.scale_y, 0.75f));
        CHECK(approx(fl.view.width, 1200.0f) && approx(fl.view.height, 600.0f));
        CHECK(fl.clip);
        CHECK(approx(fl.clip_right, 1600.0f) && approx(fl.clip_bottom, 800.0f));
    }
    return true;
}

bool test_cut2_frame_layout_smaller_and_anchors() {
    // Smaller 600x400 surface inside larger 1000x700 window: top-left default.
    {
        const auto fl = compute_frame_layout(1000, 700, 1000, 700, 600, 400, 1.0f, 1.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 1.0f) && approx(fl.scale_y, 1.0f));
        CHECK(!fl.clip);
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 600.0f) && approx(fl.view.height, 400.0f));
    }

    // anchor_right only (left-edge widening drag).
    {
        const auto fl = compute_frame_layout(1000, 700, 1000, 700, 600, 400, 1.0f, 1.0f,
                                             false, false, true, false);
        CHECK(!fl.clip);
        CHECK(approx(fl.view.x, 400.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 600.0f) && approx(fl.view.height, 400.0f));
    }

    // anchor_bottom only (top-edge widening drag).
    {
        const auto fl = compute_frame_layout(1000, 700, 1000, 700, 600, 400, 1.0f, 1.0f,
                                             false, false, false, true);
        CHECK(!fl.clip);
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 300.0f));
        CHECK(approx(fl.view.width, 600.0f) && approx(fl.view.height, 400.0f));
    }

    // Both anchor_right and anchor_bottom (top-left corner widening drag).
    {
        const auto fl = compute_frame_layout(1000, 700, 1000, 700, 600, 400, 1.0f, 1.0f,
                                             false, false, true, true);
        CHECK(!fl.clip);
        CHECK(approx(fl.view.x, 400.0f) && approx(fl.view.y, 300.0f));
        CHECK(approx(fl.view.width, 600.0f) && approx(fl.view.height, 400.0f));
    }
    return true;
}

bool test_cut2_frame_layout_edge_cases() {
    // Live widening edge drag: frozen old bounds (800x600) with grown client & surface (1000x700).
    {
        const auto fl = compute_frame_layout(1000, 700, 800, 600, 1000, 700, 1.0f, 1.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 1.0f) && approx(fl.scale_y, 1.0f));
        CHECK(!fl.clip);
        CHECK(approx(fl.view.width, 1000.0f) && approx(fl.view.height, 700.0f));
    }

    // Non-positive bounds in non-fullscreen mode: still uniform k/d, never stretched.
    {
        const auto fl = compute_frame_layout(900, 900, 0, 0, 1600, 1200, 1.5f, 2.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 0.75f) && approx(fl.scale_y, 0.75f));
        CHECK(fl.clip);
        CHECK(approx(fl.view.width, 900.0f) && approx(fl.view.height, 900.0f));
        CHECK(approx(fl.clip_right, 1200.0f) && approx(fl.clip_bottom, 1200.0f));
    }
    {
        const auto fl = compute_frame_layout(1000, 700, -10, -20, 600, 400, 1.0f, 1.0f,
                                             false, false, false, false);
        CHECK(approx(fl.scale_x, 1.0f) && approx(fl.scale_y, 1.0f));
        CHECK(!fl.clip);
        CHECK(approx(fl.view.width, 600.0f) && approx(fl.view.height, 400.0f));
    }

    // Zero/minimized client area: empty view, clip=false, safe uniform scale.
    {
        const auto fl0 = compute_frame_layout(0, 0, 800, 600, 1600, 1200, 1.5f, 2.0f,
                                              false, false, false, false);
        CHECK(approx(fl0.view.x, 0.0f) && approx(fl0.view.y, 0.0f));
        CHECK(approx(fl0.view.width, 0.0f) && approx(fl0.view.height, 0.0f));
        CHECK(!fl0.clip && approx(fl0.scale_x, 0.75f) && approx(fl0.scale_y, 0.75f));

        const auto fl1 = compute_frame_layout(0, 600, 800, 600, 800, 600, 1.0f, 1.0f,
                                              false, false, false, false);
        CHECK(approx(fl1.view.width, 0.0f) && approx(fl1.view.height, 0.0f) && !fl1.clip);

        const auto fl2 = compute_frame_layout(800, 0, 800, 600, 800, 600, 1.0f, 1.0f,
                                              false, false, false, false);
        CHECK(approx(fl2.view.width, 0.0f) && approx(fl2.view.height, 0.0f) && !fl2.clip);
    }

    // Fullscreen mode: aspect-preserving centered pillarbox (4:3 inside 16:9).
    {
        const auto fl = compute_frame_layout(1920, 1080, 800, 600, 800, 600, 1.5f, 2.0f,
                                             true, false, false, false);
        CHECK(!fl.clip);
        CHECK(approx(fl.view.x, 240.0f) && approx(fl.view.y, 0.0f));
        CHECK(approx(fl.view.width, 1440.0f) && approx(fl.view.height, 1080.0f));
        CHECK(approx(fl.scale_x, fl.scale_y) && approx(fl.scale_x, 1.8f));
    }

    // Desktop (`scaled`) mode: aspect-preserving centered letterbox (16:9 inside 1:1).
    {
        const auto fl = compute_frame_layout(1000, 1000, 1920, 1080, 1920, 1080, 1.0f, 1.0f,
                                             false, true, false, false);
        CHECK(!fl.clip);
        CHECK(approx(fl.view.x, 0.0f) && approx(fl.view.y, 218.75f));
        CHECK(approx(fl.view.width, 1000.0f) && approx(fl.view.height, 562.5f));
        CHECK(approx(fl.scale_x, fl.scale_y) && approx(fl.scale_x, 1000.0f / 1920.0f));
    }
    return true;
}

bool test_cut2_viewport_point_round_trip() {
    // Clipped HiDPI layout (k=1.5, d=2.0, surface 1600x1200 in 900x900 client).
    const float k = 1.5f;
    const auto fl = compute_frame_layout(900, 900, 600, 600, 1600, 1200, k, 2.0f,
                                         false, false, false, false);
    const int src_w = static_cast<int>(std::lround(fl.view.width / k));
    const int src_h = static_cast<int>(std::lround(fl.view.height / k));
    CHECK(src_w == 600 && src_h == 600);

    const int pts[][2] = {{0, 0}, {150, 300}, {450, 750}, {897, 898}};
    for (const auto& pt : pts) {
        int mx = pt[0];
        int my = pt[1];
        CHECK(viewport_point(fl.view, src_w, src_h, mx, my));
        const int exp_x = static_cast<int>(std::floor(pt[0] / k));
        const int exp_y = static_cast<int>(std::floor(pt[1] / k));
        CHECK(mx == exp_x && my == exp_y);
    }

    // Outside the view returns false and clamps to the nearest valid source coordinate.
    const auto anchored = compute_frame_layout(1000, 700, 1000, 700, 600, 400, 1.0f, 1.0f,
                                               false, false, true, true);
    int ox = 100;
    int oy = 50;
    CHECK(!viewport_point(anchored.view, 600, 400, ox, oy));
    CHECK(ox == 0 && oy == 0);
    return true;
}

bool test_cut2_move_drag_deferral_and_sync() {
    // 1. Update when !in_move overwrites bounds and returns true.
    {
        TestRect bounds{10, 20, 800, 600};
        TestRect pending{1, 2, 3, 4};
        bool has_pending = true;
        const TestRect incoming{50, 60, 900, 700};
        CHECK(apply_or_defer_bounds(false, bounds, pending, has_pending, incoming));
        CHECK(bounds == incoming && !has_pending);
    }

    // 2. Updates during in_move keep bounds unchanged, save latest pending_bounds, return false.
    {
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{};
        bool has_pending = false;
        const TestRect first{100, 120, 850, 620};
        const TestRect second{105, 125, 920, 680};
        CHECK(!apply_or_defer_bounds(true, bounds, pending, has_pending, first));
        CHECK(bounds == (TestRect{100, 120, 800, 600}) && has_pending && pending == first);
        CHECK(!apply_or_defer_bounds(true, bounds, pending, has_pending, second));
        CHECK(bounds == (TestRect{100, 120, 800, 600}) && has_pending && pending == second);
    }

    // 3. finish_size_move_sync after normal move drag applies pending size while preserving drop origin.
    {
        bool in_move = true;
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{105, 125, 920, 680};
        bool has_pending = true;
        CHECK(finish_size_move_sync(in_move, false, bounds, pending, has_pending, true, 420, 310));
        CHECK(!in_move && !has_pending);
        CHECK(bounds == (TestRect{420, 310, 920, 680}));
    }

    // 4. finish_size_move_sync with preserve_drop_origin=false keeps pending origin intact.
    {
        bool in_move = true;
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{150, 180, 920, 680};
        bool has_pending = true;
        CHECK(finish_size_move_sync(in_move, false, bounds, pending, has_pending, false, 420, 310));
        CHECK(!in_move && !has_pending);
        CHECK(bounds == pending);
    }

    // 5. finish_size_move_sync after normal move drag with NO pending update updates origin to drop point and returns false.
    {
        bool in_move = true;
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{0, 0, 0, 0};
        bool has_pending = false;
        CHECK(!finish_size_move_sync(in_move, false, bounds, pending, has_pending, true, 510, 290));
        CHECK(!in_move && !has_pending);
        CHECK(bounds == (TestRect{510, 290, 800, 600}));
    }

    // 6. No pending update and preserve_drop_origin=false leaves bounds untouched and returns false.
    {
        bool in_move = true;
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{};
        bool has_pending = false;
        CHECK(!finish_size_move_sync(in_move, false, bounds, pending, has_pending, false, 510, 290));
        CHECK(!in_move && !has_pending);
        CHECK(bounds == (TestRect{100, 120, 800, 600}));
    }

    // 7. defer_rescale_if_moving schedules post-move sync without clobbering newer pending_bounds.
    {
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{};
        bool has_pending = false;
        // Not moving -> no deferral.
        CHECK(!defer_rescale_if_moving(false, bounds, pending, has_pending));
        CHECK(!has_pending);

        // Moving with no pending bounds -> captures current bounds for post-move rescale.
        CHECK(defer_rescale_if_moving(true, bounds, pending, has_pending));
        CHECK(has_pending && pending == bounds);

        // Newer pending bounds arrive during drag; another rescale must NOT clobber them.
        const TestRect newer{140, 160, 1024, 768};
        CHECK(!apply_or_defer_bounds(true, bounds, pending, has_pending, newer));
        CHECK(defer_rescale_if_moving(true, bounds, pending, has_pending));
        CHECK(has_pending && pending == newer);
    }

    // 8. finish_size_move_sync after edge resize clears in_move & has_pending_bounds and returns false.
    {
        bool in_move = true;
        TestRect bounds{100, 120, 800, 600};
        TestRect pending{100, 120, 950, 700};
        bool has_pending = true;
        CHECK(!finish_size_move_sync(in_move, true, bounds, pending, has_pending, true, 500, 400));
        CHECK(!in_move && !has_pending);
        CHECK(bounds == (TestRect{100, 120, 800, 600}));
    }
    return true;
}

// ---------------------------------------------------------------------------
// Cut 3: Scale-aware traffic-light scanning & hit-testing
// ---------------------------------------------------------------------------

bool test_cut3_scale_helpers() {
    // 1x scale.
    CHECK(traffic_light_scan_width(1.0) == 110);
    CHECK(traffic_light_scan_height(1.0) == 56);
    CHECK(traffic_light_min_pixels(1.0) == 30);
    CHECK(approx_d(traffic_light_hit_radius(1.0), 9.0));

    // 1.5x scale.
    CHECK(traffic_light_scan_width(1.5) == 165);
    CHECK(traffic_light_scan_height(1.5) == 84);
    CHECK(traffic_light_min_pixels(1.5) == 68);
    CHECK(approx_d(traffic_light_hit_radius(1.5), 13.5));

    // 2x HiDPI scale.
    CHECK(traffic_light_scan_width(2.0) == 220);
    CHECK(traffic_light_scan_height(2.0) == 112);
    CHECK(traffic_light_min_pixels(2.0) == 120);
    CHECK(approx_d(traffic_light_hit_radius(2.0), 18.0));

    // Floor clamp at 0.5x for invalid/tiny scales.
    CHECK(traffic_light_scan_width(0.0) == 55);
    CHECK(traffic_light_scan_height(0.0) == 28);
    CHECK(traffic_light_min_pixels(0.0) == 30);
    CHECK(approx_d(traffic_light_hit_radius(0.0), 4.5));
    return true;
}

bool test_cut3_scan_traffic_lights_1x() {
    const int pw = 200;
    const int ph = 120;
    std::vector<uint8_t> fb(static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4, 0);
    // Yellow (minimize): R>220, 150<G<215, B<110, A>=200.
    fill_bgra_circle(fb, pw, ph, 49, 26, 6, 40, 190, 250, 255);
    // Green (zoom): G>160, R<130, B<130, A>=200.
    fill_bgra_circle(fb, pw, ph, 72, 26, 6, 60, 200, 50, 255);

    const auto full_scan = scan_traffic_lights(fb.data(), pw, ph, 0, true, 1.0);
    CHECK(full_scan.min_found && full_scan.min_x == 49 && full_scan.min_y == 26);
    CHECK(full_scan.zoom_found && full_scan.zoom_x == 72 && full_scan.zoom_y == 26);
    CHECK(approx_d(full_scan.scale, 1.0));

    // Partial dirty rect overlapping the 1x title band (dirty_y0 < 56) still scans.
    const auto partial_hit = scan_traffic_lights(fb.data(), pw, ph, 55, false, 1.0);
    CHECK(partial_hit.min_found && partial_hit.zoom_found);

    // Partial dirty rect below 1x scan height (dirty_y0 >= 56) skips scanning.
    const auto partial_skip = scan_traffic_lights(fb.data(), pw, ph, 56, false, 1.0);
    CHECK(!partial_skip.min_found && !partial_skip.zoom_found);

    // Null buffer and non-positive dimensions are safely ignored.
    const auto null_scan = scan_traffic_lights(nullptr, pw, ph, 0, true, 1.0);
    CHECK(!null_scan.min_found && !null_scan.zoom_found);
    const auto empty_scan = scan_traffic_lights(fb.data(), 0, ph, 0, true, 1.0);
    CHECK(!empty_scan.min_found && !empty_scan.zoom_found);
    return true;
}

bool test_cut3_scan_traffic_lights_2x_hidpi() {
    const int pw = 320;
    const int ph = 200;
    std::vector<uint8_t> fb(static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4, 0);
    // At 2x HiDPI: yellow at (98, 52) r=12 and green at (144, 52) r=12.
    // Note green at x=144 is outside the old unscaled 110px scan width, and y=52..64
    // is outside the old unscaled 56px scan height.
    fill_bgra_circle(fb, pw, ph, 98, 52, 12, 40, 190, 250, 255);
    fill_bgra_circle(fb, pw, ph, 144, 52, 12, 60, 200, 50, 255);

    const auto full_scan = scan_traffic_lights(fb.data(), pw, ph, 0, true, 2.0);
    CHECK(full_scan.min_found && full_scan.min_x == 98 && full_scan.min_y == 52);
    CHECK(full_scan.zoom_found && full_scan.zoom_x == 144 && full_scan.zoom_y == 52);
    CHECK(approx_d(full_scan.scale, 2.0));

    // dirty_y0=80 triggers scan at 2x (scan_h = 112), dirty_y0=112 skips.
    const auto dirty_80 = scan_traffic_lights(fb.data(), pw, ph, 80, false, 2.0);
    CHECK(dirty_80.min_found && dirty_80.zoom_found);
    CHECK(dirty_80.min_x == 98 && dirty_80.min_y == 52);
    CHECK(dirty_80.zoom_x == 144 && dirty_80.zoom_y == 52);

    const auto dirty_112 = scan_traffic_lights(fb.data(), pw, ph, 112, false, 2.0);
    CHECK(!dirty_112.min_found && !dirty_112.zoom_found);

    // Tiny 40px noise blobs (8x5 = 40px) are ignored at 2x (min_px = 120),
    // though they exceed the 1x threshold (30).
    std::vector<uint8_t> noise(static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4, 0);
    fill_bgra_rect(noise, pw, ph, 20, 20, 8, 5, 40, 190, 250, 255);
    fill_bgra_rect(noise, pw, ph, 60, 20, 8, 5, 60, 200, 50, 255);
    const auto noise_2x = scan_traffic_lights(noise.data(), pw, ph, 0, true, 2.0);
    CHECK(!noise_2x.min_found && !noise_2x.zoom_found);
    const auto noise_1x = scan_traffic_lights(noise.data(), pw, ph, 0, true, 1.0);
    CHECK(noise_1x.min_found && noise_1x.zoom_found);

    // Transparent pixels (alpha < 200) are ignored even for large circles.
    std::vector<uint8_t> faint(static_cast<size_t>(pw) * static_cast<size_t>(ph) * 4, 0);
    fill_bgra_circle(faint, pw, ph, 98, 52, 12, 40, 190, 250, 199);
    const auto faint_scan = scan_traffic_lights(faint.data(), pw, ph, 0, true, 2.0);
    CHECK(!faint_scan.min_found && !faint_scan.zoom_found);
    return true;
}

bool test_cut3_apply_traffic_light_scan_partial() {
    TrafficLightButtons buttons{};
    CHECK(buttons.min_x == 49 && buttons.min_y == 26 && approx_d(buttons.min_scale, 1.0));
    CHECK(buttons.zoom_x == 72 && buttons.zoom_y == 26 && approx_d(buttons.zoom_scale, 1.0));

    // Partial update: only minimize found at 2x; zoom must remain untouched.
    TrafficLightScanResult min_only{};
    min_only.min_found = true;
    min_only.min_x = 98;
    min_only.min_y = 52;
    min_only.scale = 2.0;
    apply_traffic_light_scan(buttons, min_only);
    CHECK(buttons.min_x == 98 && buttons.min_y == 52 && approx_d(buttons.min_scale, 2.0));
    CHECK(buttons.zoom_x == 72 && buttons.zoom_y == 26 && approx_d(buttons.zoom_scale, 1.0));

    // Partial update: only zoom found at 2x; minimize must remain untouched.
    TrafficLightScanResult zoom_only{};
    zoom_only.zoom_found = true;
    zoom_only.zoom_x = 144;
    zoom_only.zoom_y = 52;
    zoom_only.scale = 2.0;
    apply_traffic_light_scan(buttons, zoom_only);
    CHECK(buttons.min_x == 98 && buttons.min_y == 52 && approx_d(buttons.min_scale, 2.0));
    CHECK(buttons.zoom_x == 144 && buttons.zoom_y == 52 && approx_d(buttons.zoom_scale, 2.0));
    return true;
}

bool test_cut3_hit_traffic_light_button() {
    // 1x scale: r = 9 (dist 9 hits, dist 10 misses).
    {
        const TrafficLightButtons b1{};
        CHECK(hit_traffic_light_button(49, 26, 1.0, b1) == 8);
        CHECK(hit_traffic_light_button(58, 26, 1.0, b1) == 8);  // dist 9
        CHECK(hit_traffic_light_button(59, 26, 1.0, b1) == 0);  // dist 10
        CHECK(hit_traffic_light_button(72, 26, 1.0, b1) == 9);
        CHECK(hit_traffic_light_button(72, 35, 1.0, b1) == 9);  // dist 9
        CHECK(hit_traffic_light_button(72, 36, 1.0, b1) == 0);  // dist 10
    }

    // 2x HiDPI scale: r = 18 (dist 14 and dist 18 hit, dist 19 misses).
    {
        const TrafficLightButtons b2{98, 52, 144, 52, 2.0, 2.0};
        CHECK(hit_traffic_light_button(98, 52, 2.0, b2) == 8);
        CHECK(hit_traffic_light_button(112, 52, 2.0, b2) == 8); // dist 14 (would miss at r=9)
        CHECK(hit_traffic_light_button(116, 52, 2.0, b2) == 8); // dist 18
        CHECK(hit_traffic_light_button(117, 52, 2.0, b2) == 0); // dist 19
        CHECK(hit_traffic_light_button(144, 52, 2.0, b2) == 9);
        CHECK(hit_traffic_light_button(144, 66, 2.0, b2) == 9); // dist 14
        CHECK(hit_traffic_light_button(144, 70, 2.0, b2) == 9); // dist 18
        CHECK(hit_traffic_light_button(144, 71, 2.0, b2) == 0); // dist 19
    }

    // Cross-scale fallback: default 1x buttons hit accurately on a 2x frame.
    {
        const TrafficLightButtons b_default{};
        CHECK(hit_traffic_light_button(98, 52, 2.0, b_default) == 8);
        CHECK(hit_traffic_light_button(112, 52, 2.0, b_default) == 8);
        CHECK(hit_traffic_light_button(144, 52, 2.0, b_default) == 9);
        CHECK(hit_traffic_light_button(144, 70, 2.0, b_default) == 9);
        // Unscaled 1x coords do not falsely hit on a 2x frame.
        CHECK(hit_traffic_light_button(49, 26, 2.0, b_default) == 0);
        CHECK(hit_traffic_light_button(72, 26, 2.0, b_default) == 0);
    }

    // Reverse cross-scale fallback: 2x scanned buttons hit accurately on a 1x frame.
    {
        const TrafficLightButtons b2{98, 52, 144, 52, 2.0, 2.0};
        CHECK(hit_traffic_light_button(49, 26, 1.0, b2) == 8);
        CHECK(hit_traffic_light_button(58, 26, 1.0, b2) == 8);
        CHECK(hit_traffic_light_button(59, 26, 1.0, b2) == 0);
        CHECK(hit_traffic_light_button(72, 26, 1.0, b2) == 9);
        CHECK(hit_traffic_light_button(72, 35, 1.0, b2) == 9);
        CHECK(hit_traffic_light_button(72, 36, 1.0, b2) == 0);
        // 2x coords do not falsely hit on a 1x frame.
        CHECK(hit_traffic_light_button(98, 52, 1.0, b2) == 0);
        CHECK(hit_traffic_light_button(144, 52, 1.0, b2) == 0);
    }
    return true;
}

bool test_cut4_fullscreen_layout_and_placement_guards() {
    // Steady-state fullscreen and desktop mode updates skip redundant DComp commits.
    CHECK(!should_layout_on_update(false, false, true, false));
    CHECK(!should_layout_on_update(false, false, false, true));
    CHECK(should_layout_on_update(false, true, true, false));
    CHECK(should_layout_on_update(true, false, true, false));
    CHECK(should_layout_on_update(false, false, false, false));

    // Start edges (left/top) share the >2 pt tolerance with end edges (right/bottom).
    CHECK(!should_drag_edge(30, 30, true, true));
    CHECK(!should_drag_edge(30, 28, true, true));
    CHECK(should_drag_edge(30, 27, true, true));
    CHECK(!should_drag_edge(30, 27, false, true));
    CHECK(should_drag_edge(24, 30, false, true));
    CHECK(!should_drag_edge(2400, 2398, true, false));
    CHECK(should_drag_edge(2390, 2400, true, false));
    CHECK(should_drag_edge(2400, 2390, false, false));

    // Native macOS Space fullscreen fills (0, 0, screen_w, screen_h), unlike WSM's host fullscreen (y >= top).
    CHECK(is_native_fullscreen_rect(0, 0, 2400, 1600, 2400, 1600));
    CHECK(!is_native_fullscreen_rect(0, 30, 2400, 1570, 2400, 1600));
    CHECK(!is_native_fullscreen_rect(0, 0, 1920, 1080, 2400, 1600));

    // Stale placement generations abort cleanly once a newer request supersedes them.
    CHECK(is_place_generation_current(3, 3));
    CHECK(is_place_generation_current(3, 0));
    CHECK(!is_place_generation_current(4, 3));

    // Host fullscreen guest target is capped by monitor pixels / ui_scale.
    {
        const auto [fw_1x, fh_1x] = fullscreen_guest_size(1920, 1080, 30, 1920, 1080, 1.0f);
        CHECK(fw_1x == 1920 && fh_1x == 1050);

        const auto [fw_150, fh_150] = fullscreen_guest_size(2400, 1600, 30, 2400, 1600, 1.5f);
        CHECK(fw_150 == 1600 && fh_150 == 1067);
    }

    // Oversized reopened windows (e.g. 2400x1570 saved on 150% DPI 2400x1600 monitor) clamp into work area.
    {
        const Area work_150{0, 0, 1600, 1018};
        int ox = 0, oy = 0, ow = 0, oh = 0;
        CHECK(compute_oversized_guest_fit(0, 30, 2400, 1570, 30, 2400, 1600, work_150, ox, oy, ow, oh));
        CHECK(ow == 1600 && oh == 1018 && ox == 0 && oy == 30);

        CHECK(!compute_oversized_guest_fit(100, 80, 1200, 800, 30, 2400, 1600, work_150, ox, oy, ow, oh));
        CHECK(clamp_offset_y_to_work_top(30, -40, 0) == -30);
        CHECK(clamp_offset_y_to_work_top(100, -40, 0) == -40);
    }

    // Dimmed / Liquid Glass green traffic light still scans cleanly.
    {
        const int pw = 120, ph = 60;
        std::vector<uint8_t> buf(static_cast<size_t>(pw) * ph * 4, 0);
        fill_bgra_circle(buf, pw, ph, 72, 26, 6, 40, 145, 50);
        const TrafficLightScanResult res = scan_traffic_lights(buf.data(), pw, ph, 0, true, 1.0);
        CHECK(res.zoom_found && std::abs(res.zoom_x - 72) <= 1 && std::abs(res.zoom_y - 26) <= 1);
    }
    return true;
}

void run_case(const char* name, bool (*fn)()) {
    ++g_cases_total;
    const int before_checks = g_checks;
    const bool ok = fn();
    const int ran_checks = g_checks - before_checks;
    if (ok) {
        ++g_cases_passed;
        std::printf("PASS: %s (%d checks)\n", name, ran_checks);
    } else {
        std::printf("FAIL: %s\n", name);
    }
}

} // namespace

int main() {
    run_case("cut1_should_forward_move", test_cut1_should_forward_move);
    run_case("cut1_should_forward_size", test_cut1_should_forward_size);
    run_case("cut1_valid_window_move_coords", test_cut1_valid_window_move_coords);
    run_case("cut2_frame_layout_steady_state", test_cut2_frame_layout_steady_state);
    run_case("cut2_frame_layout_overflow_clipping", test_cut2_frame_layout_overflow_clipping);
    run_case("cut2_frame_layout_smaller_and_anchors", test_cut2_frame_layout_smaller_and_anchors);
    run_case("cut2_frame_layout_edge_cases", test_cut2_frame_layout_edge_cases);
    run_case("cut2_viewport_point_round_trip", test_cut2_viewport_point_round_trip);
    run_case("cut2_move_drag_deferral_and_sync", test_cut2_move_drag_deferral_and_sync);
    run_case("cut3_scale_helpers", test_cut3_scale_helpers);
    run_case("cut3_scan_traffic_lights_1x", test_cut3_scan_traffic_lights_1x);
    run_case("cut3_scan_traffic_lights_2x_hidpi", test_cut3_scan_traffic_lights_2x_hidpi);
    run_case("cut3_apply_traffic_light_scan_partial", test_cut3_apply_traffic_light_scan_partial);
    run_case("cut3_hit_traffic_light_button", test_cut3_hit_traffic_light_button);
    run_case("cut4_fullscreen_layout_and_placement_guards", test_cut4_fullscreen_layout_and_placement_guards);

    std::printf("Summary: %d/%d test cases passed (%d assertions, %d failures).\n",
                g_cases_passed, g_cases_total, g_checks, g_failures);
    return g_failures == 0 && g_cases_passed == g_cases_total ? 0 : 1;
}

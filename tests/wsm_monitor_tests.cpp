// Mac app windows on more than one monitor (window_placement.hpp).
#include "wsm/window_placement.hpp"

#include <cstdio>
#include <sstream>

using namespace wsm::runtime;

static int failures = 0;
static void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++failures;
}

int main() {
    const Monitor main_m{{0, 0, 1920, 1080}, {0, 0, 1920, 1040}};
    const Monitor right{{1920, 0, 4480, 1440}, {1920, 0, 4480, 1400}};
    const Monitor left_up{{-1280, -300, 0, 724}, {-1280, -300, 0, 724}};
    using P = std::pair<int, int>;

    check(first_offset(100, 80, 800, 600, main_m) == P{0, 0}, "main monitor: opens where it is in macOS, as before");
    check(first_offset(1500, 700, 800, 600, main_m) == P{1120 - 1500, 440 - 700}, "main monitor: kept above the taskbar, as before");
    check(first_offset(100, 80, 800, 600, right) == P{1920, 0}, "monitor on the right: the same place on that monitor");
    check(first_offset(100, 80, 800, 600, left_up) == P{-1280, -300}, "monitor left and above: negative coordinates");
    const auto big = first_offset(0, 30, 3000, 2000, left_up);
    check(big.first == -1280 && 30 + big.second == -300, "a window bigger than the monitor keeps its title bar on it");

    check(title_reachable(2000, 100, 800, {main_m, right}), "on the second monitor");
    check(!title_reachable(2000, 100, 800, {main_m}), "the second monitor was unplugged");
    check(title_reachable(1850, 100, 800, {main_m}), "partly off the screen, still reachable: left alone");
    check(!title_reachable(1900, 100, 800, {main_m}), "a 20 pixel sliver isn't reachable");
    check(!title_reachable(100, -400, 800, {main_m}), "title bar above every monitor");
    check(!title_reachable(100, 1075, 800, {main_m}), "title bar below the screen");
    check(title_reachable(100, 1050, 40, {main_m}), "a window narrower than 60 needs only its own width");

    check(nearest_monitor(-500, 0, {main_m, left_up}) != nullptr && *nearest_monitor(-500, 0, {main_m, left_up}) == left_up, "the monitor a point is on");
    check(*nearest_monitor(6000, 200, {main_m, right}) == right, "else the nearest one");
    check(nearest_monitor(0, 0, {}) == nullptr, "no monitors (locked or remote session)");

    std::istringstream saved(places_text({{"com.apple.Safari", {-900, 40}}, {"com.apple.dt.Xcode", {2100, 0}}}));
    const auto places = load_places(saved);
    check(places.size() == 2 && places.at("com.apple.Safari") == P{-900, 40}, "last positions are saved and read back");
    std::istringstream broken("12 oops\n");
    check(load_places(broken).empty(), "a damaged file is ignored");
    check(open_on_of("") == OpenOn::Pointer && open_on_of("main") == OpenOn::Main && open_on_of(open_on_name(OpenOn::Last)) == OpenOn::Last, "the setting's values");

    std::printf("%d failures\n", failures);
    return failures ? 1 : 0;
}

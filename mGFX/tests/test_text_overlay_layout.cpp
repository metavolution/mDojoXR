#include "../src/TextOverlayLayout.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
using namespace mgfx::text_overlay;
static void check(bool ok, const char* message) { if (!ok) { std::cerr << message << '\n'; std::exit(1); } }
int main() {
    const Bounds b{8, 18, 50, 40};
    auto mono = playback(Scope::OutputGlobal, 0, 0, 800, 600, b, {0,0,800,600}, true);
    check(mono && mono->viewport.width == 800 && mono->scissor.x == 6 && mono->scissor.y == 16,
          "mono global coordinates or scissor changed");
    // Output is 800x600 even if the scene was rasterized at half resolution.
    auto scaled = playback(Scope::ViewLocal, 0, 0, 800, 600, b, {0,0,800,600}, true);
    check(scaled && scaled->viewport.width == 800 && scaled->scissor.x == 6, "scaled mono used scene pixels");
    const Rect left{0,0,500,600}, right{500,0,501,600};
    const Bounds crossing{495, 10, 506, 30};
    auto l = playback(Scope::OutputGlobal, 0, 0, 1001, 600, crossing, left, true);
    auto r = playback(Scope::OutputGlobal, 0, 1, 1001, 600, crossing, right, true);
    check(l && r && l->viewport.width == 1001 && r->viewport.width == 1001 &&
          l->scissor.x + static_cast<int>(l->scissor.width) == 500 && r->scissor.x == 500,
          "global seam clipping overlaps or leaves a gap");
    auto eye = playback(Scope::ViewLocal, 1, 1, 501, 600, b, right, true);
    check(eye && eye->viewport.x == 500 && eye->viewport.width == 501 && eye->scissor.x == 506,
          "asymmetric right-view placement incorrect");
    check(!playback(Scope::ViewLocal, 1, 0, 501, 600, b, left, true), "wrong view selected");
    check(!playback(Scope::ViewLocal, 1, 1, 500, 600, b, right, true), "stale extent admitted");
    check(!playback(Scope::OutputGlobal, 0, 0, 1001, 600, b, left, false), "distinct-target global admitted");
    check(playback(Scope::ViewLocal, 1, 1, 501, 600, b, {0,0,501,600}, false).has_value(),
          "independent view annotation rejected");
    check(!playback(Scope::ViewLocal, 0, 0, 800, 600, b, {-1,0,800,600}, true), "negative viewport admitted");
    check(!playback(Scope::OutputGlobal, 0, 0, 800, 600,
                    {NAN, 0, 4, 4}, {0,0,800,600}, true), "nonfinite bound admitted");
    check(!playback(Scope::OutputGlobal, 0, 0, 800, 600,
                    {900, 0, 950, 5}, {0,0,800,600}, true), "offscreen batch admitted");
    std::cout << "text overlay layout PASS\n";
}

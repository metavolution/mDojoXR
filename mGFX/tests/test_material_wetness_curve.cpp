#include "mgfx/nature/ProceduralMaterial.h"
#include <algorithm>
#include <array>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <span>
#include <stdexcept>

namespace mgfx::nature { extern unsigned testWetnessValidationCount; }
namespace { bool countAllocations = false; unsigned allocationCount = 0; }
void* operator new(std::size_t size) {
    if (countAllocations) ++allocationCount;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {
using namespace mgfx::nature;
using Band = MaterialWetnessResponseBand;
constexpr std::array<Band, 2> bands{{{0.5, 1.0, 2.0}, {1.0, 2.0, 4.0}}};
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
template<class F> void rejects(F f, const char* message) {
    bool rejected = false;
    try { (void)f(); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, message);
}
bool close(double a, double b, double tolerance = 3e-15) { return std::abs(a - b) <= tolerance; }
SurfaceMaterialRecipe baseRecipe() {
    SurfaceMaterialRecipe base;
    base.family = MaterialFamily::FoliageCard;
    base.seed = 4711;
    base.hue = 0.75f;
    base.petrify = 0.25f;
    base.corrosion = 0.5f;
    base.wetness = 0.75f;
    return base;
}
void response() {
    const PreparedMaterialWetnessCurve p(baseRecipe(), bands);
    check(close(p.advance(0.0, 1.0, 1.0), 0.5) && close(p.advance(0.0, 1.0, 3.0), 0.75),
          "wet multi-band response incorrect");
    check(close(p.advance(1.0, 0.0, 4.0), 0.5) && close(p.advance(1.0, 0.0, 6.0), 0.25),
          "dry multi-band response incorrect");
    check(close(p.advance(0.5, 1.0, 2.0), 0.75) && close(p.advance(0.5, 0.0, 2.0), 0.25),
          "direction at boundary incorrect");
    check(close(p.advance(0.0, 0.5, 1.0), 0.25) && close(p.advance(1.0, 0.5, 4.0), 0.75),
          "boundary target response incorrect");
    for (const double start : {0.0, 0.18, 0.5, 0.82, 1.0}) {
        for (const double target : {0.0, 0.37, 0.5, 0.73, 1.0}) {
            double state = start;
            for (int i = 0; i < 100; ++i) {
                const double next = p.advance(state, target, 0.037);
                check(next >= std::min(state, target) && next <= std::max(state, target),
                      "curve response escaped target bounds");
                state = next;
            }
            check(close(state, p.advance(start, target, 3.7), 8e-15),
                  "split curve response disagrees with whole interval");
        }
    }
    double changing = 0.0;
    for (const double target : {1.0, 0.1, 0.9, 0.2}) {
        double split = changing;
        for (int i = 0; i < 10; ++i) split = p.advance(split, target, 0.3);
        changing = p.advance(changing, target, 3.0);
        check(close(split, changing, 8e-15), "split response disagrees after target change");
    }
    check(p.advance(0.2, 0.8, 0.0) == 0.2 && p.advance(0.2, 0.2, 10.0) == 0.2,
          "zero time or equal target changed state");
    const double tiny = p.advance(0.0, 1.0, 1e-16);
    check(tiny > 0.0 && close(tiny, 0.6931471805599453e-16, 1e-31), "tiny response lost precision");
}
void extremes() {
    const double denorm = std::numeric_limits<double>::denorm_min();
    const double max = std::numeric_limits<double>::max();
    const std::array<Band, 1> fast{{{1.0, denorm, denorm}}};
    const std::array<Band, 1> slow{{{1.0, max, max}}};
    const std::array<Band, 3> adjacent{{{0.5, denorm, max},
                                       {std::nextafter(0.5, 1.0), max, denorm},
                                       {1.0, denorm, max}}};
    const PreparedMaterialWetnessCurve f(baseRecipe(), fast), s(baseRecipe(), slow), a(baseRecipe(), adjacent);
    const std::array<Band, 2> earlyCrossing{{{denorm, max, 1.0}, {1.0, denorm, 1.0}}};
    const PreparedMaterialWetnessCurve early(baseRecipe(), earlyCrossing);
    const double analyticCrossing = std::ldexp(max, -1074) / std::log(2.0);
    check(analyticCrossing > 1e-15 && early.advance(0.0, 1.0, 1e-15) <= denorm,
          "curve crossed a band before its analytic crossing time");
    check(early.advance(0.0, 1.0, 2e-15) == 1.0, "curve failed to cross after analytic crossing time");
    const double partialCrossing = std::ldexp(max, -1074) / (0.75 * std::log(2.0));
    check(partialCrossing > 1.5e-15 && early.advance(0.0, 0.75, 1.5e-15) <= denorm,
          "curve crossed early when the target was below one");
    check(early.advance(0.0, 0.75, 2e-15) == 0.75,
          "curve failed to cross after partial-target crossing time");
    std::feclearexcept(FE_ALL_EXCEPT);
    check(f.advance(0.0, 1.0, max) == 1.0, "extreme fast response failed");
    check(close(s.advance(0.0, 1.0, max), 0.5), "extreme slow response failed");
    check(f.advance(1.0, 0.0, 538.0 * denorm) == std::exp2(-538.0),
          "subnormal half-life tail lost");
    for (const double start : {0.0, 0.5, std::nextafter(0.5, 1.0), 1.0}) {
        for (const double target : {0.0, 0.5, std::nextafter(0.5, 1.0), 1.0}) {
            for (const double time : {denorm, 1.0, max}) {
                const double value = a.advance(start, target, time);
                check(std::isfinite(value) && value >= std::min(start, target) && value <= std::max(start, target),
                      "adjacent extreme bands escaped bounds");
            }
        }
    }
    check(!(std::fetestexcept(FE_OVERFLOW | FE_INVALID) & (FE_OVERFLOW | FE_INVALID)),
          "extreme curve raised overflow or invalid");
}
void samplesAndOwnership() {
    auto base = baseRecipe();
    const auto original = base;
    auto authored = bands;
    const PreparedMaterialWetnessCurve p(base, authored, 4);
    const auto copy = p;
    base.seed = 1; authored[0].wettingHalfLifeSeconds = 100.0; authored[0].upperWetness = 0.1;
    check(close(p.advance(0.0, 1.0, 1.0), 0.5) && copy.sample(0.49) == p.sample(0.49),
          "prepared curve did not own its inputs");
    auto detached = [] { auto b = baseRecipe(); auto local = bands;
                         return PreparedMaterialWetnessCurve(b, local, 4); }();
    check(detached.sample(0.49) == p.sample(0.49) && close(detached.advance(0.0, 1.0, 3.0), 0.75),
          "prepared curve borrowed authoring storage");
    check(p.sample(0.0).wetness == 0.0f && p.sample(1.0).wetness == 1.0f &&
          p.sample(std::nextafter(0.5, 0.0)).wetness == 0.25f && p.sample(0.5).wetness == 0.5f,
          "curve sample quantization or endpoints incorrect");
    const PreparedMaterialWetnessCurve six(original, bands, 6);
    const double q = 5.0 / 6.0;
    auto expected = original;
    expected.wetness = static_cast<float>(4.0 / 6.0);
    check(six.sample(std::nextafter(q, 0.0)) == expected, "curve sample below six-step boundary incorrect");
    expected.wetness = static_cast<float>(5.0 / 6.0);
    check(six.sample(q) == expected && six.sample(std::nextafter(q, 1.0)) == expected,
          "curve sample at six-step boundary incorrect");
    auto sampled = p.sample(0.9); sampled.wetness = original.wetness;
    check(sampled == original, "curve sample changed another recipe field");
    testWetnessValidationCount = 0;
    const PreparedMaterialWetnessCurve observed(original, bands);
    check(testWetnessValidationCount == 1, "curve base was not validated at construction");
    allocationCount = 0; countAllocations = true;
    const double value = observed.advance(0.0, 1.0, 3.0);
    const auto recipe = observed.sample(value);
    const auto endpoint = observed.sample(1.0);
    countAllocations = false;
    check(allocationCount == 0 && recipe.wetness == 0.75f && endpoint.wetness == 1.0f,
          "curve advance or sample allocated or returned wrong result");
    check(testWetnessValidationCount == 1, "prepared curve revalidated its base");
}
void validation() {
    const auto b = baseRecipe();
    const PreparedMaterialWetnessCurve p(b, bands);
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double value : {-1.0, 1.1, inf, -inf, nan}) {
        rejects([&] { return p.advance(value, 0.5, 0.0); }, "invalid current accepted at zero time");
        rejects([&] { return p.advance(0.5, value, 0.0); }, "invalid target accepted at zero time");
        rejects([&] { return p.sample(value); }, "invalid curve sample accepted");
    }
    for (double value : {-1.0, inf, -inf, nan})
        rejects([&] { return p.advance(0.5, 0.5, value); }, "invalid time accepted for equal target");
    rejects([&] { return PreparedMaterialWetnessCurve(b, std::span<const Band>{}); }, "empty bands accepted");
    std::array<Band, 9> tooMany{};
    for (std::size_t i = 0; i < tooMany.size(); ++i)
        tooMany[i] = {static_cast<double>(i + 1) / 9.0, 1.0, 1.0};
    rejects([&] { return PreparedMaterialWetnessCurve(b, tooMany); }, "too many bands accepted");
    static_assert(kMaxMaterialWetnessResponseBands == 8);
    const std::array<Band, 8> maximum{{{0.125,1,1},{0.25,1,1},{0.375,1,1},{0.5,1,1},
                                       {0.625,1,1},{0.75,1,1},{0.875,1,1},{1,1,1}}};
    (void)PreparedMaterialWetnessCurve(b, maximum);
    for (double value : {0.0, -1.0, 1.1, inf, -inf, nan}) {
        auto invalid = bands; invalid[0].upperWetness = value;
        rejects([&] { return PreparedMaterialWetnessCurve(b, invalid); }, "invalid upper boundary accepted");
    }
    for (double value : {0.0, -1.0, inf, -inf, nan}) {
        auto invalid = bands; invalid[1].wettingHalfLifeSeconds = value;
        rejects([&] { return PreparedMaterialWetnessCurve(b, invalid); }, "invalid wetting rate accepted in unused band");
        invalid = bands; invalid[1].dryingHalfLifeSeconds = value;
        rejects([&] { return PreparedMaterialWetnessCurve(b, invalid); }, "invalid drying rate accepted in unused band");
    }
    auto invalid = bands; invalid[1].upperWetness = 0.5;
    rejects([&] { return PreparedMaterialWetnessCurve(b, invalid); }, "equal boundaries accepted");
    invalid[1].upperWetness = 0.4;
    rejects([&] { return PreparedMaterialWetnessCurve(b, invalid); }, "descending boundaries accepted");
    invalid = bands; invalid[1].upperWetness = 0.9;
    rejects([&] { return PreparedMaterialWetnessCurve(b, invalid); }, "last boundary below one accepted");
    rejects([&] { return PreparedMaterialWetnessCurve(b, bands, 0); }, "zero curve steps accepted");
    auto bad = b; bad.wetness = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { return PreparedMaterialWetnessCurve(bad, bands); }, "invalid curve base accepted");
}
}
int main() {
    try { response(); extremes(); samplesAndOwnership(); validation(); std::cout << "material wetness curve passed\n"; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

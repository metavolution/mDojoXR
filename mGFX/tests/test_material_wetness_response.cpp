#include "mgfx/nature/ProceduralMaterial.h"
#include <cfenv>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <iostream>
#include <limits>
#include <new>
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
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
template<class F> void rejects(F f, const char* message) {
    bool rejected = false;
    try { (void)f(); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, message);
}
bool close(double a, double b, double tolerance = 2e-15) { return std::abs(a - b) <= tolerance; }
static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::radix == 2 &&
              std::numeric_limits<double>::digits == 53 && std::numeric_limits<double>::max_exponent == 1024,
              "boundary regression requires IEEE 754 binary64");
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
    const PreparedMaterialWetness p(baseRecipe(), {2.0, 4.0, 32});
    check(p.advance(0.0, 1.0, 2.0) == 0.5 && p.advance(0.0, 1.0, 4.0) == 0.75,
          "wetting half-life or quarter remainder incorrect");
    check(p.advance(1.0, 0.0, 4.0) == 0.5 && p.advance(1.0, 0.0, 8.0) == 0.25,
          "drying half-life or quarter remainder incorrect");
    for (const auto start : {0.1, 0.9}) {
        const double target = start < 0.5 ? 0.9 : 0.1;
        double state = start;
        for (int i = 0; i < 100; ++i) state = p.advance(state, target, 0.037);
        check(close(state, p.advance(start, target, 3.7)), "split response disagrees with whole interval");
        check(state >= 0.1 && state <= 0.9, "response escaped target bounds");
    }
    check(p.advance(0.2, 0.8, 0.0) == 0.2 && p.advance(0.2, 0.2, 10.0) == 0.2,
          "zero time or equal target changed state");
    const PreparedMaterialWetness instant(baseRecipe(), {0.0, 0.0, 32});
    check(instant.advance(0.2, 0.8, 0.0) == 0.2 && instant.advance(0.2, 0.8, 1.0) == 0.8 &&
          instant.advance(0.8, 0.2, 1.0) == 0.2, "zero half-life behavior incorrect");
    const double small = p.advance(0.0, 1.0, 1e-16);
    check(small > 0.0 && close(small, 0.6931471805599453e-16 / 2.0, 1e-31),
          "tiny response lost precision");
    const auto denorm = std::numeric_limits<double>::denorm_min();
    const PreparedMaterialWetness unit(baseRecipe(), {1.0, 1.0, 32});
    check(unit.advance(0.0, 1.0, denorm) > 0.0, "subnormal progress lost");
    std::feclearexcept(FE_ALL_EXCEPT);
    const PreparedMaterialWetness extreme(baseRecipe(), {denorm, denorm, 32});
    const double subnormalTail = extreme.advance(1.0, 0.0, 538.0 * denorm);
    check(subnormalTail == std::exp2(-538.0), "subnormal half-life saturated prematurely");
    check(extreme.advance(0.0, 1.0, std::numeric_limits<double>::max()) == 1.0 &&
          !(std::fetestexcept(FE_OVERFLOW) & FE_OVERFLOW), "extreme ratio overflowed");
    const double tail = unit.advance(1.0, 0.0, 1074.0);
    check(tail == denorm, "long response tail was lost");
    for (int i = 0; i < 1000; ++i) {
        const double a = static_cast<double>(i) / 1000.0;
        const double value = p.advance(a, 1.0 - a, static_cast<double>(i) / 20.0);
        check(value >= std::min(a, 1.0 - a) && value <= std::max(a, 1.0 - a),
              "response was not monotonic and bounded");
    }
    double continuous = 0.0;
    for (int i = 0; i < 100; ++i) {
        continuous = p.advance(continuous, 1.0, 0.01);
        (void)p.sample(continuous);
    }
    check(close(continuous, p.advance(0.0, 1.0, 1.0)) && continuous > 0.25,
          "sampling poisoned continuous response state");
}
void samplesAndOwnership() {
    auto base = baseRecipe();
    const auto original = base;
    MaterialWetnessResponseProfile profile{2.0, 4.0, 4};
    const PreparedMaterialWetness p(base, profile);
    const auto copy = p;
    base.seed = 1; profile.steps = 1; profile.wettingHalfLifeSeconds = 1.0;
    check(p.sample(0.49).wetness == 0.25f && copy.sample(0.49) == p.sample(0.49) &&
          p.advance(0.0, 1.0, 2.0) == 0.5, "prepared snapshot did not own base or profile");
    auto detached = [] { auto b = baseRecipe(); MaterialWetnessResponseProfile q{2.0, 4.0, 4};
                         return PreparedMaterialWetness(b, q); }();
    check(detached.sample(0.49) == p.sample(0.49), "prepared response borrowed authoring storage");
    check(p.sample(0.0).wetness == 0.0f && p.sample(1.0).wetness == 1.0f &&
          p.sample(std::nextafter(0.5, 0.0)).wetness == 0.25f && p.sample(0.5).wetness == 0.5f,
          "sample quantization or endpoints incorrect");
    check(std::fegetround() == FE_TONEAREST, "boundary regression requires round to nearest");
    const double q = 5.0 / 6.0;
    const double below = std::nextafter(q, 0.0);
    const double above = std::nextafter(q, 1.0);
    volatile double roundedProduct = below * 6.0;
    check(below < q && roundedProduct == 5.0, "six-step rounding witness unavailable");
    const float lowerLevel = static_cast<float>(4.0 / 6.0);
    const float boundaryLevel = static_cast<float>(5.0 / 6.0);
    check(lowerLevel != boundaryLevel, "six-step float levels are indistinguishable");
    const PreparedMaterialWetness sixSteps(original, {2.0, 4.0, 6});
    auto expected = original;
    expected.wetness = lowerLevel;
    check(sixSteps.sample(below) == expected, "wetness six-step below boundary incorrect");
    expected.wetness = boundaryLevel;
    check(sixSteps.sample(q) == expected && sixSteps.sample(above) == expected,
          "wetness six-step boundary or above incorrect");
    expected.wetness = 0.0f;
    check(sixSteps.sample(0.0) == expected, "wetness six-step zero endpoint incorrect");
    expected.wetness = 1.0f;
    check(sixSteps.sample(1.0) == expected, "wetness six-step one endpoint incorrect");
    auto sampled = p.sample(0.9); sampled.wetness = original.wetness;
    check(sampled == original, "sample changed another recipe field");
    const PreparedMaterialWetness maxSteps(original, {1.0, 4.0, std::numeric_limits<std::uint32_t>::max()});
    check(maxSteps.sample(1.0).wetness == 1.0f && maxSteps.sample(0.5).wetness <= 0.5f,
          "maximum step count failed");
    testWetnessValidationCount = 0;
    const PreparedMaterialWetness observed(original);
    check(testWetnessValidationCount == 1, "base was not validated at construction");
    allocationCount = 0; countAllocations = true;
    const double v = observed.advance(0.0, 1.0, 1.0);
    const auto recipe = observed.sample(v);
    const auto endpoint = observed.sample(1.0);
    countAllocations = false;
    check(allocationCount == 0 && recipe.wetness == 0.5f && endpoint.wetness == 1.0f,
          "valid response or sample allocated");
    check(testWetnessValidationCount == 1, "prepared response revalidated its base");
}
void validation() {
    const auto b = baseRecipe();
    const PreparedMaterialWetness p(b);
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double value : {-1.0, 1.1, inf, -inf, nan}) {
        rejects([&] { return p.advance(value, 0.5, 0.0); }, "invalid current accepted at zero time");
        rejects([&] { return p.advance(0.5, value, 0.0); }, "invalid target accepted at zero time");
        rejects([&] { return p.sample(value); }, "invalid sample accepted");
    }
    for (double value : {-1.0, inf, -inf, nan}) {
        rejects([&] { return p.advance(0.5, 0.5, value); }, "invalid time accepted for equal target");
        rejects([&] { return PreparedMaterialWetness(b, {value, 4.0, 32}); }, "invalid wetting half-life accepted");
        rejects([&] { return PreparedMaterialWetness(b, {1.0, value, 32}); }, "invalid drying half-life accepted");
    }
    rejects([&] { return PreparedMaterialWetness(b, {1.0, 4.0, 0}); }, "zero steps accepted");
    auto bad = b; bad.wetness = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { return PreparedMaterialWetness(bad); }, "invalid base accepted");
}
}
int main() {
    try { response(); samplesAndOwnership(); validation(); std::cout << "material wetness response passed\n"; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

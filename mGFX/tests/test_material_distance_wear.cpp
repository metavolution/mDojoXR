// CPU-only contract for the real distance-driven material recipe function.
#include "mgfx/nature/ProceduralMaterial.h"
#include <bit>
#include <cfenv>
#include <cstdlib>
#include <new>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>
#include <string_view>

#ifdef MGFX_TEST_WEAR_VALIDATION_COUNTER
namespace mgfx::nature { extern unsigned testWearValidationCount; }
namespace { bool countAllocations = false; unsigned allocationCount = 0; }
void* operator new(std::size_t size) {
    if (countAllocations) ++allocationCount;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#endif

namespace {
using namespace mgfx::nature;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

template<class Function>
void rejects(Function&& function, const char* message) {
    bool rejected = false;
    try { (void)function(); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, message);
}

SurfaceMaterialRecipe baseRecipe() {
    SurfaceMaterialRecipe base{};
    base.generatorVersion = SurfaceMaterialRecipe::kLegacyGeneratorVersion;
    base.family = MaterialFamily::BrickWall;
    base.seed = 917;
    base.tileMeters = 8;
    base.grainMeters = 1;
    base.hue = 0.75f;
    base.brickAspect = 3;
    base.petrify = 0.5f;
    base.corrosion = 0.25f;
    base.damageUvX = 0.375f;
    base.damageUvY = 0.625f;
    base.wetness = 0.375f;
    return base;
}
void identityAndSteps() {
    const auto base = baseRecipe();
    const auto saved = base;
    const MaterialWearProfile profile{8.0, 32};
    const auto zero = materialRecipeWithWear(base, 0.0, profile);
    check(zero == base && zero.corrosion == 0.25f,
          "base corrosion was not preserved at zero distance");
    const auto half = materialRecipeWithWear(base, 4.0, profile);
    check(half.corrosion == 0.625f, "wear lost authored corrosion during interpolation");
    const auto lower = materialRecipeWithWear(base, 1.5, profile);
    const auto inside = materialRecipeWithWear(base, 1.7, profile);
    check(lower.corrosion == 0.390625f && inside == lower,
          "wear did not quantize downward to the same recipe");
    const auto below = materialRecipeWithWear(base, std::nextafter(1.75, 0.0), profile);
    const auto threshold = materialRecipeWithWear(base, 1.75, profile);
    check(below == lower && threshold.corrosion == 0.4140625f && threshold != lower,
          "wear step threshold did not advance exactly");
    auto untouched = threshold;
    untouched.corrosion = base.corrosion;
    check(untouched == base && base == saved, "wear changed another field or mutated the base");
    const auto full = materialRecipeWithWear(base, 8.0, profile);
    const auto beyond = materialRecipeWithWear(base, 12.0, profile);
    check(full.corrosion == 1.0f && beyond == full, "wear failed to saturate at full distance");
    const auto push = materialGeneratePush(inside, 512);
    check(push.extent == 512 && push.seed == base.seed &&
          push.family == static_cast<std::uint32_t>(base.family) &&
          push.tileMeters == base.tileMeters && push.grainMeters == base.grainMeters && push.hue == base.hue,
          "wear recipe was not accepted by the existing generation API");
}
void monotonicAndBounded() {
    const auto base = baseRecipe();
    const MaterialWearProfile profile{8.0, 32};
    std::set<float> values;
    float previous = -1.0f;
    for (unsigned i = 0; i <= 4096; ++i) {
        const double distance = 10.0 * static_cast<double>(i) / 4096.0;
        const auto value = materialRecipeWithWear(base, distance, profile);
        check(value.corrosion >= previous && value.corrosion <= 1.0f,
              "wear regressed or exceeded saturation");
        previous = value.corrosion;
        values.insert(value.corrosion);
    }
    check(values.size() == 33, "wear exceeded or missed its bounded number of steps");
    auto fullyWorn = base;
    fullyWorn.corrosion = 1.0f;
    check(materialRecipeWithWear(fullyWorn, 0.0, profile) == fullyWorn &&
          materialRecipeWithWear(fullyWorn, 4.0, profile) == fullyWorn &&
          materialRecipeWithWear(fullyWorn, 8.0, profile) == fullyWorn,
          "already-worn base did not remain saturated");
}
void limits() {
    const auto base = baseRecipe();
    const MaterialWearProfile one{8.0, 1};
    check(materialRecipeWithWear(base, 7.0, one) == base &&
          materialRecipeWithWear(base, 8.0, one).corrosion == 1.0f,
          "single-step profile did not hold until saturation");
    const MaterialWearProfile many{8.0, std::numeric_limits<std::uint32_t>::max()};
    const auto half = materialRecipeWithWear(base, 4.0, many);
    check(half.corrosion == 0.625f && validateMaterialRecipe(half).empty(),
          "maximum-step profile did not yield a valid midpoint");
    const MaterialWearProfile tiny{std::numeric_limits<double>::denorm_min(), 32};
    std::feclearexcept(FE_ALL_EXCEPT);
    const auto far = materialRecipeWithWear(base, std::numeric_limits<double>::max(), tiny);
    check(far.corrosion == 1.0f && !(std::fetestexcept(FE_OVERFLOW) & FE_OVERFLOW),
          "saturated wear overflowed during distance division");
}
void invalidInputs() {
    const auto base = baseRecipe();
    const auto inf = std::numeric_limits<double>::infinity();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (double distance : {-1.0, inf, -inf, nan}) {
        rejects([&] { return materialRecipeWithWear(base, distance); },
                "invalid traveled distance was accepted");
    }
    for (double full : {0.0, -1.0, inf, -inf, nan}) {
        rejects([&] { return materialRecipeWithWear(base, 1.0, MaterialWearProfile{full, 32}); },
                "invalid full-wear distance was accepted");
    }
    rejects([&] { return materialRecipeWithWear(base, 1.0, MaterialWearProfile{8.0, 0}); },
            "zero wear steps were accepted");
    for (auto family : {MaterialFamily::FoliageCard, MaterialFamily::BankFoliageCard}) {
        auto leaf = base; leaf.family = family;
        rejects([&] { return materialRecipeWithWear(leaf, 0.0); },
                "foliage wear was accepted although corrosion is ignored");
    }
    auto invalid = base;
    invalid.corrosion = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { return materialRecipeWithWear(invalid, 1.0); }, "invalid base recipe was accepted");
    invalid = base;
    invalid.generatorVersion = 99;
    rejects([&] { return materialRecipeWithWear(invalid, 1.0); }, "invalid generator version was accepted");
}
void preparedWear() {
    auto base = baseRecipe();
    const auto original = base;
    MaterialWearProfile profile{8.0, 4};
    const PreparedMaterialWear prepared(base, profile);
    const auto copy = prepared;
    base.seed = 999; base.corrosion = 0.9f;
    profile.metersToFullWear = 1.0; profile.steps = 1;
    check(prepared.sampleDistance(1.7) == materialRecipeWithWear(original, 1.7, {8.0, 4}) &&
          copy.sampleDistance(1.7) == prepared.sampleDistance(1.7),
          "prepared wear lost owned base or profile snapshot");
    const auto detached = [] {
        auto localBase = baseRecipe();
        MaterialWearProfile localProfile{8.0, 32};
        return PreparedMaterialWear(localBase, localProfile);
    }();
    check(detached.sampleDistance(4.0) == prepared.sampleDistance(4.0),
          "prepared wear borrowed destroyed authoring storage");
    for (const auto family : {MaterialFamily::Soil, MaterialFamily::Sand, MaterialFamily::Rock,
                              MaterialFamily::Vegetation, MaterialFamily::Bark, MaterialFamily::BrickWall}) {
        auto recipe = original;
        recipe.family = family;
        for (const auto steps : {1u, 32u, std::numeric_limits<std::uint32_t>::max()}) {
            const MaterialWearProfile limits{8.0, steps};
            const PreparedMaterialWear owner(recipe, limits);
            for (double distance : {0.0, std::numeric_limits<double>::denorm_min(),
                                    0.3, 1.5, std::nextafter(1.75, 0.0), 1.75,
                                    4.0, std::nextafter(8.0, 0.0), 8.0,
                                    std::numeric_limits<double>::max()}) {
                const auto expected = materialRecipeWithWear(recipe, distance, limits);
                const auto actual = owner.sampleDistance(distance);
                check(actual == expected &&
                      std::bit_cast<std::uint32_t>(actual.corrosion) == std::bit_cast<std::uint32_t>(expected.corrosion),
                      "prepared wear differs from stateless wear");
            }
        }
    }
    const MaterialWearProfile tiny{std::numeric_limits<double>::denorm_min(), 32};
    const PreparedMaterialWear tinyOwner(original, tiny);
    std::feclearexcept(FE_ALL_EXCEPT);
    check(tinyOwner.sampleDistance(std::numeric_limits<double>::max()) ==
          materialRecipeWithWear(original, std::numeric_limits<double>::max(), tiny) &&
          !(std::fetestexcept(FE_OVERFLOW) & FE_OVERFLOW),
          "prepared saturation changed extreme-distance behavior");
    const auto inf = std::numeric_limits<double>::infinity();
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    for (const double invalid : {-1.0, inf, -inf, nan})
        rejects([&] { return prepared.sampleDistance(invalid); }, "prepared wear accepted invalid distance");
    for (const double invalid : {0.0, -1.0, inf, -inf, nan})
        rejects([&] { return PreparedMaterialWear(original, {invalid, 32}); }, "prepared wear accepted invalid profile");
    rejects([&] { return PreparedMaterialWear(original, {8.0, 0}); }, "prepared wear accepted zero steps");
    auto bad = original; bad.corrosion = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { return PreparedMaterialWear(bad); }, "prepared wear accepted invalid recipe");
    for (const auto family : {MaterialFamily::FoliageCard, MaterialFamily::BankFoliageCard}) {
        auto leaf = original; leaf.family = family;
        rejects([&] { return PreparedMaterialWear(leaf); }, "prepared wear accepted foliage");
    }
    bool baseFirst = false;
    try { (void)materialRecipeWithWear(bad, -1.0, {0.0, 0}); }
    catch (const std::invalid_argument& e) {
        baseFirst = std::string_view(e.what()) == "invalid material transition or brick parameters";
    }
    check(baseFirst, "stateless wear changed validation precedence");
    auto leaf = original; leaf.family = MaterialFamily::FoliageCard;
    bool foliageFirst = false;
    try { (void)materialRecipeWithWear(leaf, -1.0, {0.0, 0}); }
    catch (const std::invalid_argument& e) {
        foliageFirst = std::string_view(e.what()) == "distance wear is unavailable for foliage materials";
    }
    check(foliageFirst, "stateless wear changed foliage validation precedence");
#ifdef MGFX_TEST_WEAR_VALIDATION_COUNTER
    testWearValidationCount = 0;
    const PreparedMaterialWear observed(original, {8.0, 32});
    check(testWearValidationCount == 1, "prepared wear did not validate base once");
    allocationCount = 0;
    countAllocations = true;
    const auto hot = observed.sampleDistance(4.0);
    const auto endpoint = observed.sampleDistance(8.0);
    countAllocations = false;
    check(allocationCount == 0 && hot.corrosion == 0.625f && endpoint.corrosion == 1.0f,
          "prepared wear allocated during valid samples");
    check(testWearValidationCount == 1, "prepared wear revalidated base while sampling");
#endif
}
void nonDyadicWearBoundary() {
    static_assert(std::numeric_limits<double>::is_iec559 &&
                  std::numeric_limits<double>::radix == 2 &&
                  std::numeric_limits<double>::digits == 53 &&
                  std::numeric_limits<double>::max_exponent == 1024,
                  "wear boundary requires IEEE 754 binary64 double");
    check(std::fegetround() == FE_TONEAREST, "wear boundary requires round-to-nearest");
    const double q = 5.0 / 6.0;
    const double x = std::nextafter(q, 0.0);
    volatile double witness = x;
    check(x < q && witness * 6.0 == 5.0, "wear boundary rounding witness failed");
    const float belowExpected = static_cast<float>(4.0 / 6.0);
    const float atExpected = static_cast<float>(5.0 / 6.0);
    check(belowExpected != atExpected, "wear boundary levels merged after float conversion");

    auto base = baseRecipe();
    base.corrosion = 0.0f;
    const auto saved = base;
    const MaterialWearProfile profile{1.0, 6};
    const PreparedMaterialWear prepared(base, profile);
    const auto verify = [&](const auto& sample, const char* belowMessage,
                            const char* atMessage) {
        const auto zero = sample(0.0);
        const auto below = sample(x);
        const auto at = sample(q);
        const auto full = sample(1.0);
        check(below.corrosion == belowExpected, belowMessage);
        check(at.corrosion == atExpected, atMessage);
        check(zero == base && full.corrosion == 1.0f,
              "wear boundary endpoints were not exact");
        for (auto result : {zero, below, at, full}) {
            result.corrosion = base.corrosion;
            check(result == base, "wear boundary changed a noncorrosion field");
        }
    };
    verify([&](double distance) { return materialRecipeWithWear(base, distance, profile); },
           "stateless wear rounded above the six-step boundary",
           "stateless wear missed the six-step boundary");
    verify([&](double distance) { return prepared.sampleDistance(distance); },
           "prepared wear rounded above the six-step boundary",
           "prepared wear missed the six-step boundary");
    check(base == saved, "wear boundary mutated the base");
}
}
int main() {
    try {
        identityAndSteps(); monotonicAndBounded(); limits(); invalidInputs(); preparedWear(); nonDyadicWearBoundary();
        std::cout << "material distance wear passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

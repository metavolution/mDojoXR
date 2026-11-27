// CPU-only checks for prepared distance-driven ping-pong playback.
#include "mgfx/nature/ProceduralMaterial.h"

#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace {
bool countAllocations = false;
unsigned allocationCount = 0;
}

void* operator new(std::size_t size) {
    if (countAllocations) ++allocationCount;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

namespace {
using namespace mgfx::nature;

static_assert(sizeof(SurfaceMaterialRecipe) == 48);
static_assert(static_cast<unsigned>(MaterialRecipeInterpolation::Linear) == 0);
static_assert(static_cast<unsigned>(MaterialRecipeInterpolation::Smoothstep) == 1);
static_assert(static_cast<unsigned>(MaterialRecipeInterpolation::Hold) == 2);
static_assert(static_cast<unsigned>(MaterialRecipeInterpolation::Smootherstep) == 3);

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Function>
void rejects(Function&& operation, const char* message) {
    bool rejected = false;
    try { (void)operation(); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, message);
}

SurfaceMaterialRecipe recipe(float hue) {
    SurfaceMaterialRecipe result;
    result.seed = 1234;
    result.hue = hue;
    result.wetness = hue;
    return result;
}

void normalPlayback() {
    const auto first = recipe(0.0f);
    const auto middle = recipe(0.5f);
    const auto last = recipe(1.0f);
    const std::array stops{MaterialRecipeStop{0.0, first}, MaterialRecipeStop{0.25, middle},
                           MaterialRecipeStop{0.75, middle}, MaterialRecipeStop{1.0, last}};
    const MaterialRecipeSequence sequence(stops, 4);
    constexpr double leg = 8.0;
    check(sequence.samplePingPongDistance(0.0, leg) == first &&
          sequence.samplePingPongDistance(-0.0, leg) == first, "start differs");
    check(sequence.samplePingPongDistance(2.0, leg) == middle &&
          sequence.samplePingPongDistance(4.0, leg) == middle &&
          sequence.samplePingPongDistance(6.0, leg) == middle, "authored hold differs");
    check(sequence.samplePingPongDistance(8.0, leg) == last &&
          sequence.samplePingPongDistance(16.0, leg) == first &&
          sequence.samplePingPongDistance(24.0, leg) == last, "leg endpoints differ");
    const std::array slopedStops{MaterialRecipeStop{0.0, first}, MaterialRecipeStop{1.0, last}};
    const MaterialRecipeSequence sloped(slopedStops, 4);
    for (double distance : {4.0, 12.0, 20.0, 28.0})
        check(sloped.samplePingPongDistance(distance, leg) == middle,
              "half-leg quotient tie did not select midpoint");
    check(sequence.samplePingPongDistance(1.0, leg) == sequence.sample(0.125) &&
          sequence.samplePingPongDistance(1.2, leg) == sequence.sample(0.125),
          "forward quantization differs");
    check(sequence.samplePingPongDistance(9.0, leg) == sequence.sample(0.875) &&
          sequence.samplePingPongDistance(15.0, leg) == sequence.sample(0.125) &&
          sequence.samplePingPongDistance(1.0, leg) == sequence.samplePingPongDistance(15.0, leg),
          "reverse playback differs");
    // Independent normal-range triangle oracle, using floor and a doubled
    // period only where both operations are safely representable.
    for (unsigned i = 0; i <= 8192; ++i) {
        const double distance = static_cast<double>(i) / 64.0;
        const double phase = distance - std::floor(distance / (2.0 * leg)) * (2.0 * leg);
        const double progress = phase <= leg ? phase / leg : (2.0 * leg - phase) / leg;
        check(sequence.samplePingPongDistance(distance, leg) == sequence.sample(progress),
              "triangle oracle differs");
    }
}

void interpolationModes() {
    const auto first = recipe(0.0f);
    const auto middle = recipe(0.5f);
    const auto last = recipe(1.0f);
    using Mode = MaterialRecipeInterpolation;
    const std::array smooth{MaterialRecipeStop{0.0, first, Mode::Smoothstep},
                            MaterialRecipeStop{1.0, last}};
    const MaterialRecipeSequence eased(smooth, 32);
    for (const auto& [progress, expected] :
         std::array{std::pair{0.25, 5.0f / 32.0f}, std::pair{0.5, 16.0f / 32.0f},
                    std::pair{0.75, 27.0f / 32.0f}}) {
        check(eased.sample(progress).hue == expected && eased.sample(progress).wetness == expected &&
              sampleMaterialRecipeStops(smooth, progress, 32).hue == expected &&
              sampleMaterialRecipeStops(smooth, progress, 32).wetness == expected,
              "smoothstep slope differs");
    }
    check(eased.sample(std::nextafter(1.0, 0.0)).hue == 31.0f / 32.0f &&
          eased.sample(1.0) == last, "smoothstep reached terminal recipe early");

    const std::array mixed{MaterialRecipeStop{0.0, first, Mode::Hold},
                           MaterialRecipeStop{0.5, middle, Mode::Smoothstep},
                           MaterialRecipeStop{1.0, last, Mode::Hold}};
    const MaterialRecipeSequence sequence(mixed, 32);
    check(sequence.sample(0.25) == first &&
          sequence.sample(std::nextafter(0.5, 0.0)) == first &&
          sequence.sample(0.5) == middle && sequence.sample(1.0) == last,
          "hold interval or exact stop differs");
    check(sequence.sample(0.625).hue == 0.5f + 0.5f * (5.0f / 32.0f) &&
          sequence.sample(0.875).hue == 0.5f + 0.5f * (27.0f / 32.0f),
          "smoothstep must use local interval progress");
    check(sequence.samplePingPongDistance(5.0, 8.0) == sequence.sample(0.625) &&
          sequence.samplePingPongDistance(11.0, 8.0) == sequence.sample(0.625) &&
          sequence.samplePingPongDistance(12.0, 8.0) == middle &&
          sequence.samplePingPongDistance(14.0, 8.0) == first,
          "reverse playback must use the same authored progress mapping");

    const std::array legacy{MaterialRecipeStop{0.0, first}, MaterialRecipeStop{1.0, last}};
    const std::array explicitLinear{MaterialRecipeStop{0.0, first, Mode::Linear},
                                    MaterialRecipeStop{1.0, last, Mode::Linear}};
    const MaterialRecipeSequence legacySequence(legacy, 32);
    const MaterialRecipeSequence linearSequence(explicitLinear, 32);
    for (unsigned i = 0; i <= 256; ++i) {
        const double progress = static_cast<double>(i) / 256.0;
        check(legacySequence.sample(progress) == linearSequence.sample(progress) &&
              legacySequence.sample(progress) == interpolateMaterialRecipe(first, last, progress, 32) &&
              sampleMaterialRecipeStops(legacy, progress, 32) == linearSequence.sample(progress),
              "legacy linear interpolation differs");
    }

    for (std::size_t index = 0; index < mixed.size(); ++index) {
        auto invalid = mixed;
        invalid[index].interpolation = static_cast<Mode>(255);
        rejects([&] { return MaterialRecipeSequence(invalid, 32); },
                "constructor accepted invalid interpolation");
        for (double endpoint : {0.0, 0.5, 1.0})
            rejects([&] { return sampleMaterialRecipeStops(invalid, endpoint, 32); },
                    "stateless endpoint sample accepted invalid interpolation");
    }
}

void smootherstepInterpolation() {
    using Mode = MaterialRecipeInterpolation;
    const auto first = recipe(0.0f);
    const auto last = recipe(1.0f);
    const std::array stops{MaterialRecipeStop{0.0, first, Mode::Smootherstep},
                           MaterialRecipeStop{1.0, last}};
    const MaterialRecipeSequence sequence(stops, 512);
    // Exact dyadic values of the quintic, independent of the implementation.
    for (const auto& [progress, value] :
         std::array{std::pair{0.25, 53.0f / 512.0f}, std::pair{0.5, 0.5f},
                    std::pair{0.75, 459.0f / 512.0f}}) {
        auto expected = first;
        expected.hue = expected.wetness = value;
        check(sequence.sample(progress) == expected &&
              sampleMaterialRecipeStops(stops, progress, 512) == expected,
              "smootherstep analytic value differs");
    }
    check(sequence.sample(0.0) == first && sequence.sample(1.0) == last &&
          sequence.sample(std::numeric_limits<double>::denorm_min()) == first &&
          sequence.sample(std::nextafter(1.0, 0.0)).hue == 511.0f / 512.0f,
          "smootherstep endpoint discipline differs");
    float previous = 0.0f;
    for (unsigned i = 0; i <= 1024; ++i) {
        const auto sampled = sequence.sample(static_cast<double>(i) / 1024.0);
        check(sampled.hue >= previous && sampled.hue >= 0.0f && sampled.hue <= 1.0f &&
              sampled.hue == sampled.wetness, "smootherstep is not bounded and monotonic");
        previous = sampled.hue;
    }
    const std::array mixed{MaterialRecipeStop{0.0, first, Mode::Hold},
                           MaterialRecipeStop{0.25, first, Mode::Smootherstep},
                           MaterialRecipeStop{0.75, last, Mode::Hold},
                           MaterialRecipeStop{1.0, last}};
    const MaterialRecipeSequence local(mixed, 512);
    check(local.sample(0.125) == first && local.sample(0.25) == first &&
          local.sample(0.375).hue == 53.0f / 512.0f &&
          local.sample(0.75) == last && local.sample(0.9) == last &&
          local.samplePingPongDistance(3.0, 8.0) == local.sample(0.375) &&
          local.samplePingPongDistance(13.0, 8.0) == local.sample(0.375),
          "smootherstep local progress, hold or reverse playback differs");
    allocationCount = 0;
    countAllocations = true;
    const auto prepared = sequence.sample(0.25);
    const auto stateless = sampleMaterialRecipeStops(stops, 0.25, 512);
    countAllocations = false;
    check(allocationCount == 0 && prepared == stateless,
          "smootherstep sampling allocated or differed");
}

void validationAndLimits() {
    const auto first = recipe(0.0f);
    const auto last = recipe(1.0f);
    const std::array stops{MaterialRecipeStop{0.0, first}, MaterialRecipeStop{1.0, last}};
    const MaterialRecipeSequence sequence(stops, 1);
    const double max = std::numeric_limits<double>::max();
    const double tiny = std::numeric_limits<double>::denorm_min();
    const double infinity = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double invalid : {-1.0, -infinity, infinity, nan}) {
        rejects([&] { return sequence.samplePingPongDistance(invalid, 1.0); },
                "invalid distance accepted");
    }
    for (double invalid : {-1.0, -0.0, 0.0, -infinity, infinity, nan}) {
        rejects([&] { return sequence.samplePingPongDistance(0.0, invalid); },
                "invalid leg length accepted");
    }
    check(sequence.samplePingPongDistance(max, max) == last &&
          sequence.samplePingPongDistance(max, max / 2.0) == first &&
          sequence.samplePingPongDistance(max, tiny) == first &&
          sequence.samplePingPongDistance(tiny, tiny) == last &&
          sequence.samplePingPongDistance(2.0 * tiny, tiny) == first &&
          sequence.samplePingPongDistance(3.0 * tiny, tiny) == last,
          "extreme finite endpoint or parity differs");
    check(sequence.samplePingPongDistance(tiny, max) == first,
          "underflowing interior fraction differs");
    check(sequence.samplePingPongDistance(std::nextafter(max, 0.0), max) == first &&
          sequence.samplePingPongDistance(std::nextafter(8.0, 0.0), 8.0) == first &&
          sequence.samplePingPongDistance(std::nextafter(8.0, infinity), 8.0) == first &&
          sequence.samplePingPongDistance(8.0, 8.0) == last &&
          sequence.samplePingPongDistance(std::nextafter(16.0, 0.0), 8.0) == first &&
          sequence.samplePingPongDistance(std::nextafter(16.0, infinity), 8.0) == first,
          "interior rounded to endpoint or boundary differs");
}

void allocationFree() {
    const std::array stops{MaterialRecipeStop{0.0, recipe(0.0f)},
                           MaterialRecipeStop{1.0, recipe(1.0f)}};
    const MaterialRecipeSequence sequence(stops, 16);
    allocationCount = 0;
    countAllocations = true;
    const auto a = sequence.samplePingPongDistance(0.0, 8.0);
    const auto b = sequence.samplePingPongDistance(5.0, 8.0);
    const auto c = sequence.samplePingPongDistance(8.0, 8.0);
    const auto d = sequence.samplePingPongDistance(11.0, 8.0);
    const auto e = sequence.samplePingPongDistance(std::numeric_limits<double>::max(),
                                                   std::numeric_limits<double>::denorm_min());
    countAllocations = false;
    check(allocationCount == 0 && a == stops[0].recipe && c == stops[1].recipe &&
          b == d && e == stops[0].recipe, "valid samples allocated or differed");

    using Mode = MaterialRecipeInterpolation;
    const std::array mixed{MaterialRecipeStop{0.0, recipe(0.0f), Mode::Hold},
                           MaterialRecipeStop{0.5, recipe(0.5f), Mode::Smoothstep},
                           MaterialRecipeStop{1.0, recipe(1.0f)}};
    const MaterialRecipeSequence mixedSequence(mixed, 32);
    allocationCount = 0;
    countAllocations = true;
    const auto hold = mixedSequence.sample(0.25);
    const auto smooth = mixedSequence.sampleDistance(5.0, 8.0);
    const auto statelessHold = sampleMaterialRecipeStops(mixed, 0.25, 32);
    const auto statelessSmooth = sampleMaterialRecipeStops(mixed, 0.625, 32);
    countAllocations = false;
    check(allocationCount == 0 && hold == mixed[0].recipe && hold == statelessHold &&
          smooth == statelessSmooth, "interpolated samples allocated or differed");
}
}

int main() {
    try {
        normalPlayback();
        interpolationModes();
        smootherstepInterpolation();
        validationAndLimits();
        allocationFree();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}

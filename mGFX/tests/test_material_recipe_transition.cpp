#include "mgfx/nature/ProceduralMaterial.h"

#include <array>
#include <cfenv>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace {
using namespace mgfx::nature;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class F>
void rejects(F&& call, const char* message) {
    bool rejected = false;
    try { call(); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, message);
}

constexpr std::array fields{
    &SurfaceMaterialRecipe::tileMeters, &SurfaceMaterialRecipe::grainMeters,
    &SurfaceMaterialRecipe::hue, &SurfaceMaterialRecipe::brickAspect,
    &SurfaceMaterialRecipe::petrify, &SurfaceMaterialRecipe::corrosion,
    &SurfaceMaterialRecipe::damageUvX, &SurfaceMaterialRecipe::damageUvY,
    &SurfaceMaterialRecipe::wetness};

SurfaceMaterialRecipe startRecipe() {
    SurfaceMaterialRecipe r;
    r.family = MaterialFamily::BrickWall;
    r.seed = 73;
    r.tileMeters = 4.0f; r.grainMeters = 0.5f; r.hue = 0.125f;
    r.brickAspect = 1.0f; r.petrify = 0.125f; r.corrosion = 0.75f;
    r.damageUvX = 0.25f; r.damageUvY = 0.875f; r.wetness = 0.0f;
    return r;
}

SurfaceMaterialRecipe endRecipe() {
    auto r = startRecipe();
    r.tileMeters = 8.0f; r.grainMeters = 1.5f; r.hue = 0.875f;
    r.brickAspect = 5.0f; r.petrify = 0.875f; r.corrosion = 0.25f;
    r.damageUvX = 0.75f; r.damageUvY = 0.125f; r.wetness = 1.0f;
    return r;
}

void endpointsAndMidpoint() {
    const auto from = startRecipe(), to = endRecipe();
    check(interpolateMaterialRecipe(from, to, 0.0) == from, "start endpoint differs");
    check(interpolateMaterialRecipe(from, to, 1.0) == to, "end endpoint differs");
    const auto middle = interpolateMaterialRecipe(from, to, 0.5, 8);
    constexpr std::array expected{6.0f, 1.0f, 0.5f, 3.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    static_assert(expected.size() == fields.size());
    check(middle.family == from.family && middle.seed == from.seed &&
          middle.generatorVersion == from.generatorVersion, "identity changed");
    for (std::size_t i = 0; i < fields.size(); ++i)
        check(middle.*fields[i] == expected[i], "midpoint channel differs");
    check(interpolateMaterialRecipe(from, to, 0.51, 8) == middle,
          "same-bin recipes differ");
    for (auto family : {MaterialFamily::FoliageCard, MaterialFamily::BankFoliageCard}) {
        auto a = from, b = to;
        a.family = b.family = family;
        a.generatorVersion = b.generatorVersion = SurfaceMaterialRecipe::kLegacyGeneratorVersion;
        const auto sample = interpolateMaterialRecipe(a, b, 0.5, 8);
        check(sample.family == family && sample.generatorVersion == a.generatorVersion &&
              sample.petrify == 0.5f && validateMaterialRecipe(sample).empty(),
              "foliage or legacy recipe transition differs");
    }
}

void boundariesAndOrder() {
    const auto from = startRecipe(), to = endRecipe();
    constexpr std::uint32_t steps = 8;
    std::vector<SurfaceMaterialRecipe> levels;
    for (std::uint32_t i = 0; i <= steps; ++i) {
        const double boundary = static_cast<double>(i) / steps;
        const auto current = interpolateMaterialRecipe(from, to, boundary, steps);
        levels.push_back(current);
        if (i != 0) {
            check(interpolateMaterialRecipe(from, to, std::nextafter(boundary, 0.0), steps)
                      == levels[i - 1], "below boundary selected wrong level");
            for (auto field : fields) {
                if (from.*field < to.*field)
                    check(levels[i - 1].*field <= current.*field, "increasing field regressed");
                else
                    check(levels[i - 1].*field >= current.*field, "decreasing field regressed");
            }
        }
        if (i != steps)
            check(interpolateMaterialRecipe(from, to, std::nextafter(boundary, 1.0), steps)
                      == current, "above boundary selected wrong level");
    }
    std::size_t changes = 0;
    auto previous = interpolateMaterialRecipe(from, to, 0.0, steps);
    for (unsigned i = 1; i <= 1024; ++i) {
        const auto current = interpolateMaterialRecipe(from, to, double(i) / 1024.0, steps);
        if (current != previous) ++changes;
        previous = current;
    }
    check(changes <= steps, "too many quantized levels");
    for (std::uint32_t i = steps + 1; i-- > 0;)
        check(interpolateMaterialRecipe(from, to, double(i) / steps, steps) == levels[i],
              "reverse sampling retained state");
}

void validation() {
    const auto from = startRecipe(), to = endRecipe();
    check(SurfaceMaterialRecipe{}.wetness == 0.0f, "default recipe is not dry");
    auto dryTo = to; dryTo.wetness = 0.0f;
    const std::array dryStops{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{1.0, dryTo}};
    check(interpolateMaterialRecipe(from, dryTo, 0.5).wetness == 0.0f &&
          MaterialRecipeSequence(dryStops).sample(0.5).wetness == 0.0f,
          "dry interpolation changed wetness");
    for (float value : {0.0f, 1.0f}) {
        auto valid = from; valid.wetness = value;
        check(validateMaterialRecipe(valid).empty(), "wetness endpoint rejected");
    }
    for (float value : {-0.01f, 1.01f, std::numeric_limits<float>::infinity(),
                        -std::numeric_limits<float>::infinity(),
                        std::numeric_limits<float>::quiet_NaN()}) {
        auto invalidWetness = from; invalidWetness.wetness = value;
        check(!validateMaterialRecipe(invalidWetness).empty(), "invalid wetness accepted");
        rejects([&] { (void)interpolateMaterialRecipe(invalidWetness, to, 1.0); },
                "invalid wetness transition accepted");
        const std::array stops{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{1.0, invalidWetness}};
        rejects([&] { (void)MaterialRecipeSequence(stops); }, "invalid wetness sequence accepted");
    }
    for (double p : {0.0, 1.0}) {
        auto mismatch = to; mismatch.seed++;
        rejects([&] { (void)interpolateMaterialRecipe(from, mismatch, p); }, "seed mismatch accepted");
        mismatch = to; mismatch.family = MaterialFamily::Rock;
        rejects([&] { (void)interpolateMaterialRecipe(from, mismatch, p); }, "family mismatch accepted");
        mismatch = to; mismatch.generatorVersion = SurfaceMaterialRecipe::kLegacyGeneratorVersion;
        rejects([&] { (void)interpolateMaterialRecipe(from, mismatch, p); }, "generator mismatch accepted");
    }
    auto invalid = from; invalid.grainMeters = 0.0f;
    rejects([&] { (void)interpolateMaterialRecipe(invalid, to, 1.0); }, "invalid start accepted");
    invalid = to; invalid.petrify = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)interpolateMaterialRecipe(from, invalid, 0.0); }, "invalid end accepted");
    for (double p : {-0.01, 1.01, std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()})
        rejects([&] { (void)interpolateMaterialRecipe(from, to, p); }, "invalid progress accepted");
    for (double p : {0.0, 0.5, 1.0})
        rejects([&] { (void)interpolateMaterialRecipe(from, to, p, 0); }, "zero steps accepted");
}

void extremeStepsAndDimensions() {
    const auto from = startRecipe(), to = endRecipe();
    check(interpolateMaterialRecipe(from, to, std::nextafter(1.0, 0.0), 1) == from,
          "one-step transition changed early");
    constexpr auto maxSteps = std::numeric_limits<std::uint32_t>::max();
    check(interpolateMaterialRecipe(from, to, std::numeric_limits<double>::denorm_min(), maxSteps) == from,
          "tiny progress changed first bin");
    const auto half = interpolateMaterialRecipe(from, to, 0.5, maxSteps);
    check(half.tileMeters == 6.0f && half.hue == 0.5f && validateMaterialRecipe(half).empty(),
          "maximum step count produced invalid result");
    auto low = from, high = to;
    low.tileMeters = 1.0f; low.grainMeters = low.tileMeters / 32.0f;
    high.tileMeters = 1000.0f; high.grainMeters = high.tileMeters / 32.0f;
    for (unsigned i = 0; i <= 257; ++i) {
        const double p = double(i) / 257.0;
        for (const auto& r : {interpolateMaterialRecipe(low, high, p, 257),
                              interpolateMaterialRecipe(high, low, p, 257)})
            check(validateMaterialRecipe(r).empty() && r.grainMeters >= r.tileMeters / 32.0f &&
                  r.grainMeters <= r.tileMeters, "interpolated dimensions invalid");
    }
    low.grainMeters = low.tileMeters; high.grainMeters = high.tileMeters;
    for (unsigned i = 0; i <= 257; ++i) {
        const auto r = interpolateMaterialRecipe(low, high, double(i) / 257.0, 257);
        check(validateMaterialRecipe(r).empty(), "upper-bound dimensions invalid");
    }
}

void checkChannels(const SurfaceMaterialRecipe& recipe, const std::array<float, fields.size()>& expected,
                   const char* message) {
    for (std::size_t i = 0; i < fields.size(); ++i)
        check(recipe.*fields[i] == expected[i], message);
}

void stopSampling() {
    const auto from = startRecipe(), to = endRecipe();
    const std::array stops{
        MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.25, to},
        MaterialRecipeStop{0.75, from}, MaterialRecipeStop{1.0, to}};
    const std::array two{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{1.0, to}};
    constexpr std::array half{6.0f, 1.0f, 0.5f, 3.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    constexpr std::array nearTo{7.0f, 1.25f, 0.6875f, 4.0f,
                                0.6875f, 0.375f, 0.625f, 0.3125f, 0.75f};
    constexpr std::array nearFrom{5.0f, 0.75f, 0.3125f, 2.0f,
                                  0.3125f, 0.625f, 0.375f, 0.6875f, 0.25f};
    check(sampleMaterialRecipeStops(stops, 0.0, 4) == from, "stop start differs");
    check(sampleMaterialRecipeStops(stops, 0.25, 4) == to, "middle stop differs");
    check(sampleMaterialRecipeStops(stops, 0.75, 4) == from, "second middle stop differs");
    check(sampleMaterialRecipeStops(stops, 1.0, 4) == to, "stop end differs");
    checkChannels(sampleMaterialRecipeStops(two, 0.5), half, "two-stop default sample differs");
    checkChannels(sampleMaterialRecipeStops(stops, 0.125, 4), half, "first segment channels differ");
    checkChannels(sampleMaterialRecipeStops(stops, 0.375, 4), nearTo, "second segment channels differ");
    checkChannels(sampleMaterialRecipeStops(stops, 0.625, 4), nearFrom, "second segment later channels differ");
    checkChannels(sampleMaterialRecipeStops(stops, 0.875, 4), half, "last segment channels differ");
    checkChannels(sampleMaterialRecipeStops(stops, std::nextafter(0.25, 0.0), 4), nearTo,
                  "below stop selected wrong level");
    check(sampleMaterialRecipeStops(stops, std::nextafter(0.25, 1.0), 4) == to,
          "above stop selected wrong level");
    check(sampleMaterialRecipeStops(stops, std::nextafter(0.375, 0.0), 4) == to,
          "below local boundary selected wrong level");
    checkChannels(sampleMaterialRecipeStops(stops, std::nextafter(0.375, 1.0), 4), nearTo,
                  "above local boundary selected wrong level");
    check(sampleMaterialRecipeStops(stops, 0.4, 4) == sampleMaterialRecipeStops(stops, 0.375, 4),
          "local quantization bin differs");
    const std::array held{
        MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.25, to},
        MaterialRecipeStop{0.75, to}, MaterialRecipeStop{1.0, from}};
    for (double p : {0.25, 0.3, 0.5, 0.74, 0.75})
        check(sampleMaterialRecipeStops(held, p, 4) == to, "equal adjacent stops did not hold");
    constexpr std::array positions{0.0, 0.125, 0.25, 0.375, 0.625, 0.75, 0.875, 1.0};
    std::array<SurfaceMaterialRecipe, positions.size()> forward{};
    for (std::size_t i = 0; i < positions.size(); ++i)
        forward[i] = sampleMaterialRecipeStops(stops, positions[i], 4);
    for (std::size_t i = positions.size(); i-- > 0;) {
        check(sampleMaterialRecipeStops(stops, positions[i], 4) == forward[i],
              "reverse stop sampling retained state");
        check(sampleMaterialRecipeStops(stops, positions[i], 4) == forward[i],
              "repeated stop sampling retained state");
    }
}

void stopValidation() {
    const auto from = startRecipe(), to = endRecipe();
    const std::array stops{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.25, to},
                           MaterialRecipeStop{1.0, from}};
    std::vector<MaterialRecipeStop> count;
    check(kMaxMaterialRecipeStops == 16, "stop limit differs");
    rejects([&] { (void)sampleMaterialRecipeStops(count, 0.0); }, "empty stops accepted");
    count.push_back(stops.front());
    rejects([&] { (void)sampleMaterialRecipeStops(count, 0.0); }, "one stop accepted");
    count.clear();
    for (std::size_t i = 0; i < kMaxMaterialRecipeStops; ++i)
        count.push_back({double(i) / double(kMaxMaterialRecipeStops - 1), from});
    check(sampleMaterialRecipeStops(count, 0.5) == from, "maximum stop count rejected");
    count.clear();
    for (std::size_t i = 0; i <= kMaxMaterialRecipeStops; ++i)
        count.push_back({double(i) / double(kMaxMaterialRecipeStops), from});
    rejects([&] { (void)sampleMaterialRecipeStops(count, 0.0); }, "too many stops accepted");

    for (double p : {-0.01, 1.01, std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()})
        rejects([&] { (void)sampleMaterialRecipeStops(stops, p); }, "invalid stop progress accepted");
    for (double p : {0.0, 0.5, 1.0})
        rejects([&] { (void)sampleMaterialRecipeStops(stops, p, 0); }, "zero stop steps accepted");

    for (double p : {-0.01, 0.0, 1.0, 1.01, std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()}) {
        auto invalid = stops;
        invalid[1].progress = p;
        rejects([&] { (void)sampleMaterialRecipeStops(invalid, 0.0); }, "invalid stop position accepted");
    }
    auto invalid = stops;
    invalid.front().progress = 0.01;
    rejects([&] { (void)sampleMaterialRecipeStops(invalid, 1.0); }, "missing zero stop accepted");
    invalid = stops; invalid.back().progress = 0.99;
    rejects([&] { (void)sampleMaterialRecipeStops(invalid, 0.0); }, "missing one stop accepted");
    const std::array descending{
        MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.8, to},
        MaterialRecipeStop{0.7, from}, MaterialRecipeStop{1.0, to}};
    rejects([&] { (void)sampleMaterialRecipeStops(descending, 0.0); }, "descending stops accepted");

    for (double p : {0.0, 1.0}) {
        invalid = stops; invalid[1].recipe.seed++;
        rejects([&] { (void)sampleMaterialRecipeStops(invalid, p); }, "unused stop seed mismatch accepted");
        invalid = stops; invalid[1].recipe.family = MaterialFamily::Rock;
        rejects([&] { (void)sampleMaterialRecipeStops(invalid, p); }, "unused stop family mismatch accepted");
        invalid = stops; invalid[1].recipe.generatorVersion = SurfaceMaterialRecipe::kLegacyGeneratorVersion;
        rejects([&] { (void)sampleMaterialRecipeStops(invalid, p); }, "unused stop generator mismatch accepted");
        invalid = stops; invalid[1].recipe.grainMeters = 0.0f;
        rejects([&] { (void)sampleMaterialRecipeStops(invalid, p); }, "unused invalid stop recipe accepted");
    }
    // Sampling the first segment must still validate an unused later stop.
    // Otherwise the shared interpolation kernel could hide malformed authoring.
    const std::array laterStops{
        MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.25, to},
        MaterialRecipeStop{0.75, from}, MaterialRecipeStop{1.0, to}};
    auto badLater = laterStops;
    badLater.back().recipe.grainMeters = 0.0f;
    rejects([&] { (void)sampleMaterialRecipeStops(badLater, 0.125); },
            "interior sample accepted an invalid later recipe");
    badLater = laterStops;
    badLater.back().recipe.seed++;
    rejects([&] { (void)sampleMaterialRecipeStops(badLater, 0.125); },
            "interior sample accepted a later identity mismatch");
    invalid = stops; invalid.front().recipe.grainMeters = 0.0f;
    rejects([&] { (void)sampleMaterialRecipeStops(invalid, 1.0); }, "invalid first stop recipe accepted");
    invalid = stops; invalid.back().recipe.petrify = std::numeric_limits<float>::quiet_NaN();
    rejects([&] { (void)sampleMaterialRecipeStops(invalid, 0.0); }, "invalid last stop recipe accepted");
}

void stopExtremes() {
    const auto from = startRecipe(), to = endRecipe();
    constexpr auto maxSteps = std::numeric_limits<std::uint32_t>::max();
    const std::array stops{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.25, to},
                           MaterialRecipeStop{1.0, from}};
    check(sampleMaterialRecipeStops(stops, std::numeric_limits<double>::denorm_min(), maxSteps) == from,
          "tiny stop progress changed first bin");
    checkChannels(sampleMaterialRecipeStops(stops, 0.125, maxSteps),
                  {6.0f, 1.0f, 0.5f, 3.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f},
                  "maximum stop steps produced wrong channels");
    const double tiny = std::numeric_limits<double>::min();
    const std::array narrow{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{tiny, to},
                            MaterialRecipeStop{1.0, from}};
    checkChannels(sampleMaterialRecipeStops(narrow, tiny / 2.0, 4),
                  {6.0f, 1.0f, 0.5f, 3.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f},
                  "tiny segment channels differ");
    check(sampleMaterialRecipeStops(narrow, tiny, 4) == to, "tiny segment endpoint differs");
}

void preparedSequence() {
    const auto from = startRecipe(), to = endRecipe();
    std::vector<MaterialRecipeStop> authored{{0.0, from}, {0.25, to},
                                              {0.75, to}, {1.0, from}};
    const MaterialRecipeSequence sequence(authored, 4);
    const auto copied = sequence;
    authored[0].recipe.seed = 999;
    authored[1].recipe = from;
    authored.clear();
    authored.shrink_to_fit();
    check(sequence.sample(0.0) == from, "prepared start differs");
    check(sequence.sample(0.25) == to && sequence.sample(1.0) == from,
          "prepared exact stops differ");
    checkChannels(sequence.sample(0.0625),
                  {5.0f, 0.75f, 0.3125f, 2.0f, 0.3125f, 0.625f, 0.375f, 0.6875f, 0.25f},
                  "prepared quarter channels differ");
    check(sequence.sample(0.0625) == sequence.sample(0.1), "prepared same bin differs");
    const auto detached = [&] {
        const std::vector<MaterialRecipeStop> local{{0.0, from}, {1.0, to}};
        return MaterialRecipeSequence(local, 4);
    }();
    check(detached.sample(0.0) == from && detached.sample(1.0) == to,
          "prepared sequence outlived source incorrectly");
    checkChannels(detached.sample(0.25),
                  {5.0f, 0.75f, 0.3125f, 2.0f, 0.3125f, 0.625f, 0.375f, 0.6875f, 0.25f},
                  "detached sequence quarter differs");
    for (double progress : {0.25, 0.3, 0.5, 0.74, 0.75})
        check(sequence.sample(progress) == to, "prepared equal stops did not hold");
    for (double progress : {1.0, 0.875, 0.75, 0.3, 0.0625, 0.0}) {
        check(sequence.sample(progress) == copied.sample(progress), "copied sequence differs");
        check(sequence.sample(progress) == sequence.sample(progress), "prepared repeat differs");
    }
    for (double progress : {-0.01, 1.01, std::numeric_limits<double>::infinity(),
                            -std::numeric_limits<double>::infinity(),
                            std::numeric_limits<double>::quiet_NaN()})
        rejects([&] { (void)sequence.sample(progress); }, "prepared invalid progress accepted");

    const std::array valid{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.5, to},
                           MaterialRecipeStop{1.0, from}};
    auto invalid = valid;
    invalid[2].recipe.grainMeters = 0.0f;
    rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared accepted invalid unused recipe");
    invalid = valid; ++invalid[1].recipe.seed;
    rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared seed mismatch accepted");
    invalid = valid; invalid[1].recipe.family = MaterialFamily::Rock;
    rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared family mismatch accepted");
    invalid = valid; invalid[1].recipe.generatorVersion = SurfaceMaterialRecipe::kLegacyGeneratorVersion;
    rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared version mismatch accepted");
    for (double position : {0.0, 1.0, -0.1, std::numeric_limits<double>::quiet_NaN(),
                            std::numeric_limits<double>::infinity()}) {
        invalid = valid; invalid[1].progress = position;
        rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared invalid stop position accepted");
    }
    invalid = valid; invalid.front().progress = 0.1;
    rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared missing start accepted");
    invalid = valid; invalid.back().progress = 0.9;
    rejects([&] { (void)MaterialRecipeSequence(invalid); }, "prepared missing end accepted");
    rejects([&] { (void)MaterialRecipeSequence(valid, 0); }, "prepared zero steps accepted");
    std::vector<MaterialRecipeStop> counts;
    rejects([&] { (void)MaterialRecipeSequence(counts); }, "prepared empty stops accepted");
    counts.push_back(valid.front());
    rejects([&] { (void)MaterialRecipeSequence(counts); }, "prepared one stop accepted");
    counts.clear();
    for (std::size_t i = 0; i < kMaxMaterialRecipeStops; ++i)
        counts.push_back({double(i) / double(kMaxMaterialRecipeStops - 1), from});
    check(MaterialRecipeSequence(counts).sample(0.5) == from, "prepared max stops rejected");
    counts.push_back({1.0, from});
    rejects([&] { (void)MaterialRecipeSequence(counts); }, "prepared excess stops accepted");
}

void distanceSequence() {
    const auto from = startRecipe(), middle = endRecipe();
    auto target = from;
    target.petrify = 0.75f;
    target.corrosion = 0.5f;
    const std::array stops{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{0.25, middle},
                           MaterialRecipeStop{0.75, middle}, MaterialRecipeStop{1.0, target}};
    const MaterialRecipeSequence sequence(stops, 4);
    constexpr double extent = 8.0;
    check(sequence.sampleDistance(0.0, extent) == from &&
          sequence.sampleDistance(-0.0, extent) == from, "distance start differs");
    check(sequence.sampleDistance(2.0, extent) == middle &&
          sequence.sampleDistance(6.0, extent) == middle, "distance authored stops differ");
    check(sequence.sampleDistance(4.0, extent) == middle, "distance hold differs");
    check(sequence.sampleDistance(1.0, extent) == sequence.sample(0.125) &&
          sequence.sampleDistance(1.0, extent) == sequence.sampleDistance(1.4, extent),
          "distance quantized bin differs");
    check(sequence.sampleDistance(8.0, extent) == target &&
          sequence.sampleDistance(100.0, extent) == target, "distance endpoint differs");
    const auto copied = sequence;
    for (double distance : {8.0, 6.0, 4.0, 1.0, 0.0, 2.0}) {
        check(sequence.sampleDistance(distance, extent) == copied.sampleDistance(distance, extent) &&
              sequence.sampleDistance(distance, extent) == sequence.sampleDistance(distance, extent),
              "distance reverse or repeat retained state");
    }

    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    for (double distance : {-1.0, inf, -inf, nan})
        rejects([&] { (void)sequence.sampleDistance(distance, extent); },
                "invalid travel distance accepted");
    for (double end : {0.0, -0.0, -1.0, inf, -inf, nan})
        for (double distance : {0.0, 1.0})
            rejects([&] { (void)sequence.sampleDistance(distance, end); },
                    "invalid distance extent accepted");

    const std::array pair{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{1.0, target}};
    const MaterialRecipeSequence oneStep(pair, 1);
    const double max = std::numeric_limits<double>::max();
    const double tiny = std::numeric_limits<double>::denorm_min();
    check(oneStep.sampleDistance(std::nextafter(max, 0.0), max) == from,
          "interior distance reached end early");
    check(oneStep.sampleDistance(0.0, tiny) == from &&
          oneStep.sampleDistance(tiny, tiny) == target &&
          oneStep.sampleDistance(tiny, tiny * 2.0) == from,
          "subnormal distance boundaries differ");
    std::feclearexcept(FE_ALL_EXCEPT);
    const auto saturated = oneStep.sampleDistance(max, tiny);
    const int flags = std::fetestexcept(FE_OVERFLOW | FE_INVALID | FE_DIVBYZERO);
    check(saturated == target && flags == 0, "distance saturation performed unsafe division");
}

void nonDyadicQuantizationBoundary() {
    static_assert(std::numeric_limits<double>::is_iec559 &&
                  std::numeric_limits<double>::radix == 2 &&
                  std::numeric_limits<double>::digits == 53 &&
                  std::numeric_limits<double>::max_exponent == 1024 &&
                  std::numeric_limits<double>::round_style == std::round_to_nearest,
                  "boundary fixture requires binary64 round-to-nearest");
    constexpr float belowLevel = static_cast<float>(4.0 / 6.0);
    constexpr float boundaryLevel = static_cast<float>(5.0 / 6.0);
    static_assert(belowLevel != boundaryLevel);
    check(std::fegetround() == FE_TONEAREST, "boundary fixture requires FE_TONEAREST");
    const double q = 5.0 / 6.0;
    const double below = std::nextafter(q, 0.0);
    const double above = std::nextafter(q, 1.0);
    volatile double roundedProduct = below * 6.0;
    check(below < q && roundedProduct == 5.0, "boundary rounding witness differs");

    const auto from = startRecipe();
    auto to = from;
    to.wetness = 1.0f;
    auto expectedBelow = from;
    expectedBelow.wetness = belowLevel;
    auto expectedBoundary = from;
    expectedBoundary.wetness = boundaryLevel;
    const std::array stops{MaterialRecipeStop{0.0, from}, MaterialRecipeStop{1.0, to}};
    const MaterialRecipeSequence sequence(stops, 6);

    check(interpolateMaterialRecipe(from, to, 0.0, 6) == from &&
          interpolateMaterialRecipe(from, to, 1.0, 6) == to,
          "six-step interpolation endpoints differ");
    check(interpolateMaterialRecipe(from, to, below, 6) == expectedBelow,
          "six-step interpolation below boundary differs");
    check(interpolateMaterialRecipe(from, to, q, 6) == expectedBoundary &&
          interpolateMaterialRecipe(from, to, above, 6) == expectedBoundary,
          "six-step interpolation boundary differs");

    check(sampleMaterialRecipeStops(stops, 0.0, 6) == from &&
          sampleMaterialRecipeStops(stops, 1.0, 6) == to,
          "six-step stops endpoints differ");
    check(sampleMaterialRecipeStops(stops, below, 6) == expectedBelow,
          "six-step stops below boundary differs");
    check(sampleMaterialRecipeStops(stops, q, 6) == expectedBoundary &&
          sampleMaterialRecipeStops(stops, above, 6) == expectedBoundary,
          "six-step stops boundary differs");

    check(sequence.sample(0.0) == from && sequence.sample(1.0) == to,
          "six-step sequence endpoints differ");
    check(sequence.sample(below) == expectedBelow, "six-step sequence below boundary differs");
    check(sequence.sample(q) == expectedBoundary && sequence.sample(above) == expectedBoundary,
          "six-step sequence boundary differs");
}
}

int main() try {
    endpointsAndMidpoint();
    boundariesAndOrder();
    validation();
    extremeStepsAndDimensions();
    stopSampling();
    stopValidation();
    stopExtremes();
    preparedSequence();
    distanceSequence();
    nonDyadicQuantizationBoundary();
    std::cout << "material recipe transition passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

#include "NearestPreparation.h"
#include "StreamingOptions.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

namespace { bool countAllocations = false; std::size_t allocations = 0; }
void* operator new(std::size_t n) {
    if (countAllocations) ++allocations;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
namespace math { struct vec3 { float x, y, z; }; }
#include "preparation_fixture.inc"

namespace {
using streaming_showcase::NearestPreparationCandidate;
using streaming_showcase::NearestPreparationFailure;
using streaming_showcase::predictPreparationEye;
using streaming_showcase::selectNearestPreparation;
void check(bool value, const char* message) {
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool same(NearestPreparationCandidate a, NearestPreparationCandidate b) {
    return std::bit_cast<std::uint64_t>(a.distanceSquared) == std::bit_cast<std::uint64_t>(b.distanceSquared) && a.waiting == b.waiting;
}
void prediction() {
    using P = std::array<double, 3>;
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const P eye{1.0, -2.0, 3.0}, velocity{2.0, -3.0, 0.5};
    const P originalEye = eye, originalVelocity = velocity;
    allocations = 0;
    countAllocations = true;
    const auto lead = predictPreparationEye(eye, velocity, 2.0);
    check(lead && *lead == P{5.0, -8.0, 4.0}, "prediction arithmetic incorrect");
    const auto stationary = predictPreparationEye(eye, P{}, 10.0);
    check(stationary && *stationary == eye, "stationary prediction moved eye");
    const auto maximum = predictPreparationEye(eye, velocity, streaming_showcase::kMaxPreparationLookaheadSeconds);
    check(maximum && *maximum == P{21.0, -32.0, 8.0}, "maximum lookahead rejected or miscomputed");
    const P signedEye{-0.0, 2.0, -3.0};
    const auto zero = predictPreparationEye(signedEye, {nan, inf, -inf}, 0.0);
    check(zero && *zero == signedEye && std::signbit((*zero)[0]), "zero lookahead used velocity or changed eye");
    // (1 + 2^-52)^2 - (1 + 2^-51) == 2^-104. A multiply
    // followed by an addition rounds away this independently known result.
    const double step = std::ldexp(1.0, -52);
    const auto fused = predictPreparationEye({-(1.0 + 2.0 * step), 0, 0}, {1.0 + step, 0, 0}, 1.0 + step);
    check(fused && (*fused)[0] == std::ldexp(1.0, -104), "prediction lost fused arithmetic");
    for (double seconds : {-1.0, std::nextafter(10.0, inf), inf, -inf, nan}) {
        const auto result = predictPreparationEye(eye, velocity, seconds);
        check(!result && result.error() == NearestPreparationFailure::InvalidLookahead,
              "invalid lookahead accepted");
    }
    for (std::size_t axis = 0; axis < eye.size(); ++axis) {
        for (double value : {nan, inf, -inf}) {
            auto badEye = eye; badEye[axis] = value;
            auto result = predictPreparationEye(badEye, velocity, 0.0);
            check(!result && result.error() == NearestPreparationFailure::InvalidMotion,
                  "invalid eye accepted at zero lookahead");
            auto badVelocity = velocity; badVelocity[axis] = value;
            result = predictPreparationEye(eye, badVelocity, 1.0);
            check(!result && result.error() == NearestPreparationFailure::InvalidMotion,
                  "invalid velocity accepted");
        }
    }
    const auto overflow = predictPreparationEye({std::numeric_limits<double>::max(), 0, 0},
                                                 {std::numeric_limits<double>::max(), 0, 0}, 2.0);
    check(!overflow && overflow.error() == NearestPreparationFailure::InvalidMotion,
          "nonfinite predicted eye accepted");
    countAllocations = false;
    check(allocations == 0, "prediction allocated");
    check(eye == originalEye && velocity == originalVelocity, "prediction mutated input");
}
void selector() {
    using C = NearestPreparationCandidate;
    const double inf = std::numeric_limits<double>::infinity(), nan = std::numeric_limits<double>::quiet_NaN();
    const std::array<C, 5> candidates{{{nan, false}, {4, true}, {1, true}, {1, true}, {9, true}}};
    const auto original = candidates;
    countAllocations = true;
    auto result = selectNearestPreparation(candidates);
    check(result && *result == std::optional<std::size_t>{2}, "waiting nearest stable tie");
    result = selectNearestPreparation(candidates, 1);
    check(result && *result == std::optional<std::size_t>{2}, "radius inclusive boundary");
    result = selectNearestPreparation(candidates, std::nextafter(1.0, 0.0));
    check(result && !*result, "radius excludes all waiting");
    result = selectNearestPreparation(candidates, 0);
    check(result && !*result, "zero radius excludes nonzero distances");
    auto origin = candidates; origin[1].distanceSquared = 0;
    result = selectNearestPreparation(origin, 0);
    check(result && *result == std::optional<std::size_t>{1}, "zero radius selects origin");
    for (double radius : {-1.0, -inf, nan}) {
        result = selectNearestPreparation(candidates, radius);
        check(!result && result.error() == NearestPreparationFailure::InvalidRadius, "invalid radius rejected");
    }
    auto invalid = candidates;
    for (double distance : {-1.0, inf, -inf, nan}) {
        invalid[4].distanceSquared = distance;
        result = selectNearestPreparation(invalid, 0);
        check(!result && result.error() == NearestPreparationFailure::InvalidDistance, "all waiting distances validated");
    }
    countAllocations = false;
    check(allocations == 0, "selector allocated");
    for (std::size_t i = 0; i < candidates.size(); ++i) check(same(candidates[i], original[i]), "selector mutated input");

    std::uint32_t rng = 481;
    auto next = [&] { rng = rng * 1664525u + 1013904223u; return rng; };
    for (int n = 0; n < 1000; ++n) {
        std::array<C, 6> inputs{};
        for (auto& c : inputs) { c.distanceSquared = next() % 8; c.waiting = (next() % 3) != 0; }
        const double limit = next() % 8;
        std::vector<std::size_t> ordered;
        for (std::size_t i = 0; i < inputs.size(); ++i)
            if (inputs[i].waiting && inputs[i].distanceSquared <= limit) ordered.push_back(i);
        std::stable_sort(ordered.begin(), ordered.end(), [&](auto a, auto b) { return inputs[a].distanceSquared < inputs[b].distanceSquared; });
        const auto expected = ordered.empty() ? std::optional<std::size_t>{} : std::optional<std::size_t>{ordered[0]};
        const auto selected = selectNearestPreparation(inputs, limit);
        check(selected && *selected == expected, "independent nearest preparation oracle");
    }
}
void helper() {
    using S = StreamState;
    std::array<StreamedChunk, 6> chunks{};
    const std::array<S, 6> states{S::Waiting, S::Pending, S::Loaded, S::Dormant, S::Released, S::Failed};
    for (std::size_t i = 0; i < chunks.size(); ++i) {
        chunks[i].state = states[i]; chunks[i].position = {float(i), 0, 0};
        chunks[i].owner = std::make_shared<int>(int(i));
    }
    chunks[4].state = S::Waiting;
    std::array<streaming_showcase::NearestPreparationCandidate, 8> scratch{};
    scratch[6] = {99, true}; scratch[7] = {88, false};
    std::array<int*, 6> owners{};
    for (std::size_t i = 0; i < chunks.size(); ++i) owners[i] = chunks[i].owner.get();
    auto unchanged = [&] {
        for (std::size_t i = 0; i < chunks.size(); ++i)
            check(chunks[i].state == (i == 4 ? S::Waiting : states[i]) && chunks[i].owner.get() == owners[i] &&
                  chunks[i].owner.use_count() == 1, "preparation changed state or ownership");
        check(scratch[6].distanceSquared == 99 && scratch[6].waiting && scratch[7].distanceSquared == 88 && !scratch[7].waiting,
              "preparation changed scratch tail");
    };
    allocations = 0; countAllocations = true;
    check(findNextPreparationChunk(chunks, {3.5f, 0, 0}, true, scratch, 1) == 4, "camera nearest waiting selection");
    check(!findNextPreparationChunk(chunks, {20, 0, 0}, true, scratch, 1), "helper radius excludes all waiting");
    check(findNextPreparationChunk(chunks, {0, 0, 0}, true, scratch, 1) == 0, "camera enters preparation radius");
    check(findNextPreparationChunk(chunks, {0, 0, 0}, true, scratch, 1, 1, {4, 0, 0}) == 4,
          "prediction did not select ahead chunk");
    check(!findNextPreparationChunk(chunks, {10, 0, 0}, true, scratch, 9),
          "current eye unexpectedly entered radius");
    check(findNextPreparationChunk(chunks, {10, 0, 0}, true, scratch, 9, 1, {-3, 0, 0}) == 4,
          "preparation radius not applied to predicted eye");
    countAllocations = false; check(allocations == 0, "preparation helper allocated"); unchanged();
    const char* prefetchArgs[]{"demo", "--replay-nearest=1", "--prepare-nearest",
                               "--replay-radius=1", "--prepare-radius=20"};
    const char* inheritedArgs[]{"demo", "--replay-nearest=1", "--prepare-nearest", "--replay-radius=1"};
    allocations = 0;
    countAllocations = true;
    const auto prefetch = streaming_showcase::parseStreamingOptions(5, prefetchArgs, chunks.size());
    const auto inherited = streaming_showcase::parseStreamingOptions(4, inheritedArgs, chunks.size());
    check(prefetch && inherited, "preparation radius options accepted");
    check(!findNextPreparationChunk(chunks, {24, 0, 0}, prefetch->prepareNearest, scratch,
                                   prefetch->nearestReplayRadiusSquared),
          "tight replay radius excludes waiting origins");
    check(findNextPreparationChunk(chunks, {24, 0, 0}, prefetch->prepareNearest, scratch,
                                  prefetch->nearestPreparationRadiusSquared) == 4,
          "independent preparation radius discovers waiting chunk");
    check(!findNextPreparationChunk(chunks, {24.01f, 0, 0}, prefetch->prepareNearest, scratch,
                                   prefetch->nearestPreparationRadiusSquared),
          "preparation radius remains a hard origin boundary");
    check(!findNextPreparationChunk(chunks, {24, 0, 0}, inherited->prepareNearest, scratch,
                                   inherited->nearestPreparationRadiusSquared),
          "omitted preparation radius preserves replay-radius behavior");
    countAllocations = false;
    check(allocations == 0, "prefetch option to selection path allocated");
    unchanged();
    chunks[4].position.x = std::numeric_limits<float>::quiet_NaN();
    check(findNextPreparationChunk(chunks, {0, 0, 0}, false, {}, -1) == 0, "inventory mode must ignore position and scratch");
    check(findNextPreparationChunk(chunks, {0, 0, 0}, false, {}, -1, -1,
                                   {std::numeric_limits<float>::quiet_NaN(), 0, 0}) == 0,
          "inventory mode must ignore lookahead and motion");
    auto rejected = [&](auto eye, auto work, double radius) {
        bool threw = false;
        try { (void)findNextPreparationChunk(chunks, eye, true, work, radius); }
        catch (const std::invalid_argument&) { threw = true; }
        check(threw, "helper accepted invalid input"); unchanged();
    };
    rejected(math::vec3{0, 0, 0}, std::span(scratch), 1);
    chunks[4].position.x = 4;
    rejected(math::vec3{0, 0, 0}, std::span(scratch).first(5), 1);
    rejected(math::vec3{0, 0, 0}, std::span(scratch), -1);
    rejected(math::vec3{0, 0, 0}, std::span(scratch), std::numeric_limits<double>::quiet_NaN());
    const auto rejectMotion = [&](double lookahead, math::vec3 velocity) {
        bool threw = false;
        try { (void)findNextPreparationChunk(chunks, {0, 0, 0}, true, scratch, 1, lookahead, velocity); }
        catch (const std::invalid_argument&) { threw = true; }
        check(threw, "helper accepted invalid prediction");
        unchanged();
    };
    rejectMotion(-1, {0, 0, 0});
    rejectMotion(1, {std::numeric_limits<float>::infinity(), 0, 0});
}
}
int main() { prediction(); selector(); helper(); std::cout << "nearest preparation contract passed\n"; }

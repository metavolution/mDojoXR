#include "NearestReplay.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <numeric>
#include <span>
#include <utility>
#include <vector>

namespace { std::size_t allocations = 0; }
void* operator new(std::size_t size) {
    ++allocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
using mgfx::scene::SceneReplayCost;
using streaming_showcase::NearestReplayCandidate;
using streaming_showcase::NearestReplayFailure;
using streaming_showcase::planNearestReplay;
static_assert(noexcept(planNearestReplay(std::declval<std::span<const NearestReplayCandidate>>(),
    std::declval<const SceneReplayCost&>(), 1, std::declval<std::span<std::size_t>>())));

void check(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool same(SceneReplayCost a, SceneReplayCost b) {
    return a.queueItems == b.queueItems && a.dynamicInstanceBytes == b.dynamicInstanceBytes;
}
bool same(const NearestReplayCandidate& a, const NearestReplayCandidate& b) {
    return same(a.cost, b.cost) && std::bit_cast<std::uint64_t>(a.distanceSquared) ==
        std::bit_cast<std::uint64_t>(b.distanceSquared) && a.resident == b.resident && a.active == b.active;
}

template <std::size_t N>
void plan(const std::array<NearestReplayCandidate, N>& candidates, SceneReplayCost limits,
          std::size_t cap, std::span<const std::size_t> expected, SceneReplayCost total,
          const char* message, unsigned hysteresisPercent = 0,
          double radiusSquared = std::numeric_limits<double>::infinity()) {
    std::array<std::size_t, N> output{};
    output.fill(999);
    const auto snapshot = candidates;
    const auto before = allocations;
    const auto result = planNearestReplay(candidates, limits, cap, output, hysteresisPercent, radiusSquared);
    check(allocations == before, "planner must not allocate");
    check(result && result->selectedCount == expected.size() && same(result->total, total), message);
    for (std::size_t i = 0; i < expected.size(); ++i) check(output[i] == expected[i], message);
    for (std::size_t i = expected.size(); i < N; ++i) check(output[i] == 999, "unused output preserved");
    for (std::size_t i = 0; i < N; ++i) check(same(candidates[i], snapshot[i]), "input preserved");
}

void namedCases() {
    using C = NearestReplayCandidate;
    std::array<C, 4> camera{{{{1, 2}, 4, true}, {{1, 2}, 1, true},
                              {{1, 2}, 1, true}, {{1, 2}, 9, true}}};
    const std::array<std::size_t, 2> first{{1, 2}}, moved{{3, 0}};
    plan(camera, {10, 10}, 2, first, {2, 4}, "stable equal-distance ordering");
    camera[0].distanceSquared = 1; camera[1].distanceSquared = 9;
    camera[2].distanceSquared = 9; camera[3].distanceSquared = 0;
    plan(camera, {10, 10}, 2, moved, {2, 4}, "camera movement reactivates resident chunks");
    const std::array<C, 4> oversized{{{{6, 0}, 0, true}, {{0, 7}, 1, true},
                                      {{2, 2}, 2, true}, {{1, 1}, 3, true}}};
    const std::array<std::size_t, 2> fit{{2, 3}};
    plan(oversized, {3, 3}, 4, fit, {3, 3}, "oversized near chunks skipped for farther fits");
    const std::array<C, 3> reordered{{{{2, 1}, 2, true}, {{1, 2}, 1, true},
                                      {{1, 0}, 3, true}}};
    const std::array<std::size_t, 2> reorderedFit{{1, 2}};
    plan(reordered, {2, 2}, 3, reorderedFit, {2, 2}, "selected priority keeps its own aggregate");
    const auto nan = std::numeric_limits<double>::quiet_NaN();
    const auto inf = std::numeric_limits<double>::infinity();
    const std::array<C, 3> disabled{{{{99, 99}, nan, false}, {{0, 0}, 0, true},
                                     {{99, 99}, -inf, false}}};
    const std::array<std::size_t, 1> one{{1}};
    plan(disabled, {}, 3, one, {}, "disabled candidates ignored including invalid distance");
    const std::array<C, 3> zero{{{{}, 2, true}, {{}, 0, true}, {{}, 1, true}}};
    const std::array<std::size_t, 2> zeroOrder{{1, 2}};
    plan(zero, {}, 2, zeroOrder, {}, "zero-cost chunks consume count slots");
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    const std::array<C, 4> huge{{{{max - 1, max - 2}, 0, true}, {{2, 0}, 1, true},
                                 {{0, 3}, 2, true}, {{1, 2}, 3, true}}};
    const std::array<std::size_t, 2> hugeOrder{{0, 3}};
    plan(huge, {max, max}, max, hugeOrder, {max, max}, "overflow-safe exact maximum fit");
    const std::array<C, 0> empty{};
    plan(empty, {}, 1, {}, {}, "empty candidates accepted");

    auto invalid = camera;
    for (double distance : {-1.0, nan, inf, -inf}) {
        invalid[3].distanceSquared = distance;
        std::array<std::size_t, 4> output{{8, 7, 6, 5}};
        const auto snapshot = invalid;
        const auto before = allocations;
        const auto result = planNearestReplay(invalid, {10, 10}, 2, output);
        check(allocations == before, "failure must not allocate");
        check(!result && result.error() == NearestReplayFailure::InvalidDistance,
              "invalid resident distance rejected even past selection capacity");
        check(output == std::array<std::size_t, 4>{{8, 7, 6, 5}}, "invalid distance preserves output");
        for (std::size_t i = 0; i < invalid.size(); ++i) check(same(invalid[i], snapshot[i]), "failure preserves input");
    }
    std::array<std::size_t, 1> output{{77}};
    auto result = planNearestReplay(camera, {10, 10}, 2, output, 51);
    check(!result && result.error() == NearestReplayFailure::InvalidHysteresis && output[0] == 77,
          "invalid hysteresis preserves output even when output is too short");
    std::array<std::size_t, 4> fullOutput{{8, 7, 6, 5}};
    result = planNearestReplay(camera, {10, 10}, 2, fullOutput, 51);
    check(!result && result.error() == NearestReplayFailure::InvalidHysteresis &&
              fullOutput == std::array<std::size_t, 4>{{8, 7, 6, 5}},
          "invalid hysteresis preserves sufficient output");
    result = planNearestReplay(camera, {10, 10}, 2, output, std::numeric_limits<unsigned>::max());
    check(!result && result.error() == NearestReplayFailure::InvalidHysteresis && output[0] == 77,
          "maximum unsigned hysteresis rejected");
    result = planNearestReplay(camera, {10, 10}, 0, output);
    check(!result && result.error() == NearestReplayFailure::InvalidCapacity && output[0] == 77,
          "zero capacity preserves output");
    result = planNearestReplay(camera, {10, 10}, 2, output);
    check(!result && result.error() == NearestReplayFailure::InsufficientOutput && output[0] == 77,
          "short output preserves output");
}

void hysteresisCases() {
    using C = NearestReplayCandidate;
    const std::array<std::size_t, 1> first{{0}}, second{{1}};
    const std::array<C, 2> equal{{{{1, 1}, 1, true, false}, {{1, 1}, 1, true, true}}};
    plan(equal, {1, 1}, 1, first, {1, 1}, "zero margin preserves index ties", 0);
    plan(equal, {1, 1}, 1, second, {1, 1}, "active preference with nonzero margin", 10);
    const std::array<C, 2> weightedTie{{{{1, 1}, 1, true, false}, {{1, 1}, 4, true, true}}};
    plan(weightedTie, {1, 1}, 1, second, {1, 1}, "active wins equal weighted priority", 50);
    const std::array<C, 3> unaffordable{{{{2, 0}, 1, true, true}, {{1, 0}, 2, true, false},
                                           {{1, 0}, 0, false, true}}};
    plan(unaffordable, {1, 0}, 3, second, {1, 0}, "unaffordable active candidate skipped", 50);
    const double max = std::numeric_limits<double>::max();
    const std::array<C, 2> extreme{{{{1, 0}, max * 0.8, true, false}, {{1, 0}, max, true, true}}};
    plan(extreme, {1, 0}, 1, second, {1, 0}, "finite maximum distances retain weighted order", 50);
    plan(extreme, {1, 0}, 1, first, {1, 0}, "finite maximum distances retain legacy order", 0);

    std::array<C, 2> moving{{{{1, 0}, 100, true, true}, {{1, 0}, 100, true, false}}};
    for (double challenger : {99.0, 101.0, 98.0, 102.0, 99.0}) {
        moving[1].distanceSquared = challenger;
        std::array<std::size_t, 2> output{{99, 99}};
        const auto before = allocations;
        const auto result = planNearestReplay(moving, {1, 0}, 1, output, 10);
        check(allocations == before && result && result->selectedCount == 1 && output[0] == 0,
              "active selection holds through near-tie camera oscillation");
        for (std::size_t i = 0; i < moving.size(); ++i) moving[i].active = i == output[0];
    }
    moving[1].distanceSquared = 81.1;
    plan(moving, {1, 0}, 1, first, {1, 0}, "incumbent holds just above weighted boundary", 10);
    moving[1].distanceSquared = 80.9;
    plan(moving, {1, 0}, 1, second, {1, 0}, "challenger wins just below weighted boundary", 10);
}

void radiusCases() {
    using C = NearestReplayCandidate;
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const std::array<C, 4> candidates{{{{1, 1}, 0, true, false},
        {{1, 1}, 4, true, false}, {{1, 1}, std::nextafter(4.0, inf), true, true},
        {{1, 1}, 9, true, false}}};
    const std::array<std::size_t, 2> inside{{0, 1}};
    const std::array<std::size_t, 1> origin{{0}};
    const std::array<std::size_t, 4> legacy{{0, 1, 2, 3}};
    plan(candidates, {4, 4}, 4, inside, {2, 2}, "radius inclusive boundary excludes outside active", 50, 4);
    plan(candidates, {4, 4}, 4, origin, {1, 1}, "zero radius accepts coincident resident", 0, 0);
    plan(candidates, {4, 4}, 4, legacy, {4, 4}, "infinite radius preserves legacy ordering", 0, inf);
    const std::array<C, 2> outside{{{{1, 1}, 2, true, true}, {{1, 1}, 3, true, false}}};
    plan(outside, {4, 4}, 2, {}, {}, "all outside produces empty plan", 50, 1);
    const std::array<C, 3> costly{{{{5, 1}, 0, true}, {{1, 1}, 1, true}, {{1, 1}, 4, true}}};
    const std::array<std::size_t, 1> fit{{1}};
    plan(costly, {1, 1}, 3, fit, {1, 1}, "radius skips unaffordable resident", 0, 2);
    for (double radius : {-1.0, -inf, nan}) {
        std::array<std::size_t, 4> output{{8, 7, 6, 5}};
        const auto before = allocations;
        const auto result = planNearestReplay(candidates, {4, 4}, 4, output, 0, radius);
        check(allocations == before && !result && result.error() == NearestReplayFailure::InvalidRadius &&
              output == std::array<std::size_t, 4>{{8, 7, 6, 5}}, "invalid radius preserves output");
    }
    auto invalid = candidates;
    invalid[3].distanceSquared = inf;
    std::array<std::size_t, 4> output{{8, 7, 6, 5}};
    const auto result = planNearestReplay(invalid, {4, 4}, 1, output, 0, 0);
    check(!result && result.error() == NearestReplayFailure::InvalidDistance &&
          output == std::array<std::size_t, 4>{{8, 7, 6, 5}}, "outside invalid resident still rejected");
}

#ifdef MGFX_TEST_NEAREST_REPLAY_SCAN_COUNT
void scanBoundCases() {
    constexpr std::size_t count = 257;
    std::array<NearestReplayCandidate, count> candidates{};
    for (std::size_t i = 0; i < count; ++i) candidates[i] = {{2, 0}, double(i), true};

    streaming_showcase::nearestReplayTestScanCount = 0;
    plan(candidates, {1, 0}, 1, {}, {}, "all candidates unaffordable");
    check(streaming_showcase::nearestReplayTestScanCount == count, "unaffordable candidates scanned once");

    candidates.back().cost = {1, 0};
    const std::array<std::size_t, 1> last{{count - 1}};
    streaming_showcase::nearestReplayTestScanCount = 0;
    plan(candidates, {1, 0}, 1, last, {1, 0}, "last candidate fits");
    check(streaming_showcase::nearestReplayTestScanCount == count, "one selection requires one scan");

    streaming_showcase::nearestReplayTestScanCount = 0;
    plan(candidates, {1, 0}, 2, last, {1, 0}, "selection stops when no other candidate fits");
    check(streaming_showcase::nearestReplayTestScanCount <= 3 * count, "scans bounded by selected count");

    candidates[0].cost = {1, 0};
    candidates[count / 2].cost = {};
    candidates.back().cost = {};
    const std::array<std::size_t, 3> zeros{{0, count / 2, count - 1}};
    streaming_showcase::nearestReplayTestScanCount = 0;
    plan(candidates, {1, 0}, 3, zeros, {1, 0}, "zero-cost candidates advance after budget exhaustion");
    check(streaming_showcase::nearestReplayTestScanCount == 3 * count, "zero-cost candidates require one scan each");
}
#endif

// Sort-based independent oracle, with small costs so ordinary addition is safe.
void oracleCases() {
    std::uint32_t state = 0x7d528e31;
    auto next = [&] { state = state * 1664525u + 1013904223u; return state; };
    for (int iteration = 0; iteration < 4000; ++iteration) {
        std::array<NearestReplayCandidate, 6> candidates{};
        for (auto& c : candidates) {
            c.cost = {next() % 5, next() % 5};
            c.distanceSquared = next() % 4;
            c.resident = (next() % 3) != 0;
            c.active = (next() >> 31) != 0;
        }
        const SceneReplayCost limits{next() % 9, next() % 9};
        const std::size_t cap = 1 + next() % 7;
        for (unsigned margin : {0u, 10u, 50u}) for (double radius : {0.0, 1.0, 2.0, std::numeric_limits<double>::infinity()}) {
            std::vector<std::size_t> sorted;
            for (std::size_t i = 0; i < candidates.size(); ++i)
                if (candidates[i].resident && candidates[i].distanceSquared <= radius) sorted.push_back(i);
            const double factor = (100.0 - margin) / 100.0;
            auto score = [&](std::size_t i) {
                return candidates[i].distanceSquared * (candidates[i].active ? factor * factor : 1.0);
            };
            std::sort(sorted.begin(), sorted.end(), [&](auto a, auto b) {
                if (score(a) != score(b)) return score(a) < score(b);
                if (margin && candidates[a].active != candidates[b].active) return candidates[a].active;
                return a < b;
            });
            std::vector<std::size_t> expected;
            SceneReplayCost total{};
            for (auto index : sorted) {
                if (expected.size() == cap) break;
                const auto cost = candidates[index].cost;
                if (total.queueItems + cost.queueItems <= limits.queueItems &&
                    total.dynamicInstanceBytes + cost.dynamicInstanceBytes <= limits.dynamicInstanceBytes) {
                    total.queueItems += cost.queueItems;
                    total.dynamicInstanceBytes += cost.dynamicInstanceBytes;
                    expected.push_back(index);
                }
            }
            std::array<std::size_t, 6> output{};
            const auto snapshot = candidates;
            const auto before = allocations;
            const auto result = planNearestReplay(candidates, limits, cap, output, margin, radius);
            check(allocations == before, "oracle calls must not allocate");
            check(result && result->selectedCount == expected.size() && same(result->total, total), "oracle aggregate");
            check(std::equal(expected.begin(), expected.end(), output.begin()), "oracle order");
            for (std::size_t i = 0; i < candidates.size(); ++i) check(same(candidates[i], snapshot[i]), "oracle input preserved");
        }
    }
}
} // namespace

int main() {
    namedCases();
    hysteresisCases();
    radiusCases();
#ifdef MGFX_TEST_NEAREST_REPLAY_SCAN_COUNT
    scanBoundCases();
#endif
    oracleCases();
    std::cout << "streaming nearest replay contract passed\n";
}

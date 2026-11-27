#include "ReplayWindow.h"

#include <array>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

namespace {
std::size_t allocations = 0;
}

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
using streaming_showcase::ReplayWindowFailure;
using streaming_showcase::planReplayWindow;

static_assert(noexcept(planReplayWindow(std::declval<std::span<const SceneReplayCost>>(),
                                       std::declval<const SceneReplayCost&>(),
                                       std::declval<const SceneReplayCost&>(), 1)));

void check(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

bool same(SceneReplayCost a, SceneReplayCost b) {
    return a.queueItems == b.queueItems && a.dynamicInstanceBytes == b.dynamicInstanceBytes;
}

void plan(std::span<const SceneReplayCost> active, SceneReplayCost candidate,
          SceneReplayCost limits, std::size_t cap, std::size_t drop,
          SceneReplayCost total, const char* message) {
    const auto before = allocations;
    const auto result = planReplayWindow(active, candidate, limits, cap);
    check(allocations == before, "planner must not allocate");
    check(result && result->dropCount == drop && same(result->total, total), message);
}

void failure(std::span<const SceneReplayCost> active, SceneReplayCost candidate,
             SceneReplayCost limits, std::size_t cap, ReplayWindowFailure reason,
             const char* message) {
    const auto before = allocations;
    const auto result = planReplayWindow(active, candidate, limits, cap);
    check(allocations == before, "planner rejection must not allocate");
    check(!result && result.error() == reason, message);
}

void namedCases() {
    const std::array<SceneReplayCost, 3> active{{{1, 7}, {2, 1}, {1, 2}}};
    plan({}, {2, 3}, {10, 20}, 3, 0, {2, 3}, "empty window appends");
    plan(active, {1, 1}, {10, 20}, 4, 0, {5, 11}, "unpressured append keeps all");
    plan(active, {0, 0}, {10, 20}, 3, 1, {3, 3}, "count constraint drops oldest");
    plan(active, {1, 2}, {10, 10}, 5, 1, {4, 5}, "byte pressure drops oldest");
    plan(active, {3, 1}, {4, 20}, 5, 2, {4, 3}, "item pressure takes minimal prefix");
    plan(active, {2, 3}, {4, 10}, 2, 2, {3, 5}, "dual pressure takes minimal prefix");
    plan(active, {1, 2}, {5, 12}, 4, 0, {5, 12}, "exact fits accepted");
    const std::array<SceneReplayCost, 2> zeros{{{}, {}}};
    plan(zeros, {}, {}, 2, 1, {}, "zero-cost candidate still consumes a window slot");
    plan(zeros, {}, {}, 3, 0, {}, "all-zero exact window succeeds");

    auto unchanged = active;
    const SceneReplayCost candidate{11, 0}, limits{10, 20};
    failure(active, candidate, limits, 3, ReplayWindowFailure::QueueItems,
            "oversized candidate items fail even after eviction");
    failure(active, {0, 21}, limits, 3, ReplayWindowFailure::DynamicInstanceBytes,
            "oversized candidate bytes fail even after eviction");
    check(same(candidate, {11, 0}) && same(limits, {10, 20}), "failure preserves candidate and limits");
    for (std::size_t i = 0; i < active.size(); ++i)
        check(same(active[i], unchanged[i]), "failure preserves active input");
    failure(active, {}, limits, 0, ReplayWindowFailure::InvalidCapacity, "zero capacity rejected");
    failure(active, {}, {3, 20}, 4, ReplayWindowFailure::InvalidActiveCost, "invalid active items rejected");
    failure(active, {}, {10, 9}, 4, ReplayWindowFailure::InvalidActiveCost, "invalid active bytes rejected");

    constexpr auto max = std::numeric_limits<std::size_t>::max();
    const std::array<SceneReplayCost, 2> huge{{{max - 1, max - 2}, {1, 2}}};
    plan(huge, {}, {max, max}, 3, 0, {max, max}, "size maximum exact fit");
    plan(huge, {1, 1}, {max, max}, 3, 1, {2, 3}, "candidate sum overflow forces oldest removal");
    const std::array<SceneReplayCost, 2> overflow{{{max, 0}, {1, 0}}};
    failure(overflow, {}, {max, max}, 3, ReplayWindowFailure::InvalidActiveCost,
            "overflowing active aggregate is invalid");
}

void capacityValues() {
    using streaming_showcase::parseReplayWindowCapacity;
    static_assert(noexcept(parseReplayWindowCapacity("1")));
    for (const auto& [text, expected] :
         std::array<std::pair<const char*, std::size_t>, 3>{{{"1", 1}, {"4", 4}, {"0002", 2}}}) {
        const auto result = parseReplayWindowCapacity(text);
        check(result && *result == expected, "positive decimal capacity parsed");
    }
    for (const char* text : {"", "0", "-1", "+1", " 1", "1 ", "1x"}) {
        const auto result = parseReplayWindowCapacity(text);
        check(!result && result.error() == ReplayWindowFailure::InvalidCapacity,
              "invalid capacity text rejected");
    }
    const auto overflow = std::to_string(std::numeric_limits<std::size_t>::max()) + "0";
    const auto result = parseReplayWindowCapacity(overflow);
    check(!result && result.error() == ReplayWindowFailure::InvalidCapacity,
          "capacity text overflow rejected");
}

// Independent oracle: recompute each possible suffix from scratch. Tiny bounded
// values let ordinary addition express the policy without overflow assumptions.
void exhaustive() {
    std::array<SceneReplayCost, 3> active{};
    for (std::size_t n = 0; n <= active.size(); ++n) {
        std::size_t combinations = 1;
        for (std::size_t i = 0; i < n; ++i) combinations *= 9;
        for (std::size_t code = 0; code < combinations; ++code) {
            auto digits = code;
            SceneReplayCost whole{};
            for (std::size_t i = 0; i < n; ++i) {
                auto digit = digits % 9; digits /= 9;
                active[i] = {digit % 3, digit / 3};
                whole.queueItems += active[i].queueItems;
                whole.dynamicInstanceBytes += active[i].dynamicInstanceBytes;
            }
            for (std::size_t limItems = 0; limItems <= 3; ++limItems)
            for (std::size_t limBytes = 0; limBytes <= 3; ++limBytes)
            for (std::size_t ci = 0; ci <= 2; ++ci)
            for (std::size_t cb = 0; cb <= 2; ++cb)
            for (std::size_t cap = 1; cap <= 3; ++cap) {
                const SceneReplayCost limits{limItems, limBytes}, candidate{ci, cb};
                const auto snapshot = active;
                const auto before = allocations;
                const auto result = planReplayWindow(std::span(active.data(), n), candidate, limits, cap);
                check(allocations == before, "exhaustive planner calls must not allocate");
                for (std::size_t i = 0; i < n; ++i)
                    check(same(active[i], snapshot[i]), "planner must not mutate active values");
                if (whole.queueItems > limItems || whole.dynamicInstanceBytes > limBytes) {
                    check(!result && result.error() == ReplayWindowFailure::InvalidActiveCost,
                          "oracle invalid active aggregate");
                } else if (ci > limItems) {
                    check(!result && result.error() == ReplayWindowFailure::QueueItems,
                          "oracle candidate item refusal");
                } else if (cb > limBytes) {
                    check(!result && result.error() == ReplayWindowFailure::DynamicInstanceBytes,
                          "oracle candidate byte refusal");
                } else {
                    bool found = false;
                    for (std::size_t drop = 0; drop <= n; ++drop) {
                        SceneReplayCost suffix = candidate;
                        for (std::size_t i = drop; i < n; ++i) {
                            suffix.queueItems += active[i].queueItems;
                            suffix.dynamicInstanceBytes += active[i].dynamicInstanceBytes;
                        }
                        if (n - drop + 1 <= cap && suffix.queueItems <= limItems &&
                            suffix.dynamicInstanceBytes <= limBytes) {
                            check(result && result->dropCount == drop && same(result->total, suffix),
                                  "oracle earliest feasible suffix and aggregate");
                            found = true;
                            break;
                        }
                    }
                    check(found, "oracle always finds candidate-only suffix");
                }
            }
        }
    }
}
} // namespace

int main() {
    namedCases();
    capacityValues();
    exhaustive();
    std::cout << "streaming replay window contract passed\n";
}

#include "ReplayPublication.h"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <span>
#include <string_view>
#include <utility>

namespace { std::size_t allocations = 0; }
void* operator new(std::size_t bytes) {
    ++allocations;
    if (auto* result = std::malloc(bytes ? bytes : 1)) return result;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
using Cost = mgfx::scene::SceneReplayCost;
using streaming_showcase::planReplayPublication;

static_assert(noexcept(planReplayPublication(Cost{}, Cost{}, Cost{}, std::span<const Cost>{}, 0, 0)));
void check(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool same(Cost a, Cost b) {
    return a.queueItems == b.queueItems && a.dynamicInstanceBytes == b.dynamicInstanceBytes;
}
void accepted(Cost used, Cost candidate, Cost limits, std::span<const Cost> active,
              std::size_t window, std::size_t nearest, Cost total, std::size_t drop,
              const char* message) {
    const auto before = allocations;
    const auto result = planReplayPublication(used, candidate, limits, active, window, nearest);
    check(allocations == before, "publication planning allocated");
    check(result && same(result->total, total) && result->dropCount == drop, message);
}
void refused(Cost used, Cost candidate, Cost limits, std::span<const Cost> active,
             std::size_t window, std::size_t nearest, std::string_view error,
             const char* message) {
    const auto before = allocations;
    const auto result = planReplayPublication(used, candidate, limits, active, window, nearest);
    check(allocations == before, "publication rejection allocated");
    check(!result && std::string_view(result.error()) == error, message);
}

void namedCases() {
    constexpr std::string_view item = "per-frame replay item budget exceeded";
    constexpr std::string_view bytes = "per-frame replay instance-byte budget exceeded";
    constexpr std::string_view invalid = "active replay costs exceed their limits";
    constexpr std::string_view conflict = "nearest replay and rolling window are mutually exclusive";
    const std::array<Cost, 3> active{{{1, 7}, {2, 1}, {1, 2}}};
    const auto before = active;
    accepted({2, 4}, {1, 3}, {3, 7}, {}, 0, 0, {3, 7}, 0, "append aggregate incorrect");
    refused({}, {}, {}, {}, 1, 1, conflict, "conflicting modes accepted");
    accepted({4, 8}, {2, 3}, {4, 8}, active, 0, 1, {4, 8}, 0,
             "nearest candidate did not fit alone or changed existing total");
    accepted({1, 2}, {1, 1}, {4, 8}, active, 0, 1, {1, 2}, 0,
             "nearest publication changed existing total");
    refused({1, 1}, {5, 0}, {4, 8}, active, 0, 1, item, "nearest oversized items accepted");
    refused({1, 1}, {0, 9}, {4, 8}, active, 0, 1, bytes, "nearest oversized bytes accepted");
    accepted({99, 99}, {3, 1}, {4, 20}, active, 5, 0, {4, 3}, 2,
             "window did not drop minimal oldest prefix");
    refused({}, {}, {3, 20}, active, 3, 0, invalid, "window invalid active costs accepted");
    refused({}, {5, 0}, {4, 20}, active, 3, 0, item, "window oversized candidate accepted");
    refused({3, 0}, {1, 0}, {3, 7}, {}, 0, 0, item, "append item overflow accepted");
    refused({0, 6}, {0, 2}, {3, 7}, {}, 0, 0, bytes, "append byte overflow accepted");
    for (std::size_t i = 0; i < active.size(); ++i)
        check(same(active[i], before[i]), "publication changed active input");

    constexpr auto max = std::numeric_limits<std::size_t>::max();
    accepted({max - 1, max - 2}, {1, 2}, {max, max}, {}, 0, 0, {max, max}, 0,
             "append maximum exact fit failed");
    refused({max, 0}, {1, 0}, {max, max}, {}, 0, 0, item, "append item wrap accepted");
    refused({0, max}, {0, 1}, {max, max}, {}, 0, 0, bytes, "append byte wrap accepted");
    const std::array<Cost, 2> huge{{{max - 1, max - 2}, {1, 2}}};
    accepted({}, {1, 1}, {max, max}, huge, max, 0, {2, 3}, 1,
             "window overflow did not drop oldest");
    const std::array<Cost, 2> invalidHuge{{{max, 0}, {1, 0}}};
    refused({}, {}, {max, max}, invalidHuge, max, 0, invalid,
            "window overflowing active aggregate accepted");
    accepted({max, max}, {max, max}, {max, max}, {}, 0, max, {max, max}, 0,
             "nearest max capacity or used total changed");
}

// Independent exhaustive oracle uses only small values: ordinary additions
// cannot overflow, and rolling results are recomputed for each possible suffix.
void boundedOracle() {
    constexpr std::string_view item = "per-frame replay item budget exceeded";
    constexpr std::string_view bytes = "per-frame replay instance-byte budget exceeded";
    constexpr std::string_view invalid = "active replay costs exceed their limits";
    std::array<Cost, 2> active{};
    for (std::size_t n = 0; n <= active.size(); ++n) {
        std::size_t combinations = 1;
        for (std::size_t i = 0; i < n; ++i) combinations *= 9;
        for (std::size_t code = 0; code < combinations; ++code) {
            auto digits = code;
            Cost total{};
            for (std::size_t i = 0; i < n; ++i) {
                const auto digit = digits % 9; digits /= 9;
                active[i] = {digit % 3, digit / 3};
                total.queueItems += active[i].queueItems;
                total.dynamicInstanceBytes += active[i].dynamicInstanceBytes;
            }
            const auto snapshot = active;
            const std::span<const Cost> inputs(active.data(), n);
            for (std::size_t limitItems = 0; limitItems <= 3; ++limitItems)
            for (std::size_t limitBytes = 0; limitBytes <= 3; ++limitBytes)
            for (std::size_t items = 0; items <= 2; ++items)
            for (std::size_t byteCount = 0; byteCount <= 2; ++byteCount) {
                const Cost limit{limitItems, limitBytes}, candidate{items, byteCount};
                // Append uses the provided aggregate; nearest validates only the
                // candidate and preserves that aggregate without recomputing it.
                if (total.queueItems + items > limitItems)
                    refused(total, candidate, limit, inputs, 0, 0, item, "append item oracle");
                else if (total.dynamicInstanceBytes + byteCount > limitBytes)
                    refused(total, candidate, limit, inputs, 0, 0, bytes, "append byte oracle");
                else accepted(total, candidate, limit, inputs, 0, 0,
                              {total.queueItems + items, total.dynamicInstanceBytes + byteCount},
                              0, "append result oracle");
                if (items > limitItems)
                    refused(total, candidate, limit, inputs, 0, 1, item, "nearest item oracle");
                else if (byteCount > limitBytes)
                    refused(total, candidate, limit, inputs, 0, 1, bytes, "nearest byte oracle");
                else accepted(total, candidate, limit, inputs, 0, 1, total, 0, "nearest total oracle");

                for (std::size_t capacity = 1; capacity <= 3; ++capacity) {
                    if (total.queueItems > limitItems || total.dynamicInstanceBytes > limitBytes) {
                        refused({}, candidate, limit, inputs, capacity, 0, invalid, "window active oracle");
                    } else if (items > limitItems) {
                        refused({}, candidate, limit, inputs, capacity, 0, item, "window item oracle");
                    } else if (byteCount > limitBytes) {
                        refused({}, candidate, limit, inputs, capacity, 0, bytes, "window byte oracle");
                    } else {
                        bool found = false;
                        for (std::size_t drop = 0; drop <= n; ++drop) {
                            Cost suffix = candidate;
                            for (std::size_t i = drop; i < n; ++i) {
                                suffix.queueItems += active[i].queueItems;
                                suffix.dynamicInstanceBytes += active[i].dynamicInstanceBytes;
                            }
                            if (n - drop + 1 <= capacity && suffix.queueItems <= limitItems &&
                                suffix.dynamicInstanceBytes <= limitBytes) {
                                accepted({77, 77}, candidate, limit, inputs, capacity, 0, suffix, drop,
                                         "window minimal suffix oracle");
                                found = true;
                                break;
                            }
                        }
                        check(found, "window oracle found no candidate-only suffix");
                    }
                }
            }
            for (std::size_t i = 0; i < active.size(); ++i)
                check(same(active[i], snapshot[i]), "bounded oracle input mutated");
        }
    }
}
}

int main() {
    namedCases();
    boundedOracle();
    std::cout << "streaming replay publication CPU contract passed\n";
}

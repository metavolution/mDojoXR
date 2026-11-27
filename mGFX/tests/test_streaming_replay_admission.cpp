#include "ReplayAdmission.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <type_traits>
#include <utility>

namespace {
using mgfx::scene::SceneReplayCost;
using streaming_showcase::ReplayAdmissionFailure;
using streaming_showcase::tryAdmitReplayCost;

static_assert(std::is_trivially_copyable_v<SceneReplayCost>);
static_assert(noexcept(tryAdmitReplayCost(std::declval<const SceneReplayCost&>(),
                                         std::declval<const SceneReplayCost&>(),
                                         std::declval<const SceneReplayCost&>())));

void check(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        std::exit(1);
    }
}

bool same(const SceneReplayCost& cost, std::size_t items, std::size_t bytes) {
    return cost.queueItems == items && cost.dynamicInstanceBytes == bytes;
}

void expectFailure(const SceneReplayCost& used, const SceneReplayCost& candidate,
                   const SceneReplayCost& limits, ReplayAdmissionFailure failure,
                   const char* message) {
    const auto result = tryAdmitReplayCost(used, candidate, limits);
    check(!result && result.error() == failure, message);
}

void testIndependentLimits() {
    const SceneReplayCost used{2, 10};
    const SceneReplayCost limits{5, 20};
    const SceneReplayCost tooManyItems{4, 1};
    const SceneReplayCost tooManyBytes{1, 11};
    expectFailure(used, tooManyItems, limits, ReplayAdmissionFailure::QueueItems,
                  "queue guard must reject over limit");
    expectFailure(used, tooManyBytes, limits, ReplayAdmissionFailure::DynamicInstanceBytes,
                  "byte guard must reject over limit");
    check(same(used, 2, 10) && same(limits, 5, 20) && same(tooManyItems, 4, 1) &&
          same(tooManyBytes, 1, 11), "rejection must leave all inputs unchanged");
    expectFailure(used, {4, 11}, limits, ReplayAdmissionFailure::QueueItems,
                  "queue failure has priority when both candidates exceed limits");
}

void testBoundaries() {
    const SceneReplayCost zero{};
    const auto empty = tryAdmitReplayCost(zero, zero, zero);
    check(empty && same(*empty, 0, 0), "zero budget accepts zero cost");
    expectFailure(zero, {1, 0}, zero, ReplayAdmissionFailure::QueueItems,
                  "zero item budget rejects one item");
    expectFailure(zero, {0, 1}, zero, ReplayAdmissionFailure::DynamicInstanceBytes,
                  "zero byte budget rejects one byte");

    const SceneReplayCost used{2, 10};
    const SceneReplayCost candidate{3, 10};
    const SceneReplayCost limits{5, 20};
    const auto exact = tryAdmitReplayCost(used, candidate, limits);
    check(exact && same(*exact, 5, 20), "exact fit returns summed total");
    check(same(used, 2, 10) && same(candidate, 3, 10) && same(limits, 5, 20),
          "success must leave all inputs unchanged");

    expectFailure({6, 0}, zero, limits, ReplayAdmissionFailure::QueueItems,
                  "already excessive item usage must reject");
    expectFailure({0, 21}, zero, limits, ReplayAdmissionFailure::DynamicInstanceBytes,
                  "already excessive byte usage must reject");
    expectFailure({6, 21}, zero, limits, ReplayAdmissionFailure::QueueItems,
                  "queue failure has priority when both used totals exceed limits");
}

void testMaximum() {
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    const SceneReplayCost limits{max, max};
    const auto exact = tryAdmitReplayCost({max - 1, max - 2}, {1, 2}, limits);
    check(exact && same(*exact, max, max), "maximum exact fit succeeds without overflow");
    expectFailure({max, 0}, {1, 0}, limits, ReplayAdmissionFailure::QueueItems,
                  "overflowing item sum must reject");
    expectFailure({0, max}, {0, 1}, limits, ReplayAdmissionFailure::DynamicInstanceBytes,
                  "overflowing byte sum must reject");
}

void testSequence() {
    const SceneReplayCost limits{8, 80};
    SceneReplayCost committed{};
    const auto prefix = tryAdmitReplayCost(committed, {3, 30}, limits);
    check(prefix && same(*prefix, 3, 30), "prefix admitted");
    committed = *prefix;
    const auto rejected = tryAdmitReplayCost(committed, {6, 1}, limits);
    check(!rejected && rejected.error() == ReplayAdmissionFailure::QueueItems,
          "oversized candidate rejected after prefix");
    check(same(committed, 3, 30), "rejected candidate leaves committed total intact");
    const auto tail = tryAdmitReplayCost(committed, {5, 50}, limits);
    check(tail && same(*tail, 8, 80), "later candidate can exactly fill remaining budget");
    committed = *tail;
    check(same(committed, 8, 80), "successful later candidate can be committed");
}
} // namespace

int main() {
    testIndependentLimits();
    testBoundaries();
    testMaximum();
    testSequence();
    check(streaming_showcase::replayAdmissionFailureMessage(ReplayAdmissionFailure::QueueItems) != nullptr &&
          streaming_showcase::replayAdmissionFailureMessage(ReplayAdmissionFailure::DynamicInstanceBytes) != nullptr,
          "failure messages must be available");
    std::cout << "streaming replay admission tests passed\n";
}

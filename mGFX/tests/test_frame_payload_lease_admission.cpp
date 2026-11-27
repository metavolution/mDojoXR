#include "detail/FramePayloadLeaseAdmission.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <vector>

namespace {
bool failNextAllocation = false;
std::size_t checks = 0;
}

// Only this standalone fixture replaces allocation. All requests/snapshots are
// prepared before arming it, so the injected failure targets production reserve.
void* operator new(std::size_t bytes) {
    if (std::exchange(failNextAllocation, false)) throw std::bad_alloc{};
    if (void* result = std::malloc(bytes ? bytes : 1)) return result;
    throw std::bad_alloc{};
}
void operator delete(void* pointer) noexcept { std::free(pointer); }
void operator delete(void* pointer, std::size_t) noexcept { std::free(pointer); }

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #condition); \
        std::abort(); \
    } \
} while (false)

namespace {
// Data only, matching Engine's row/request shape. Admission logic comes solely
// from the production helper; this fixture constructs no Engine or native state.
struct Lease { std::shared_ptr<const void> owner; std::uint64_t bytes = 0; };
struct Ledger { std::vector<Lease> owners; std::uint64_t bytes = 0; };
struct Request { std::shared_ptr<const void> owner; std::uint64_t retainedBytes = 0; };
constexpr auto maxBytes = std::numeric_limits<std::uint64_t>::max();
constexpr auto maxOwners = std::numeric_limits<std::size_t>::max();

bool admit(Ledger& slot, std::span<const Request> requests,
           std::size_t ownerLimit = 16, std::uint64_t byteLimit = 256) {
    return mgfx::detail::retainFramePayloadBatch(slot, requests, ownerLimit, byteLimit, 4096);
}

struct Snapshot {
    struct Row { const void* owner; std::uint64_t bytes; long references; };
    std::vector<Row> rows;
    const Lease* storage;
    std::size_t capacity;
    std::uint64_t bytes;
    explicit Snapshot(const Ledger& slot)
        : storage(slot.owners.data()), capacity(slot.owners.capacity()), bytes(slot.bytes) {
        for (const auto& row : slot.owners)
            rows.push_back({row.owner.get(), row.bytes, row.owner.use_count()});
    }
    void unchanged(const Ledger& slot) const {
        CHECK(slot.owners.data() == storage);
        CHECK(slot.owners.capacity() == capacity);
        CHECK(slot.owners.size() == rows.size());
        CHECK(slot.bytes == bytes);
        for (std::size_t i = 0; i < rows.size(); ++i) {
            CHECK(slot.owners[i].owner.get() == rows[i].owner);
            CHECK(slot.owners[i].bytes == rows[i].bytes);
            CHECK(slot.owners[i].owner.use_count() == rows[i].references);
        }
    }
};

void checkLimitsAndRollback() {
    auto a = std::make_shared<int>(1), b = std::make_shared<int>(2), c = std::make_shared<int>(3);
    Ledger slot;
    CHECK(admit(slot, {}, 0, 0));
    const std::array initial{Request{a, 8}};
    CHECK(admit(slot, initial, 1, 8));
    const std::array pair{Request{b, 4}, Request{c, 4}};
    const std::array nullAfterValid{Request{b, 1}, Request{nullptr, 0}};
    const Snapshot before(slot);
    const auto bReferences = b.use_count(), cReferences = c.use_count();
    CHECK(!admit(slot, nullAfterValid));
    before.unchanged(slot);
    CHECK(!admit(slot, pair, 2, 16));
    before.unchanged(slot);
    CHECK(!admit(slot, pair, 3, 15));
    before.unchanged(slot);
    CHECK(b.use_count() == bReferences && c.use_count() == cReferences);
    CHECK(admit(slot, pair, 3, 16));
    CHECK(slot.owners.size() == 3 && slot.bytes == 16);
    CHECK(slot.owners[0].owner.get() == a.get());
    CHECK(slot.owners[1].owner.get() == b.get());
    CHECK(slot.owners[2].owner.get() == c.get());
    CHECK(b.use_count() == bReferences + 1 && c.use_count() == cReferences + 1);

    // The bounded request count applies even if all requests name one owner.
    Ledger bounded;
    std::vector<Request> repeated(4097, Request{a, 1});
    const Snapshot empty(bounded);
    CHECK(!admit(bounded, repeated));
    empty.unchanged(bounded);
    repeated.pop_back();
    CHECK(admit(bounded, repeated, 1, 1));
    CHECK(bounded.owners.size() == 1 && bounded.bytes == 1);
}

void checkDuplicatesAndReducedLimits() {
    auto a = std::make_shared<int>(1), b = std::make_shared<int>(2);
    Ledger slot;
    const std::array repeated{Request{a, 8}, Request{a, 8}, Request{b, 4}, Request{b, 4}};
    CHECK(admit(slot, repeated, 2, 12));
    CHECK(slot.owners.size() == 2 && slot.bytes == 12);
    const Snapshot before(slot);
    // Known-only and empty requests still work below existing count/byte totals.
    CHECK(admit(slot, repeated, 0, 0));
    CHECK(admit(slot, {}, 0, 0));
    before.unchanged(slot);
    auto c = std::make_shared<int>(3);
    const std::array zeroNew{Request{c, 0}};
    CHECK(!admit(slot, zeroNew, 1, 256));
    CHECK(!admit(slot, zeroNew, 16, 11));
    before.unchanged(slot);

    const std::array existingConflict{Request{c, 100}, Request{a, 9}};
    const std::array batchConflict{Request{c, 100}, Request{c, 101}};
    for (const auto& requests : {existingConflict, batchConflict}) {
        const Snapshot beforeConflict(slot);
        bool threw = false;
        try { (void)admit(slot, requests, 2, 12); }
        catch (const std::invalid_argument&) { threw = true; }
        CHECK(threw); // Conflicts remain errors even after budget pressure.
        beforeConflict.unchanged(slot);
    }

    // Identity is owner.get(), not the shared_ptr control block.
    auto backing = std::make_shared<std::array<int, 2>>();
    std::shared_ptr<const void> first(backing, &(*backing)[0]);
    std::shared_ptr<const void> same(backing, &(*backing)[0]);
    std::shared_ptr<const void> other(backing, &(*backing)[1]);
    Ledger aliases;
    const std::array aliased{Request{first, 5}, Request{same, 5}, Request{other, 5}};
    CHECK(admit(aliases, aliased, 2, 10));
    CHECK(aliases.owners.size() == 2 && aliases.bytes == 10);
}

void checkOverflow() {
    auto a = std::make_shared<int>(1), b = std::make_shared<int>(2), c = std::make_shared<int>(3);
    Ledger slot;
    const std::array oversizedSum{Request{a, maxBytes}, Request{b, 1}};
    CHECK(!admit(slot, oversizedSum, maxOwners, maxBytes));
    CHECK(slot.owners.empty() && slot.bytes == 0);
    const std::array almostFull{Request{a, maxBytes - 1}};
    CHECK(admit(slot, almostFull, maxOwners, maxBytes));
    const Snapshot before(slot);
    const std::array tooMuch{Request{b, 2}};
    CHECK(!admit(slot, tooMuch, maxOwners, maxBytes));
    before.unchanged(slot);
    const std::array exact{Request{b, 1}};
    CHECK(admit(slot, exact, maxOwners, maxBytes));
    CHECK(slot.bytes == maxBytes && slot.owners.size() == 2);
    const std::array zero{Request{c, 0}};
    CHECK(admit(slot, zero, maxOwners, maxBytes));
    CHECK(slot.bytes == maxBytes && slot.owners.size() == 3);
}

void checkReserveFailureAndRetry() {
    auto a = std::make_shared<int>(1);
    Ledger slot;
    const std::array initial{Request{a, 8}};
    CHECK(admit(slot, initial));
    std::vector<Request> incoming;
    // Force growth even if this standard library overallocated the first reserve.
    const auto needed = slot.owners.capacity() - slot.owners.size() + 1;
    for (std::size_t i = 0; i < needed; ++i)
        incoming.push_back({std::make_shared<int>(2), 1});
    const auto incomingReferences = incoming.front().owner.use_count();
    const Snapshot before(slot);
    bool threw = false;
    failNextAllocation = true;
    try { (void)admit(slot, incoming, maxOwners, maxBytes); }
    catch (const std::bad_alloc&) { threw = true; }
    const bool failureConsumed = !failNextAllocation;
    failNextAllocation = false;
    CHECK(threw && failureConsumed);
    before.unchanged(slot);
    CHECK(incoming.front().owner.use_count() == incomingReferences);
    CHECK(admit(slot, incoming, maxOwners, maxBytes));
    CHECK(slot.owners.size() == needed + 1 && slot.bytes == 8 + needed);
    CHECK(incoming.front().owner.use_count() == incomingReferences + 1);
    const Snapshot retained(slot);
    failNextAllocation = true;
    const bool reused = admit(slot, incoming, 0, 0);
    const bool noAllocation = failNextAllocation;
    failNextAllocation = false;
    CHECK(reused && noAllocation);
    retained.unchanged(slot);
}

void checkOwnerLifetime() {
    auto earlier = std::make_shared<int>(1), added = std::make_shared<int>(2);
    std::weak_ptr<int> earlierWeak = earlier, addedWeak = added;
    Ledger slot;
    {
        const std::array request{Request{earlier, 1}};
        CHECK(admit(slot, request));
    }
    earlier.reset();
    {
        const std::array request{Request{added, 1}, Request{nullptr, 0}};
        CHECK(!admit(slot, request));
    }
    CHECK(!earlierWeak.expired() && added.use_count() == 1);
    {
        const std::array request{Request{added, 1}};
        CHECK(admit(slot, request));
    }
    added.reset();
    CHECK(!earlierWeak.expired() && !addedWeak.expired());
    // Explicit fixture clear models only releasing these references, not fences.
    slot.owners.clear();
    slot.bytes = 0;
    CHECK(earlierWeak.expired() && addedWeak.expired());
}
} // namespace

int main() {
    checkLimitsAndRollback();
    checkDuplicatesAndReducedLimits();
    checkOverflow();
    checkReserveFailureAndRetry();
    checkOwnerLifetime();
    std::printf("[FramePayloadLeaseAdmission] PASS: %zu checks; boundaries, duplicates, "
                "rollback, overflow, reserve failure/retry and lifetime\n", checks);
}

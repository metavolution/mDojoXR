// Cold cache publication must preserve accepted entries if node allocation fails.
// Compile only SurfaceBakeCache/TexturePayload; no baking, workers or native device.
#include "mgfx/procedural2B/surfaces/SurfaceBakeCache.h"

#include <cstdlib>
#include <iostream>
#include <new>
#include <utility>
#include <vector>

namespace {
using namespace mgfx::procedural2B::surfaces;
thread_local bool failAllocations = false;
struct FailAllocation {
    FailAllocation() { failAllocations = true; }
    ~FailAllocation() { failAllocations = false; }
};
int checks = 0;
int failures = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << message << '\n';
    }
}

std::vector<std::uint8_t> key(std::uint8_t value) { return {value}; }

BakedTextureSet texture(std::uint8_t value) {
    using namespace mgfx::scene;
    auto payload = TexturePayload::fromPreparedMipData(
        TexturePayloadFormat::Rgba8Srgb, TextureSource::Role::Color, 1, 1,
        std::vector<std::uint8_t>(4, value), {{0, 1, 1, 0, 4}});
    return {std::make_shared<const TexturePayload>(std::move(payload)), {}, {}};
}

void failsInsertion(SurfaceBakeCache& cache, std::vector<std::uint8_t> pending,
                    const BakedTextureSet& value) {
    // Key/value storage is already owned: this faults the cache's list-node
    // allocation, not fixture setup or a by-value key copy at the call site.
    bool rejected = false;
    {
        FailAllocation guard;
        try { cache.insert(std::move(pending), value); }
        catch (const std::bad_alloc&) { rejected = true; }
    }
    require(rejected, "cache insertion must propagate node allocation failure");
}

void testFailedPublication() {
    const auto first = texture(17), second = texture(33), replacement = texture(65);
    for (std::uint8_t failedKey : {1, 2, 3}) {
        SurfaceBakeCache cache(8, 2);
        cache.insert(key(1), first);
        cache.insert(key(2), second); // LRU: 2, 1.
        // Fail replacement of either entry, or a new key requiring eviction.
        failsInsertion(cache, key(failedKey), replacement);
        require(cache.entryCount() == 2 && cache.retainedBytes() == 8,
                "failed node allocation must preserve entry and byte counts");

        // Observe recency before any find() can repair/reorder the old LRU.
        cache.insert(key(4), replacement);
        const auto retained = cache.find(key(2));
        require(!cache.find(key(1)) && retained && retained->baseColor == second.baseColor,
                "failed insertion must preserve old values and the original LRU victim");
        const auto inserted = cache.find(key(4));
        require(inserted && inserted->baseColor == replacement.baseColor &&
                    cache.entryCount() == 2 && cache.retainedBytes() == 8,
                "cache must remain usable after allocation failure");
        require(failedKey != 3 || !cache.find(key(3)),
                "failed new key must never be published");
    }

    SurfaceBakeCache empty(8);
    failsInsertion(empty, key(1), first);
    require(empty.entryCount() == 0 && empty.retainedBytes() == 0,
            "failed first insertion must leave an empty cache");
    empty.insert(key(1), first);
    require(empty.find(key(1)).has_value(), "first insertion must be retryable after failure");

    SurfaceBakeCache cache(8, 2);
    cache.insert(key(1), first);
    cache.insert(key(2), second);
    auto larger = replacement;
    larger.normal = replacement.baseColor; // Two roles are conservatively charged as eight bytes.
    failsInsertion(cache, key(3), larger); // Old code evicts both entries before allocating.
    require(cache.entryCount() == 2 && cache.retainedBytes() == 8,
            "failed candidate requiring multiple evictions must preserve the full cache");
    const auto one = cache.find(key(1)), two = cache.find(key(2));
    require(one && two && one->baseColor == first.baseColor && two->baseColor == second.baseColor,
            "multi-eviction failure must retain both accepted payload owners");
}

void testSuccessfulReplacementAndEviction() {
    const auto a = texture(17), b = texture(33), c = texture(65);
    SurfaceBakeCache cache(8, 2);
    cache.insert(key(1), a);
    cache.insert(key(2), b);
    auto retained = cache.find(key(1)); // LRU: 1, 2.
    cache.insert(key(3), c);
    require(!cache.find(key(2)) && cache.find(key(1)) && cache.find(key(3)) &&
                cache.entryCount() == 2 && cache.retainedBytes() == 8,
            "successful insertion must honor find-promoted recency and exact capacity");
    auto twoRoles = b;
    twoRoles.normal = b.baseColor;
    cache.insert(key(1), twoRoles);
    const auto replaced = cache.find(key(1));
    require(replaced && replaced->baseColor == b.baseColor && replaced->normal == b.baseColor &&
                !cache.find(key(3)) && cache.entryCount() == 1 && cache.retainedBytes() == 8,
            "larger same-key replacement must charge roles and evict only required entries");
    cache.clear();
    require(!cache.find(key(1)) && cache.entryCount() == 0 && cache.retainedBytes() == 0,
            "clear must reset all cache ownership and accounting");
    require(retained && retained->baseColor == a.baseColor && retained->baseColor->bytes()[0] == 17,
            "eviction/replacement/clear must not invalidate externally retained immutable payloads");

    SurfaceBakeCache entryBound(100, 1);
    entryBound.insert(key(1), a);
    entryBound.insert(key(2), b);
    require(!entryBound.find(key(1)) && entryBound.find(key(2)) && entryBound.retainedBytes() == 4,
            "entry ceiling must evict even when byte capacity has room");
}

void testIgnoredCandidates() {
    const auto value = texture(17);
    SurfaceBakeCache cache(8, 2);
    cache.insert(key(1), value);
    auto oversized = value;
    oversized.normal = oversized.metallicRoughnessAo = value.baseColor;
    cache.insert(key(1), oversized);
    auto tooLong = std::vector<std::uint8_t>(4097, 1);
    {
        FailAllocation guard;
        cache.insert({}, value);
        cache.insert(std::move(tooLong), value);
        cache.insert({}, BakedTextureSet{});
    }
    const auto accepted = cache.find(key(1));
    require(accepted && !accepted->normal && accepted->baseColor == value.baseColor &&
                cache.entryCount() == 1 && cache.retainedBytes() == 4,
            "ignored keys/oversized replacements must preserve accepted content");
    cache.insert(key(2), BakedTextureSet{});
    require(!cache.find(key(2)) && cache.entryCount() == 1,
            "a valid key with no prepared payload must not publish an entry");

    auto largestKey = std::vector<std::uint8_t>(4096, 7);
    cache.insert(largestKey, value);
    std::optional<BakedTextureSet> found;
    {
        FailAllocation guard;
        found = cache.find(largestKey);
    }
    require(found && found->baseColor == value.baseColor && cache.retainedBytes() == 8,
            "maximum admitted key must support allocation-free lookup");
    for (auto limits : {std::pair<std::size_t, std::size_t>{0, 2}, {8, 0}}) {
        SurfaceBakeCache disabled(limits.first, limits.second);
        disabled.insert(key(1), value);
        require(disabled.entryCount() == 0 && disabled.retainedBytes() == 0,
                "zero capacity or entry allowance must disable caching");
    }
}
} // namespace

[[gnu::noinline]] void* operator new(std::size_t bytes) {
    if (failAllocations) throw std::bad_alloc();
    if (void* p = std::malloc(bytes ? bytes : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t bytes) { return ::operator new(bytes); }
[[gnu::noinline]] void operator delete(void* p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void* p) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete(void* p, std::size_t) noexcept { std::free(p); }
[[gnu::noinline]] void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main() {
    try {
        testFailedPublication();
        testSuccessfulReplacementAndEviction();
        testIgnoredCandidates();
    } catch (const std::exception& error) {
        require(false, error.what());
    }
    std::cout << "Surface cache: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

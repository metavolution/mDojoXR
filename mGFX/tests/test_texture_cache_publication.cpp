// Isolated, single-threaded allocation-failure checks for the real cache guard.
#include "../src/scene_adopt/TextureAdoptionPlan.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>

namespace {
using Guard = mgfx::scene_adopt::TextureCachePublicationGuard;
using Image = mgfx::vk::Image;

// Only the call to publish is armed. All owners, keys and cache setup are
// prepared before arming, and the hook disables itself before throwing.
bool armed = false;
std::size_t failAt = 0;
std::size_t allocationIndex = 0;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::shared_ptr<Image> image() {
    auto owner = std::make_shared<int>(1);
    // The guard only stores weak ownership; it never dereferences the pointer.
    return std::shared_ptr<Image>(owner, reinterpret_cast<Image*>(owner.get()));
}

bool sameOwner(const std::weak_ptr<Image>& a, const std::weak_ptr<Image>& b) {
    return !a.owner_before(b) && !b.owner_before(a);
}
}

void* operator new(std::size_t size) {
    if (armed && allocationIndex++ == failAt) {
        armed = false;
        throw std::bad_alloc();
    }
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
void arm(std::size_t position) {
    allocationIndex = 0;
    failAt = position;
    armed = true;
}

void enumerateFailures(bool expiredTarget) {
    // Long keys ensure recording a key performs allocation even if the vector
    // has spare capacity. Walk positions until publish first succeeds, instead
    // of relying on an implementation-specific count of map/vector allocations.
    const std::string liveKey(90, 'l');
    const std::string earlierKey(90, 'a');
    const std::string targetKey(90, 't');
    const auto live = image();
    const auto earlier = image();
    const auto candidate = image();
    bool completed = false;
    std::size_t failedPositions = 0;

    for (std::size_t position = 0; position != 128; ++position) {
        Guard::Cache cache;
        cache.reserve(16);
        cache.emplace(liveKey, live);
        std::weak_ptr<Image> oldExpired;
        if (expiredTarget) {
            auto old = image();
            oldExpired = old;
            cache.emplace(targetKey, old);
        }
        bool failed = false;
        {
            Guard guard(cache);
            guard.publish(earlierKey, earlier);
            arm(position);
            try {
                guard.publish(targetKey, candidate);
            } catch (const std::bad_alloc&) {
                failed = true;
            } catch (...) {
                armed = false;
                throw;
            }
            armed = false;
            check(cache.at(liveKey).lock() == live, "live cache entry changed");
            check(cache.at(earlierKey).lock() == earlier, "earlier candidate lost before rollback");
            if (failed) {
                ++failedPositions;
                const auto found = cache.find(targetKey);
                if (expiredTarget) {
                    check(found != cache.end() && found->second.expired() &&
                          sameOwner(found->second, oldExpired),
                          "expired entry changed on failed publication");
                } else {
                    check(found == cache.end(), "failed insertion remained in cache");
                }
            } else {
                check(cache.at(targetKey).lock() == candidate, "successful publication missing");
                completed = true;
            }
        }
        check(cache.find(earlierKey) == cache.end(), "earlier candidate survived rollback");
        check(cache.at(liveKey).lock() == live, "live cache entry lost on rollback");
        if (failed && expiredTarget) {
            const auto found = cache.find(targetKey);
            check(found != cache.end() && found->second.expired() &&
                  sameOwner(found->second, oldExpired), "expired entry lost on rollback");
        } else {
            check(cache.find(targetKey) == cache.end(), "candidate survived rollback");
        }
        if (completed) break;
    }
    check(completed && failedPositions > 0, "allocation failure enumeration incomplete");
    // The long target key requires a string allocation inside push_back; it is
    // the final allocating operation in either successful publication branch.
    // Enumerating through first success therefore faults at that boundary too.
}

void noOpAndDismiss() {
    Guard::Cache cache;
    const auto original = image();
    const auto other = image();
    const std::string liveKey(90, 'l');
    const std::string newKey(90, 'n');
    cache.emplace(liveKey, original);
    {
        Guard guard(cache);
        guard.publish("", other);
        guard.publish(newKey, {});
        guard.publish(liveKey, other);
        check(cache.size() == 1 && cache.at(liveKey).lock() == original,
              "empty, null or live duplicate publication changed cache");
        guard.publish(newKey, other);
        guard.dismiss();
    }
    check(cache.size() == 2 && cache.at(newKey).lock() == other &&
          cache.at(liveKey).lock() == original, "dismiss lost committed cache entries");
}
}

int main() try {
    noOpAndDismiss();
    enumerateFailures(false);
    enumerateFailures(true);
    std::cout << "cache publication allocation checks passed\n";
    return 0;
} catch (const std::exception& e) {
    armed = false;
    std::cerr << e.what() << '\n';
    return 1;
}

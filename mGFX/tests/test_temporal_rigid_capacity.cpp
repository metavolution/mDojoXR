#include "mgfx/TemporalRigidHistory.h"

#include <array>
#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <new>

namespace {
bool failNextAllocation = false;
bool injectedFailure = false;

bool check(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}
} // namespace

// This fixture is single-threaded: arm the one-shot fault immediately before
// reserve, and verify that it was actually consumed before making assertions.
void* operator new(std::size_t size) {
    if (failNextAllocation) {
        failNextAllocation = false;
        injectedFailure = true;
        throw std::bad_alloc();
    }
    if (void* p = std::malloc(size == 0 ? 1 : size)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

int main() {
    using namespace mgfx;
    TemporalRigidHistory history(1);
    TemporalRigidPose first{{42}, math::mat4(1.0f)};
    first.model[3][0] = 13.5f;
    const std::array initial{first};
    if (!check(history.commit(initial, 7), "initial commit failed")) return 1;

    bool threw = false;
    failNextAllocation = true;
    try {
        history.configureCapacity(128);
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    failNextAllocation = false;
    if (!check(threw && injectedFailure, "growth did not hit the injected allocation failure")) return 1;
    math::mat4 restored(0.0f);
    if (!check(history.capacity() == 1 && history.size() == 1 && history.renderSequence() == 7,
               "failed growth changed accepted history or capacity") ||
        !check(history.findPredecessor({42}, 7, restored), "failed growth lost predecessor") ||
        !check(restored == first.model, "failed growth changed predecessor matrix")) return 1;

    TemporalRigidPose second{{43}, math::mat4(1.0f)};
    const std::array next{second};
    if (!check(history.commit(next, 8), "commit after failed growth failed") ||
        !check(history.findPredecessor({43}, 8, restored), "new predecessor missing") ||
        !check(!history.findPredecessor({42}, 7, restored), "old predecessor remained visible")) return 1;

    history.configureCapacity(3);
    if (!check(history.capacity() == 3 && history.size() == 0 && history.renderSequence() == 0,
               "successful growth did not reset history")) return 1;
    const std::array pair{first, second};
    if (!check(history.commit(pair, 9), "commit after growth failed")) return 1;
    history.configureCapacity(1);
    if (!check(history.capacity() == 1 && history.size() == 0 && history.renderSequence() == 0,
               "successful shrink did not reset history") ||
        !check(!history.commit(pair, 10), "over-capacity commit was accepted") ||
        !check(history.size() == 0 && history.renderSequence() == 0,
               "rejected commit changed history") ||
        !check(history.commit(initial, 11), "commit at shrunk capacity failed")) return 1;
    return 0;
}

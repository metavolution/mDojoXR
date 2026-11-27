// Contract: audio/BoundedPlayQueue.h — audio handoff remains fixed-capacity,
// FIFO, and preserves the newest tactical feedback after a stall.

#include <cstdio>

#include "audio/BoundedPlayQueue.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

mdojo::audio::PlayRequest request(float gain) {
    return {mdojo::CueId::BoltFire, 0.0f, gain};
}

bool checkFifoAndEmptyBehavior() {
    mdojo::audio::BoundedPlayQueue queue;
    mdojo::audio::PlayRequest out{};
    if (queue.pop(out) || !queue.empty()) return fail("empty queue produced a request");
    if (queue.push(request(0.25f)) || queue.push(request(0.50f))) {
        return fail("non-full queue reported an eviction");
    }
    if (queue.size() != 2 || !queue.pop(out) || out.gain != 0.25f ||
        !queue.pop(out) || out.gain != 0.50f || !queue.empty()) {
        return fail("queue did not preserve FIFO ordering");
    }
    return true;
}

bool checkOverflowRetainsNewestRequests() {
    mdojo::audio::BoundedPlayQueue queue;
    for (std::size_t i = 0; i < mdojo::audio::BoundedPlayQueue::kCapacity; ++i) {
        if (queue.push(request(static_cast<float>(i)))) {
            return fail("queue evicted before fixed capacity was reached");
        }
    }
    if (!queue.push(request(64.0f)) || !queue.push(request(65.0f)) ||
        !queue.push(request(66.0f)) || queue.size() != mdojo::audio::BoundedPlayQueue::kCapacity) {
        return fail("queue did not report bounded overflow correctly");
    }

    mdojo::audio::PlayRequest out{};
    for (std::size_t expected = 3; expected <= 66; ++expected) {
        if (!queue.pop(out) || out.gain != static_cast<float>(expected)) {
            return fail("overflow did not evict only obsolete oldest requests");
        }
    }
    return queue.empty() ? true : fail("queue retained entries after complete drain");
}

}  // namespace

int main() {
    if (!checkFifoAndEmptyBehavior()) return 1;
    if (!checkOverflowRetainsNewestRequests()) return 1;
    std::puts("bounded play queue contract ok");
    return 0;
}

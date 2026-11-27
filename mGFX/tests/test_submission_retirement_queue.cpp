#include "mgfx/SubmissionRetirementQueue.h"

#include <cstddef>
#include <cstdlib>
#include <iostream>
#include <new>
#include <utility>

namespace {
bool failNextAllocation = false;
bool injectedFailure = false;

bool check(bool condition, const char* message) {
    if (!condition) std::cerr << message << '\n';
    return condition;
}

// Moving an entry transfers its lifetime marker. This also observes the
// move-assignment path used when completed entries are erased out of order.
struct Payload {
    bool* alive = nullptr;
    Payload() noexcept = default;
    explicit Payload(bool& marker) noexcept : alive(&marker) { marker = true; }
    Payload(const Payload&) = delete;
    Payload& operator=(const Payload&) = delete;
    Payload(Payload&& other) noexcept : alive(std::exchange(other.alive, nullptr)) {}
    Payload& operator=(Payload&& other) noexcept {
        if (this != &other) {
            release();
            alive = std::exchange(other.alive, nullptr);
        }
        return *this;
    }
    ~Payload() noexcept { release(); }
    void release() noexcept {
        if (alive) *std::exchange(alive, nullptr) = false;
    }
};
} // namespace

// A single-threaded, one-shot fault is armed only around the real reserve call.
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
    bool firstAlive = false;
    bool secondAlive = false;
    bool thirdAlive = false;
    bool fourthAlive = false;
    bool fifthAlive = false;
    mgfx::SubmissionRetirementQueue<Payload> queue;
    if (!check(queue.empty() && queue.capacity() == 0 && !queue.canRetire(),
               "initial zero capacity admitted retirement")) return 1;
    queue.configureCapacity(2);
    queue.retire(1, 20, Payload(firstAlive));

    bool threw = false;
    failNextAllocation = true;
    try {
        queue.configureCapacity(128);
    } catch (const std::bad_alloc&) {
        threw = true;
    }
    failNextAllocation = false;
    if (!check(threw && injectedFailure, "growth did not inject reserve failure") ||
        !check(queue.capacity() == 2 && queue.size() == 1 && queue.canRetire(),
               "failed growth changed capacity, entries or admission") ||
        !check(firstAlive, "failed growth destroyed a retained payload")) return 1;

    // Reserved capacity must admit the second payload without allocating.
    failNextAllocation = true;
    queue.retire(2, 10, Payload(secondAlive));
    const bool retirementDidNotAllocate = failNextAllocation;
    failNextAllocation = false;
    if (!check(retirementDidNotAllocate, "admitted retirement allocated") ||
        !check(queue.size() == 2 && !queue.canRetire() && firstAlive && secondAlive,
               "retirement admission or payload lifetime is incorrect") ||
        !check(queue.collectCompleted(9) == 0 && firstAlive && secondAlive,
               "payload retired before its completion serial") ||
        !check(queue.collectCompleted(10) == 1 && firstAlive && !secondAlive,
               "out-of-order completion released the wrong payload") ||
        !check(queue.collectCompleted(19) == 0 && firstAlive,
               "remaining payload retired too early") ||
        !check(queue.collectCompleted(20) == 1 && !firstAlive && queue.empty(),
               "completed payload was not retired")) return 1;

    queue.configureCapacity(4);
    queue.retire(3, 30, Payload(thirdAlive));
    queue.retire(4, 40, Payload(fourthAlive));
    queue.retire(5, 50, Payload(fifthAlive));
    queue.configureCapacity(1);
    if (!check(queue.capacity() == 1 && queue.size() == 3 && !queue.canRetire(),
               "shrink did not preserve outstanding entries") ||
        !check(queue.collectCompleted(30) == 1 && !thirdAlive && fourthAlive && fifthAlive
               && !queue.canRetire(), "admission opened too soon after shrink") ||
        !check(queue.collectCompleted(40) == 1 && !fourthAlive && fifthAlive
               && !queue.canRetire(), "admission opened at the capacity limit") ||
        !check(queue.collectCompleted(50) == 1 && !fifthAlive && queue.canRetire(),
               "admission did not reopen below capacity")) return 1;
    queue.configureCapacity(0);
    if (!check(queue.empty() && queue.capacity() == 0 && !queue.canRetire(),
               "zero capacity admitted retirement after shrink")) return 1;
    return 0;
}

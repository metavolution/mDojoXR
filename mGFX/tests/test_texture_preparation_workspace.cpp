// Actual legacy mip cooker/footprint and shared adoption job window.
#include "mgfx/scene/TexturePayload.h"
#include "../src/scene/TexturePreparationWorkspace.h"
#include <AdoptionJobWindow.h>

#include <array>
#include <atomic>
#include <chrono>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace mgfx::scene {
void DecodedImage::Deleter::operator()(std::uint8_t* pixels) const noexcept { delete[] pixels; }
}

namespace {
using namespace std::chrono_literals;
using mgfx::core::TaskGraph;
using mgfx::scene_adopt::AdoptionJobWindow;

void check(bool ok, const char* reason) { if (!ok) throw std::runtime_error(reason); }

// Every worker has a finite escape even if the test itself fails. The owner
// explicitly opens each gate before asserting or joining an admission future.
class Gate {
public:
    Gate() : future_(promise_.get_future().share()) {}
    ~Gate() { open(); }
    void open() noexcept {
        if (!opened_.exchange(true)) promise_.set_value();
    }
    void wait() const {
        if (future_.wait_for(5s) != std::future_status::ready)
            throw std::runtime_error("worker gate timed out");
    }
private:
    std::promise<void> promise_;
    std::shared_future<void> future_;
    std::atomic<bool> opened_{false};
};

// Declared after captured locals and before submission, so exceptional exits
// settle workers while their borrowed inputs still exist.
struct WindowCleanup {
    TaskGraph& graph;
    AdoptionJobWindow& window;
    Gate& gate;
    ~WindowCleanup() { gate.open(); graph.waitAll(); window.drain(); }
};

void waitReady(std::future<void>& future, const char* reason, Gate* gate = nullptr) {
    if (future.wait_for(5s) != std::future_status::ready) {
        if (gate) gate->open();
        throw std::runtime_error(reason);
    }
    try { future.get(); }
    catch (...) { if (gate) gate->open(); throw; }
}

std::exception_ptr captureFailure(const auto& operation) {
    try { operation(); } catch (...) { return std::current_exception(); }
    return {};
}

void wraps(std::uint32_t capacity) {
    constexpr unsigned waves = 20;
    TaskGraph graph(4);
    AdoptionJobWindow window(capacity, 256, 256);
    std::vector<std::atomic<unsigned>> executions(waves * (capacity + 1));
    for (auto& count : executions) count = 0;
    for (unsigned wave = 0; wave < waves; ++wave) {
        Gate gate;
        std::vector<std::promise<void>> entered(capacity);
        std::vector<std::future<void>> enteredFutures;
        for (auto& signal : entered) enteredFutures.push_back(signal.get_future());
        auto witness = std::make_shared<int>(42);
        std::weak_ptr<int> weak = witness;
        WindowCleanup cleanup{graph, window, gate};
        for (unsigned i = 0; i < capacity; ++i) {
            const auto index = wave * (capacity + 1) + i;
            window.enqueue(graph, [&, index, i, held = witness] {
                entered[i].set_value();
                gate.wait();
                check(*held == 42, "worker lost captured resource");
                ++executions[index];
            }, i % 2 ? 7 : 0, i % 2 ? 0 : 11);
        }
        for (auto& enteredFuture : enteredFutures)
            waitReady(enteredFuture, "gated worker did not start", &gate);
        witness.reset();
        std::promise<void> started;
        auto startedFuture = started.get_future();
        auto admission = std::async(std::launch::async, [&] {
            started.set_value();
            const auto index = wave * (capacity + 1) + capacity;
            window.enqueue(graph, [&, index] { ++executions[index]; }, 1, 1);
        });
        waitReady(startedFuture, "admission did not start", &gate);
        const bool blocked = admission.wait_for(40ms) == std::future_status::timeout;
        const bool retained = !weak.expired();
        gate.open();
        waitReady(admission, "admission did not resume");
        window.drain();
        graph.waitAll();
        check(blocked, "job capacity failed to block admission");
        check(retained, "gated worker resource was not retained");
        check(!window.failure(), "unexpected worker failure in ring test");
    }
    for (const auto& count : executions)
        check(count == 1, "job did not execute exactly once across ring wraps");
}

void bytePressure(std::size_t firstDecoded, std::size_t firstWorkspace,
                  std::size_t nextDecoded, std::size_t nextWorkspace,
                  const char* reason) {
    TaskGraph graph(2);
    AdoptionJobWindow window(3, 32, 128);
    Gate gate;
    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    WindowCleanup cleanup{graph, window, gate};
    window.enqueue(graph, [&] { entered.set_value(); gate.wait(); },
                   firstDecoded, firstWorkspace);
    waitReady(enteredFuture, "worker did not enter gate", &gate);
    std::promise<void> started;
    auto startedFuture = started.get_future();
    auto admission = std::async(std::launch::async, [&] {
        started.set_value();
        window.enqueue(graph, [] {}, nextDecoded, nextWorkspace);
    });
    waitReady(startedFuture, "byte admission did not start", &gate);
    const bool blocked = admission.wait_for(40ms) == std::future_status::timeout;
    gate.open();
    waitReady(admission, "byte admission did not resume");
    window.drain();
    graph.waitAll();
    check(blocked, reason);
    check(!window.failure(), "unexpected reservation worker result");
    // Both limits can be reserved again after successful retirement.
    window.enqueue(graph, [] {}, 32, 128);
    window.drain();
    graph.waitAll();
}

void failedRetirement(std::uint32_t capacity, std::size_t firstDecoded,
                      std::size_t firstWorkspace, std::size_t nextDecoded,
                      std::size_t nextWorkspace, bool directWait) {
    TaskGraph graph(2);
    AdoptionJobWindow window(capacity, 32, 128);
    Gate gate;
    std::promise<void> entered;
    auto enteredFuture = entered.get_future();
    std::atomic<unsigned> rejectedRuns{0};
    WindowCleanup cleanup{graph, window, gate};
    window.enqueue(graph, [&] {
        entered.set_value();
        gate.wait();
        throw std::runtime_error("original worker failure");
    }, firstDecoded, firstWorkspace);
    waitReady(enteredFuture, "failing worker did not start", &gate);
    std::promise<void> started;
    auto startedFuture = started.get_future();
    auto admission = std::async(std::launch::async, [&] {
        started.set_value();
        return captureFailure([&] {
            if (directWait) window.waitForRoom(nextDecoded, nextWorkspace);
            else window.enqueue(graph, [&] { ++rejectedRuns; }, nextDecoded, nextWorkspace);
        });
    });
    waitReady(startedFuture, "failure admission did not start", &gate);
    const bool blocked = admission.wait_for(40ms) == std::future_status::timeout;
    gate.open();
    const bool ready = admission.wait_for(5s) == std::future_status::ready;
    check(ready, "failure admission did not resume");
    const auto observed = admission.get();
    graph.waitAll();
    window.drain();
    check(blocked, "failure admission did not wait for retirement");
    check(observed && observed == window.failure(),
          "post-retirement check did not rethrow original failure");
    std::string message;
    try { std::rethrow_exception(observed); }
    catch (const std::exception& e) { message = e.what(); }
    check(message == "original worker failure", "wrong worker failure observed");
    check(rejectedRuns == 0, "replacement callable ran after failed retirement");

    const auto repeated = captureFailure([&] {
        window.enqueue(graph, [&] { ++rejectedRuns; });
    });
    graph.waitAll();
    window.drain();
    check(repeated && repeated == observed,
          "entry check did not rethrow original failure");
    check(rejectedRuns == 0, "replacement callable ran after observed failure");
    const auto oversized = captureFailure([&] { window.waitForRoom(33, 129); });
    check(oversized && oversized == observed,
          "oversized admission did not rethrow original failure");
}

void capacityAndFailures() {
    bool invalidJobs = false;
    try { AdoptionJobWindow invalid(0, 32, 128); }
    catch (const std::invalid_argument&) { invalidJobs = true; }
    check(invalidJobs, "zero jobs accepted");
    AdoptionJobWindow empty(3, 32, 128);
    bool decoded = false, workspace = false;
    try { empty.waitForRoom(33, 1); }
    catch (const mgfx::scene::TextureDecodeCapacityError&) { decoded = true; }
    try { empty.waitForRoom(1, 129); }
    catch (const mgfx::scene::TextureDecodeCapacityError&) { workspace = true; }
    check(decoded && workspace, "oversized request accepted on empty window");
    bytePressure(16, 1, 17, 1, "decoded bytes did not block admission");
    bytePressure(1, 64, 1, 65, "workspace bytes did not block admission");
    bytePressure(32, 128, 32, 128, "exact-fit success was not reserved");
    for (bool directWait : {false, true}) {
        failedRetirement(1, 0, 0, 0, 0, directWait); // capacity
        failedRetirement(3, 16, 1, 17, 1, directWait); // decoded
        failedRetirement(3, 1, 64, 1, 65, directWait); // workspace
    }
}

void retainedReadyFuture() {
    TaskGraph graph(1);
    AdoptionJobWindow window(2, 32, 128);
    std::atomic<unsigned> acceptedRuns{0};
    window.enqueue(graph, [] { throw std::runtime_error("ready future failure"); }, 1, 1);
    graph.waitAll();
    check(!window.failure(), "failure recorded before ready future retirement");
    // A ready failure remains unobserved when there is still room.
    window.enqueue(graph, [&] { ++acceptedRuns; }, 1, 1);
    window.drain();
    graph.waitAll();
    check(acceptedRuns == 1, "ready failure was observed before retirement");
    check(static_cast<bool>(window.failure()), "ready future failure not retired");
}

void failureOrder() {
    TaskGraph graph(2);
    AdoptionJobWindow window(2, 32, 128);
    Gate first;
    std::promise<void> firstStarted;
    auto firstStartedFuture = firstStarted.get_future();
    WindowCleanup cleanup{graph, window, first};
    window.enqueue(graph, [&] {
        firstStarted.set_value();
        first.wait();
        throw std::runtime_error("first submitted failure");
    }, 16, 64);
    waitReady(firstStartedFuture, "first failure did not enter gate", &first);
    window.enqueue(graph, [] { throw std::runtime_error("second submitted failure"); }, 16, 64);
    // The marker runs only after the second failure on the available worker.
    auto marker = graph.enqueue([] {});
    waitReady(marker, "second failure did not finish first", &first);
    first.open();
    window.drain(); // noexcept, even when both accepted workers failed
    graph.waitAll();
    check(static_cast<bool>(window.failure()), "worker failure was lost");
    std::string message;
    try { std::rethrow_exception(window.failure()); }
    catch (const std::exception& e) { message = e.what(); }
    check(message == "first submitted failure", "first reclaimed failure was not retained");
}
} // namespace

int main() try {
    using namespace mgfx;
    const auto fp = scene::detail::rgba8MipFootprint(3, 5, true);
    check(fp.baseBytes == 60 && fp.chainBytes == 72 && fp.levels == 3, "odd mip footprint");
    const auto flat = scene::detail::rgba8MipFootprint(3, 5, false);
    check(flat.baseBytes == 60 && flat.chainBytes == 60 && flat.levels == 1, "base-only footprint");
    bool overflow = false;
    try { (void)scene::detail::rgba8MipFootprint(
        std::numeric_limits<std::uint32_t>::max(), std::numeric_limits<std::uint32_t>::max(), true); }
    catch (const std::overflow_error&) { overflow = true; }
    check(overflow, "overflow accepted");

    scene::DecodedImage decoded;
    decoded.width = 3; decoded.height = 5; decoded.ok = true;
    decoded.pixels = scene::DecodedImage::pixels_type(new std::uint8_t[60]{}, {});
    scene::TextureSource source{};
    auto payload = scene::TexturePayload::fromDecodedRgba8(decoded, source);
    check(payload.bytes().size() == fp.chainBytes && payload.mips().size() == fp.levels,
          "actual cooked mip chain differs from reservation");
    source.mip = scene::TextureSource::MipFilter::Disabled;
    auto single = scene::TexturePayload::fromDecodedRgba8(decoded, source);
    check(single.bytes().size() == flat.chainBytes && single.mips().size() == flat.levels,
          "actual base-only payload differs from reservation");

    wraps(1);
    wraps(3);
    capacityAndFailures();
    retainedReadyFuture();
    failureOrder();
    std::cout << "texture preparation workspace checks passed\n";
    return 0;
} catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }

#pragma once

// Non-blocking Quest cold-start splash frame & lifecycle pump (`QuestSplashFramePump`).
//
// Keeps ALL Vulkan / OpenXR calls strictly on the calling (main Quest) thread
// while heavy pure-CPU room synthesis or pre-warm executes on a `std::async`
// worker thread. The main thread continuously polls host lifecycle events and
// optionally pumps lightweight OpenXR frames (`layerCount = 0` via
// `QuestFrameScope` when a `QuestPresentationRuntime` already exists) without
// advancing gameplay `SessionExecution` clocks or capture timers.
//
// Pure & header-only so contract tests on Linux can exercise every branch
// with mock `cpuWork`, `pollLifecycle`, and `pumpSplashFrame` callbacks without
// requiring a live OpenXR runtime.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <exception>
#include <future>
#include <optional>
#include <type_traits>
#include <utility>

#include "mgfx/vk/XRFrameReceipt.h"

namespace mdojo {

template <typename T>
struct QuestSplashPumpOutcome {
    bool completed = false;
    bool stoppedByLifecycle = false;
    bool sessionEnded = false;
    std::uint64_t splashFramesPumped = 0;
    std::optional<mgfx::vk::XRFrameReceipt> xrFailure;
    std::optional<T> value;

    [[nodiscard]] bool hasXRFailure() const noexcept {
        return xrFailure.has_value() && xrFailure->failed();
    }
};

template <>
struct QuestSplashPumpOutcome<void> {
    bool completed = false;
    bool stoppedByLifecycle = false;
    bool sessionEnded = false;
    std::uint64_t splashFramesPumped = 0;
    std::optional<mgfx::vk::XRFrameReceipt> xrFailure;

    [[nodiscard]] bool hasXRFailure() const noexcept {
        return xrFailure.has_value() && xrFailure->failed();
    }
};

template <typename CpuWorkFn, typename PollLifecycleFn, typename PumpSplashFrameFn>
auto runQuestSplashFramePump(
    CpuWorkFn&& cpuWork,
    PollLifecycleFn&& pollLifecycle,
    PumpSplashFrameFn&& pumpSplashFrame,
    std::chrono::milliseconds pollInterval = std::chrono::milliseconds(4)) {
    constexpr bool kTakesStopFlag =
        std::is_invocable_v<std::decay_t<CpuWorkFn>&, const std::atomic<bool>&>;
    using RawResult = std::conditional_t<
        kTakesStopFlag,
        std::invoke_result<std::decay_t<CpuWorkFn>&, const std::atomic<bool>&>,
        std::invoke_result<std::decay_t<CpuWorkFn>&>>::type;
    using Outcome = QuestSplashPumpOutcome<RawResult>;

    Outcome outcome{};
    std::atomic<bool> stopRequested{false};

    auto launchWork = [work = std::forward<CpuWorkFn>(cpuWork),
                       &stopRequested]() mutable -> RawResult {
        if constexpr (kTakesStopFlag) {
            return work(stopRequested);
        } else {
            return work();
        }
    };

    auto future = std::async(std::launch::async, std::move(launchWork));

    // Guarantee the async worker cannot outlive `&stopRequested` even if
    // `pollLifecycle` or `pumpSplashFrame` throws synchronously on the main thread.
    struct AsyncFutureDrainGuard {
        std::future<RawResult>& future;
        std::atomic<bool>& stopFlag;
        bool settled = false;
        ~AsyncFutureDrainGuard() noexcept {
            if (!settled && future.valid()) {
                stopFlag.store(true, std::memory_order_release);
                try {
                    future.wait();
                } catch (...) {
                }
            }
        }
    } drainGuard{future, stopRequested, false};

    for (;;) {
        if (!pollLifecycle()) {
            stopRequested.store(true, std::memory_order_release);
            outcome.stoppedByLifecycle = true;
            break;
        }
        if (future.wait_for(std::chrono::milliseconds::zero()) == std::future_status::ready) {
            break;
        }
        if (!outcome.hasXRFailure() && !outcome.sessionEnded) {
            const mgfx::vk::XRFrameReceipt receipt = pumpSplashFrame();
            ++outcome.splashFramesPumped;
            if (receipt.failed()) {
                // Sticky latch: preserve the first fatal OpenXR frame failure and
                // stop calling pumpSplashFrame() while waiting on remaining CPU work.
                outcome.xrFailure = receipt;
            } else if (receipt.sessionEnded()) {
                outcome.sessionEnded = true;
            }
        }
        if (future.wait_for(pollInterval) == std::future_status::ready) {
            break;
        }
    }

    if (outcome.stoppedByLifecycle) {
        future.wait();
        drainGuard.settled = true;
        return outcome;
    }

    if constexpr (std::is_void_v<RawResult>) {
        future.get();
        drainGuard.settled = true;
        outcome.completed = true;
    } else {
        outcome.value = future.get();
        drainGuard.settled = true;
        outcome.completed = true;
    }
    return outcome;
}

}  // namespace mdojo

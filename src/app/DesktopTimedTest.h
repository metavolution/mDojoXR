#pragma once

#include <chrono>
#include <cstdint>
#include <optional>

namespace mdojo {

// Presentation evidence only. This clock never drives simulation or tracking.
// A confirmed presentation starts the interval; construction/setup does not.
struct DesktopTimedTestReceipt {
    bool enabled = false;
    int durationSeconds = 0;
    int captureAfterSeconds = 0;
    std::uint32_t firstConfirmedStep = 0;
    std::uint32_t selectedStep = 0;
    double firstConfirmedAfterStartSeconds = -1.0;
    double captureElapsedSeconds = -1.0;
    double endElapsedSeconds = -1.0;
    bool captureConfirmed = false;
};

class DesktopTimedTest {
public:
    using Clock = std::chrono::steady_clock;
    using TimePoint = Clock::time_point;
    static constexpr int startupLimitSeconds = 15;

    explicit DesktopTimedTest(TimePoint started = Clock::now()) : m_started(started) {}

    [[nodiscard]] bool startupExpired(TimePoint now) const noexcept {
        return !m_epoch && seconds(now - m_started) >= startupLimitSeconds;
    }

    // The caller has already observed the native receipt and passes only a
    // confirmed frame. Recovery and skipped submissions cannot reset the epoch.
    void observeConfirmed(DesktopTimedTestReceipt& receipt, std::uint32_t step,
                          TimePoint now) noexcept {
        if (!receipt.enabled || step == 0 || startupExpired(now)) return;
        if (!m_epoch) {
            m_epoch = now;
            receipt.firstConfirmedStep = step;
            receipt.firstConfirmedAfterStartSeconds = seconds(now - m_started);
        }
        if (receipt.selectedStep == step) receipt.captureConfirmed = true;
    }

    [[nodiscard]] bool durationReached(const DesktopTimedTestReceipt& receipt,
                                       TimePoint now) const noexcept {
        return receipt.enabled && m_epoch && elapsed(now) >= receipt.durationSeconds;
    }

    // Select once, before native admission, for this exact completed step.
    // A failed/skipped admission is terminal evidence, never a deferred retry.
    [[nodiscard]] bool selectCapture(DesktopTimedTestReceipt& receipt, std::uint32_t step,
                                     TimePoint now) const noexcept {
        if (!receipt.enabled || !m_epoch || receipt.selectedStep != 0 || step == 0)
            return false;
        const double age = elapsed(now);
        if (age < receipt.captureAfterSeconds || age >= receipt.durationSeconds) return false;
        receipt.selectedStep = step;
        receipt.captureElapsedSeconds = age;
        return true;
    }

    void finish(DesktopTimedTestReceipt& receipt, TimePoint now) const noexcept {
        if (receipt.enabled && m_epoch) receipt.endElapsedSeconds = elapsed(now);
    }

private:
    static double seconds(Clock::duration value) noexcept {
        return std::chrono::duration<double>(value).count();
    }
    [[nodiscard]] double elapsed(TimePoint now) const noexcept {
        return m_epoch ? seconds(now - *m_epoch) : -1.0;
    }
    TimePoint m_started;
    std::optional<TimePoint> m_epoch;
};

}  // namespace mdojo

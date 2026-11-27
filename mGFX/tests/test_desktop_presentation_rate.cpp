#include "DesktopPresentationRate.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using epi_sculpt::DesktopPresentationRate;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
bool near(double a, double b) { return std::abs(a - b) < 1e-8; }

void confirmedWithRetries() {
    DesktopPresentationRate meter(1.0);
    // Fixed total elapsed time: 20 accepted frames and 10,000 quick retries.
    for (int i = 0; i < 10000; ++i) meter.observe(0.00005, false);
    for (int i = 0; i < 20; ++i) meter.observe(0.025, true);
    // Flush the window if binary floating point left the total infinitesimally
    // below the threshold; this adds no confirmed frame.
    meter.observe(1e-12, false);
    check(std::abs(meter.framesPerSecond() - 20.0) < 1e-6,
          "retry attempts inflated the confirmed presentation rate");
}

void firstWindowAndRecovery() {
    DesktopPresentationRate meter;
    meter.observe(0.2, true);
    meter.observe(0.1, false);
    check(meter.framesPerSecond() == 0.0, "partial first window produced a rate");
    meter.observe(0.2, true);
    check(near(meter.framesPerSecond(), 4.0), "first completed window wrong");
    for (int i = 0; i < 10000; ++i) meter.observe(0.00005, false);
    meter.observe(1e-12, false);
    check(meter.framesPerSecond() == 0.0, "retry-only window retained old rate");
    meter.observe(0.1, true);
    meter.observe(0.4, true);
    check(near(meter.framesPerSecond(), 4.0), "rate did not recover after retries");
}

void invalidElapsed() {
    DesktopPresentationRate meter;
    meter.observe(0.5, true);
    check(near(meter.framesPerSecond(), 2.0), "setup window failed");
    for (double bad : {0.0, -1.0, std::numeric_limits<double>::infinity(),
                       std::numeric_limits<double>::quiet_NaN()}) {
        meter.observe(0.1, true);
        meter.observe(bad, true);
        check(meter.framesPerSecond() == 0.0, "invalid time retained stale rate");
        meter.observe(0.5, false);
        check(meter.framesPerSecond() == 0.0, "invalid interval counted a frame");
    }
    DesktopPresentationRate fallback(std::numeric_limits<double>::quiet_NaN());
    fallback.observe(0.5, true);
    check(near(fallback.framesPerSecond(), 2.0), "invalid period did not use default");
}
} // namespace

int main() try {
    confirmedWithRetries(); firstWindowAndRecovery(); invalidElapsed();
    std::cout << "desktop presentation rate checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

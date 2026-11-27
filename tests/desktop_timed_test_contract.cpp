#include "app/DesktopTimedTest.h"
#include <cstdio>

int main() {
    using mdojo::DesktopTimedTest;
    using namespace std::chrono_literals;
    const DesktopTimedTest::TimePoint start{};
    DesktopTimedTest clock(start);
    mdojo::DesktopTimedTestReceipt receipt{.enabled=true, .durationSeconds=7,
                                         .captureAfterSeconds=5};
    int failures = 0;
    const auto check = [&](bool value, const char* meaning) {
        if (!value) { std::fprintf(stderr, "%s\n", meaning); ++failures; }
    };
    check(!clock.selectCapture(receipt, 1, start+6s), "No capture before confirmed presentation");
    check(!clock.durationReached(receipt, start+10s), "Setup time is not presentation duration");
    clock.observeConfirmed(receipt, 3, start+2s);
    check(receipt.firstConfirmedStep==3 && receipt.firstConfirmedAfterStartSeconds==2,
          "First confirmation binds step and startup age");
    clock.observeConfirmed(receipt, 4, start+3s);
    check(!clock.selectCapture(receipt, 9, start+6999ms), "Capture threshold is inclusive and exact");
    check(clock.selectCapture(receipt, 10, start+7s), "Select actual completed step at threshold");
    check(receipt.selectedStep==10 && receipt.captureElapsedSeconds==5,
          "Capture time is relative to original confirmation");
    check(!clock.selectCapture(receipt, 11, start+8s), "Skipped/rejected capture cannot be relabeled");
    clock.observeConfirmed(receipt, 11, start+8s);
    check(!receipt.captureConfirmed, "Another confirmed step cannot confirm the capture");
    check(!clock.durationReached(receipt, start+8999ms), "Duration must actually elapse");
    check(clock.durationReached(receipt, start+9s), "Stop at wall deadline");
    clock.finish(receipt, start+9s);
    check(receipt.endElapsedSeconds==7, "Receipt records presentation interval, not teardown");
    check(!clock.startupExpired(start+100s), "Recovery never resets first confirmation");

    DesktopTimedTest late(start);
    mdojo::DesktopTimedTestReceipt pending{.enabled=true, .durationSeconds=7,
                                         .captureAfterSeconds=5};
    check(!late.startupExpired(start+14999ms) && late.startupExpired(start+15s),
          "No-presentation startup is bounded");
    late.observeConfirmed(pending, 1, start+15s);
    check(pending.firstConfirmedStep==0, "Late confirmation cannot erase startup failure");
    DesktopTimedTest expired(start);
    expired.observeConfirmed(pending, 1, start);
    check(!expired.selectCapture(pending, 8, start+7s), "No capture after run duration");
    check(expired.selectCapture(pending, 6, start+5s), "In-range exact capture can be selected");
    expired.observeConfirmed(pending, 6, start+5001ms);
    check(pending.captureConfirmed, "Only the selected confirmation closes capture evidence");
    return failures ? 1 : 0;
}

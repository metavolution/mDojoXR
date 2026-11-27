#include "app/QuestLiveTiming.h"

#include <cassert>
#include <chrono>

int main() {
    using mdojo::QuestLiveTiming;
    using namespace std::chrono_literals;
    QuestLiveTiming timing;
    const QuestLiveTiming::TimePoint start{};
    assert(timing.elapsed(start + 20s) < 0);
    assert(!timing.selectCapture(1, start + 20s, 5, 7, 0.0));
    timing.observeProjection(3, start + 2s);
    timing.observeProjection(4, start + 3s); // A later projection cannot reset the epoch.
    assert(timing.firstProjectionStep == 3);
    assert(!timing.selectCapture(5, start + 6999ms, 5, 7, 4.9));
    assert(timing.selectCapture(6, start + 7s, 5, 7, 5.2));
    assert(timing.captureStep == 6 && timing.captureElapsedSeconds == 5.0);
    assert(timing.captureSourceSeconds == 5.2);
    assert(!timing.selectCapture(7, start + 8s, 5, 7, 6.0));
    QuestLiveTiming longer;
    longer.observeProjection(1, start + 2s);
    assert(!longer.selectCapture(2, start + 11999ms, 10, 30, 9.999));
    assert(longer.selectCapture(3, start + 12s, 10, 30, 10.0));
    assert(longer.captureElapsedSeconds == 10.0);
    assert(longer.elapsed(start + 32s) == 30.0);
    QuestLiveTiming late;
    late.observeProjection(1, start);
    assert(!late.selectCapture(2, start + 7s, 5, 7, 7.0));
}

// Contract: app/FrameStats.h — the frame-loop profiling instrument.
//
// Validates the percentile/average/max math with synthetic frame times so the
// exit-line report can be trusted, plus the edge cases (empty, negative dt,
// overflow bucket) that a live run cannot exercise deterministically.

#include <cmath>
#include <cstdio>
#include <limits>

#include "app/FrameStats.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool near(double a, double b, double eps = 1e-9) { return std::fabs(a - b) <= eps; }

bool checkEmpty() {
    mdojo::FrameStats s;
    if (s.frames() != 0) return fail("empty: frames != 0");
    if (!near(s.percentileMs(50.0), 0.0)) return fail("empty: p50 != 0");
    if (!near(s.averageMs(), 0.0)) return fail("empty: avg != 0");
    if (!near(s.maxMs(), 0.0)) return fail("empty: max != 0");
    return true;
}

bool checkNegativeIgnored() {
    mdojo::FrameStats s;
    s.addFrame(-0.001);
    if (s.frames() != 0) return fail("negative dt must be ignored");
    return true;
}

bool checkInvalidTimingIgnored() {
    mdojo::FrameStats s;
    s.addFrame(std::numeric_limits<double>::quiet_NaN());
    s.addFrame(std::numeric_limits<double>::infinity());
    s.addFrame(std::numeric_limits<double>::max()); // ms conversion overflows
    if (s.frames() != 0 || !near(s.averageMs(), 0.0) || !near(s.maxMs(), 0.0)) {
        return fail("non-finite or unrepresentable timing sample was accepted");
    }
    return true;
}

bool checkUniformFrames() {
    // 100 frames of exactly 16.6ms: every percentile lands in the same
    // bucket, whose upper edge is the smallest multiple of 0.25 above 16.6.
    mdojo::FrameStats s;
    for (int i = 0; i < 100; ++i) s.addFrame(0.0166);
    if (s.frames() != 100) return fail("uniform: frame count");
    const double bucketTop =
        std::ceil(16.6 / mdojo::FrameStats::kBucketMs) * mdojo::FrameStats::kBucketMs;
    if (!near(s.percentileMs(50.0), bucketTop)) return fail("uniform: p50 bucket");
    if (!near(s.percentileMs(99.0), bucketTop)) return fail("uniform: p99 bucket");
    if (!near(s.averageMs(), 16.6, 1e-6)) return fail("uniform: average");
    if (!near(s.maxMs(), 16.6, 1e-6)) return fail("uniform: max");
    return true;
}

bool checkPercentileSplit() {
    // 95 fast frames (4ms) + 5 slow frames (40ms): p50 must report the fast
    // bucket, p99 the slow bucket — the hitch must not hide in the median.
    mdojo::FrameStats s;
    for (int i = 0; i < 95; ++i) s.addFrame(0.004);
    for (int i = 0; i < 5; ++i) s.addFrame(0.040);
    if (s.percentileMs(50.0) > 5.0) return fail("split: p50 polluted by hitches");
    if (s.percentileMs(99.0) < 39.0) return fail("split: p99 missed the hitches");
    if (!near(s.maxMs(), 40.0, 1e-6)) return fail("split: max");
    return true;
}

bool checkOverflowBucket() {
    // A frame beyond the histogram range must still be reported exactly via
    // the max, and land the top percentile in the overflow bucket.
    mdojo::FrameStats s;
    for (int i = 0; i < 9; ++i) s.addFrame(0.002);
    s.addFrame(0.500);  // 500ms hitch, way past the 60ms histogram ceiling
    if (!near(s.maxMs(), 500.0, 1e-6)) return fail("overflow: max lost");
    if (!near(s.percentileMs(100.0), 500.0, 1e-6)) return fail("overflow: p100 != max");
    return true;
}

bool checkSubmittedPhaseStats() {
    mdojo::SubmittedFramePhaseStats stats;
    const mgfx::vk::FrameTimingSample unsampled{
        .sampled = false,
        .submitted = true,
        .recordSeconds = 0.010,
    };
    stats.observe(true, unsampled);
    if (stats.record().frames() != 0) {
        return fail("phase stats accepted unsampled evidence");
    }

    const mgfx::vk::FrameTimingSample skipped{
        .sampled = true,
        .submitted = false,
        .recordSeconds = 0.010,
    };
    stats.observe(false, skipped);
    if (stats.record().frames() != 0) {
        return fail("phase stats accepted a pre-submit outcome");
    }

    const mgfx::vk::FrameTimingSample submitted{
        .sampled = true,
        .submitted = true,
        .fenceWaitSeconds = 0.001,
        .acquireSeconds = 0.002,
        .prepareSeconds = 0.003,
        .recordSeconds = 0.004,
        .submitSeconds = 0.005,
        .presentSeconds = 0.006,
    };
    stats.observe(true, submitted);
    if (stats.fenceWait().frames() != 1 || !near(stats.record().averageMs(), 4.0) ||
        !near(stats.present().maxMs(), 6.0)) {
        return fail("phase stats did not preserve submitted cadence timings");
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok &= checkEmpty();
    ok &= checkNegativeIgnored();
    ok &= checkInvalidTimingIgnored();
    ok &= checkUniformFrames();
    ok &= checkPercentileSplit();
    ok &= checkOverflowBucket();
    ok &= checkSubmittedPhaseStats();
    if (!ok) return 1;
    std::printf("frame_stats_contract: OK\n");
    return 0;
}

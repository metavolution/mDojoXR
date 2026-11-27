#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>

#include "persistence/BinarySessionReader.h"
#include "tracking/CanonicalTrackingFrameBuilder.h"
#include "tracking/MockTrackingSource.h"
#include "tracking/ReplayTrackingSource.h"
#include "tracking/TrackingRecorder.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

float poseDistance(const mdojo::TrackingPose& a, const mdojo::TrackingPose& b) {
    const float dx = a.position[0] - b.position[0];
    const float dy = a.position[1] - b.position[1];
    const float dz = a.position[2] - b.position[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

}  // namespace

int main(int argc, char** argv) {
    constexpr std::uint64_t kFrameCount = 24;
    const std::filesystem::path outDir =
        argc > 1 ? std::filesystem::path(argv[1])
                 : std::filesystem::temp_directory_path() / "mdojo_mock_recording_smoke";
    std::filesystem::remove_all(outDir);
    std::filesystem::create_directories(outDir);

    mdojo::TrackingRecorder recorder;
    mdojo::CanonicalTrackingFrameBuilder frameBuilder;
    if (!recorder.begin(outDir.string())) {
        fail("recorder begin failed");
        return 1;
    }

    for (std::uint64_t i = 0; i < kFrameCount; ++i) {
        const double t = static_cast<double>(i) / 30.0;
        const mdojo::XRSample sample = mdojo::mockSaberSwingSample(t);
        const mdojo::TrackingFrame frame = frameBuilder.previewFrame(
            sample, t, mdojo::TrackingSourceKind::MockSaber);
        frameBuilder.acceptFrame();
        recorder.observe(frame);

        if (frame.frameIndex != i) {
            fail("capture returned non-contiguous frame index");
            return 1;
        }
        if (frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
            frame.rightControllerTracked != 1) {
            fail("capture did not preserve mock/right-tracked truth");
            return 1;
        }
    }

    if (!recorder.end()) {
        fail("recorder finalization failed");
        return 1;
    }
    const std::string path = recorder.completedFilePath();
    if (path.empty()) {
        fail("finalized recorder did not provide a session path");
        return 1;
    }

    if (recorder.framesWritten() != kFrameCount) {
        fail("recorder frame count mismatch");
        return 1;
    }

    const mdojo::BinarySessionReadResult decoded = mdojo::readBinarySessionFrames(path);
    if (!decoded.ok) {
        std::fprintf(stderr, "FAIL: production reader rejected fresh recording: %s\n",
                     decoded.error.c_str());
        return 1;
    }
    if (decoded.droppedTrailingChunk) {
        fail("production reader dropped data from finalized recording");
        return 1;
    }

    std::uint64_t seenFrames = 0;
    float rightHandPath = 0.0f;
    bool havePrevious = false;
    mdojo::TrackingPose previousRight{};

    for (const mdojo::TrackingFrame& frame : decoded.frames) {
        if (frame.frameIndex != seenFrames) {
            fail("decoded frame index is not contiguous");
            return 1;
        }
        if (frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber)) {
            fail("decoded frame lost mock source flag");
            return 1;
        }
        if (frame.rightControllerTracked != 1) {
            fail("decoded frame lost right-controller tracking flag");
            return 1;
        }
        if (havePrevious) {
            rightHandPath += poseDistance(previousRight, frame.rightControllerPose);
        }
        previousRight = frame.rightControllerPose;
        havePrevious = true;
        ++seenFrames;
    }

    if (seenFrames != kFrameCount) {
        fail("decoded frame count mismatch");
        return 1;
    }
    if (rightHandPath <= 0.10f) {
        fail("mock recording did not contain meaningful right-hand motion");
        return 1;
    }

    // The fresh writer output must also cross the real replay-source seam,
    // rather than only the lower-level binary reader.  Replay preserves raw
    // frame truth and merely establishes its own simulation-time domain.
    mdojo::ReplayTrackingSource replay;
    if (!replay.load(path)) {
        std::fprintf(stderr, "FAIL: replay source rejected fresh recording: %s\n",
                     replay.error().c_str());
        return 1;
    }
    if (replay.frameCount() != kFrameCount) {
        fail("replay source frame count mismatch");
        return 1;
    }
    for (std::uint64_t i = 0; i < kFrameCount; ++i) {
        const std::optional<mdojo::ReplayTrackingSource::ReplaySample> replayed =
            replay.nextSample(false);
        if (!replayed) {
            fail("replay source ended before the fresh recording did");
            return 1;
        }
        if (replayed->frame.frameIndex != i ||
            replayed->frame.sourceKind !=
                static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber) ||
            replayed->frame.rightControllerTracked != 1 ||
            std::fabs(replayed->frame.appTimeSeconds - static_cast<double>(i) / 30.0) >
                1.0e-12 ||
            std::fabs(replayed->simulationTimeSeconds - static_cast<double>(i) / 30.0) >
                1.0e-12) {
            fail("replay source changed fresh recorder truth or time origin");
            return 1;
        }
    }
    if (replay.nextSample(false) || !replay.exhausted()) {
        fail("finite replay fabricated a frame or did not mark EOF");
        return 1;
    }

    std::printf("%s\n", path.c_str());
    return 0;
}

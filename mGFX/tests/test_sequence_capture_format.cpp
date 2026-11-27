#include "../../3dEpiSculpTMorph/SculptureCapturePixels.h"
#include "../../3dEpiSculpTMorph/SculptureSequenceCapture.h"
#include "../../3dEpiSculpTMorph/SculptureSequenceRecorder.h"
#include "../../3dEpiSculpTMorph/SculptureSequenceDirectory.h"

#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <limits>
#include <vector>

namespace {
std::mutex sinkMutex;
std::vector<std::array<std::uint8_t, 4>> written;
std::vector<std::string> outputPaths;
}

extern "C" int stbi_write_png(const char* filename, int width, int height, int comp,
                              const void* pixels, int) {
    assert((width == 1 || width == 2 || width == 3) && height == 1 && comp == 4);
    if (width == 3) return 0;
    const auto* p = static_cast<const std::uint8_t*>(pixels);
    std::lock_guard lock(sinkMutex);
    written.push_back({p[0], p[1], p[2], p[3]});
    outputPaths.emplace_back(filename);
    return 1;
}

int main(int argc, char** argv) {
    assert(argc == 2);
    std::error_code error;
    const auto root = epi_sculpt::detail::createSequenceDirectory(argv[1], "directory-test", error);
    assert(!error && !root.empty());
    const auto first = epi_sculpt::detail::createSequenceDirectory(root, "same-name", error, 2);
    assert(!error && !first.empty());
    { std::ofstream out(first / "frame_000000.png"); out << "original"; }
    { std::ofstream out(first / "sequence_manifest.json"); out << "manifest"; }
    const auto second = epi_sculpt::detail::createSequenceDirectory(root, "same-name", error, 2);
    assert(!error && second != first);
    assert(epi_sculpt::detail::createSequenceDirectory(root, "same-name", error, 2).empty());
    assert(error == std::errc::file_exists);
    std::string contents;
    { std::ifstream in(first / "frame_000000.png"); in >> contents; }
    assert(contents == "original");
    { std::ifstream in(first / "sequence_manifest.json"); in >> contents; }
    assert(contents == "manifest");
    const auto blocker = root / "not-a-directory";
    { std::ofstream out(blocker); out << "unchanged"; }
    epi_sculpt::SequenceRecorderConfig badConfig;
    badConfig.baseDirectory = blocker.string();
    epi_sculpt::SculptureSequenceRecorder rejected(badConfig);
    assert(!rejected.startRecording() && !rejected.isRecording());
    assert(rejected.currentSequenceDirectory().empty());
    { std::ifstream in(blocker); in >> contents; }
    assert(contents == "unchanged");

    epi_sculpt::SequenceRecorderConfig config;
    config.baseDirectory = argv[1];
    config.writeManifest = false;
    epi_sculpt::SculptureSequenceRecorder recorder(config);
    assert(recorder.startRecording());
    const std::array<std::uint8_t, 4> rgba{250, 20, 7, 123};
    const std::array<std::uint8_t, 4> bgra{7, 20, 250, 123};
    unsigned calls = 0;
    auto record = [&](const auto& image, bool isBgra) {
        ++calls;
        return recorder.recordFrame(image.width, image.height, image.pixels, {}, isBgra);
    };
    for (auto format : {VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB,
                        VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB}) {
        const bool isBgra = format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB;
        assert(epi_sculpt::withSequenceCapturePixels({1, 1, format, isBgra ? bgra.data() : rgba.data()}, record));
    }
    for (const auto& invalid : {mgfx::vk::CaptureResult{1, 1, VK_FORMAT_UNDEFINED, rgba.data()},
                                mgfx::vk::CaptureResult{1, 1, VK_FORMAT_R8G8B8A8_UNORM, nullptr},
                                mgfx::vk::CaptureResult{0, 1, VK_FORMAT_R8G8B8A8_UNORM, rgba.data()},
                                mgfx::vk::CaptureResult{0xffffffffU, 2, VK_FORMAT_R8G8B8A8_UNORM, rgba.data()}}) {
        assert(!epi_sculpt::withSequenceCapturePixels(invalid, record));
    }
    assert(calls == 4);
    assert(recorder.stopRecording());
    assert(written.size() == 4);
    for (const auto& pixel : written) assert(pixel == rgba);
    const auto previous = std::filesystem::path(recorder.currentSequenceDirectory());
    { std::ofstream out(previous / "frame_000000.png"); out << "previous capture"; }
    assert(recorder.startRecording());
    assert(recorder.currentSequenceDirectory() != previous.string());
    assert(recorder.stats().activeDirectory == recorder.currentSequenceDirectory());
    assert(recorder.stopRecording());
    { std::ifstream in(previous / "frame_000000.png"); std::getline(in, contents); }
    assert(contents == "previous capture");

    epi_sculpt::SequenceRecorderConfig manifestConfig;
    manifestConfig.baseDirectory = (root / "manifest\"\\test").string();
    manifestConfig.targetFps = std::numeric_limits<float>::infinity();
    epi_sculpt::SculptureSequenceRecorder manifestRecorder(manifestConfig);
    assert(manifestRecorder.startRecording());
    epi_sculpt::SequenceFrameMetadata metadata;
    metadata.presetName = "quote\" slash\\ newline\n";
    metadata.customTag = "marker \"one\"\n\\";
    metadata.morph = std::numeric_limits<float>::quiet_NaN();
    metadata.cameraEye[1] = std::numeric_limits<float>::infinity();
    assert(manifestRecorder.recordFrame(1, 1, rgba.data(), metadata, false));
    const std::array<std::uint8_t, 12> expanded{250, 20, 7, 123, 250, 20, 7, 123, 250, 20, 7, 123};
    metadata.customTag = "wide";
    assert(manifestRecorder.recordFrame(2, 1, expanded.data(), metadata, false));
    metadata.customTag = "failed";
    assert(manifestRecorder.recordFrame(3, 1, expanded.data(), metadata, false));
    assert(manifestRecorder.stopRecording());
    assert(std::filesystem::exists(std::filesystem::path(manifestRecorder.currentSequenceDirectory()) / "sequence_manifest.json"));

    assert(manifestRecorder.startRecording());
    const auto failedDir = std::filesystem::path(manifestRecorder.currentSequenceDirectory());
    const auto protectedFile = root / "protected";
    { std::ofstream out(protectedFile); out << "preserved"; }
    std::filesystem::create_symlink(protectedFile, failedDir / "sequence_manifest.json");
    assert(!manifestRecorder.stopRecording());
    { std::ifstream in(protectedFile); in >> contents; }
    assert(contents == "preserved");

    auto longBase = root;
    for (int i = 0; i < 6; ++i) longBase /= std::string(90, static_cast<char>('a' + i));
    epi_sculpt::SequenceRecorderConfig longConfig;
    longConfig.baseDirectory = longBase.string();
    epi_sculpt::SculptureSequenceRecorder longRecorder(longConfig);
    assert(longRecorder.startRecording());
    assert(longRecorder.recordFrame(1, 1, rgba.data(), {}, false));
    assert(longRecorder.stopRecording());
    const auto expectedPath = (std::filesystem::path(longRecorder.currentSequenceDirectory()) / "frame_000000.png").string();
    assert(expectedPath.size() > 512);
    assert(outputPaths.back() == expectedPath);

    // Freeze the request before the live world changes, then deliver the
    // borrowed pixels. The second frame's explicit zero must remain zero.
    epi_sculpt::SequenceRecorderConfig frozenConfig;
    frozenConfig.baseDirectory = (root / "frozen-metadata").string();
    epi_sculpt::SculptureSequenceRecorder frozenRecorder(frozenConfig);
    assert(frozenRecorder.startRecording("request"));
    // Labels are fixture-supplied; native navigator assignment is a separate seam.
    epi_sculpt::SequenceFrameMetadata direct;
    direct.origin = epi_sculpt::SequenceMetadataOrigin::DirectCall;
    assert(frozenRecorder.recordFrame(1, 1, rgba.data(), direct, false));
    epi_sculpt::SequenceFrameMetadata live;
    live.presetName = "before";
    live.origin = epi_sculpt::SequenceMetadataOrigin::CaptureRequest;
    live.timestampSeconds = 0.0f;
    live.timestampExplicit = true;
    live.morph = 0.25f;
    live.cameraEye[0] = 2.0f;
    epi_sculpt::SequenceCaptureRequest request{frozenRecorder.captureSession(), live};
    live.presetName = "after";
    live.timestampSeconds = 7.0f;
    live.morph = 0.75f;
    live.cameraEye[0] = 9.0f;
    live.origin = epi_sculpt::SequenceMetadataOrigin::DirectCall;
    unsigned deliveries = 0;
    auto deliver = [&](std::uint64_t session, std::uint32_t w, std::uint32_t h, const std::uint8_t* p,
                       const epi_sculpt::SequenceFrameMetadata& frozen, bool isBgra) {
        ++deliveries;
        return frozenRecorder.recordFrameForSession(session, w, h, p, frozen, isBgra);
    };
    mgfx::vk::CaptureResult image{1, 1, VK_FORMAT_R8G8B8A8_UNORM, rgba.data()};
    assert(epi_sculpt::deliverSequenceCapture(frozenRecorder, request, image, deliver));
    epi_sculpt::SequenceFrameMetadata unknown;
    assert(frozenRecorder.recordFrame(1, 1, rgba.data(), unknown, false));
    unknown.origin = static_cast<epi_sculpt::SequenceMetadataOrigin>(255);
    assert(frozenRecorder.recordFrame(1, 1, rgba.data(), unknown, false));
    assert(frozenRecorder.stopRecording());
    assert(!epi_sculpt::deliverSequenceCapture(frozenRecorder, request, image, deliver));
    assert(frozenRecorder.startRecording("next"));
    assert(!epi_sculpt::deliverSequenceCapture(frozenRecorder, request, image, deliver));
    assert(deliveries == 1);
    assert(frozenRecorder.stopRecording());

    // The early delivery check succeeds for A, but the callback can be delayed
    // until B is active. Queue admission must still use A's frozen identity.
    epi_sculpt::SequenceRecorderConfig interleavedConfig;
    interleavedConfig.baseDirectory = (root / "session-interleaving").string();
    epi_sculpt::SculptureSequenceRecorder interleaved(interleavedConfig);
    assert(interleaved.startRecording("a"));
    epi_sculpt::SequenceFrameMetadata oldMetadata;
    oldMetadata.presetName = "old-session-a";
    const epi_sculpt::SequenceCaptureRequest oldRequest{interleaved.captureSession(), oldMetadata};
    unsigned entered = 0;
    auto transitionBeforeAdmission = [&](std::uint64_t session, std::uint32_t w,
                                         std::uint32_t h, const std::uint8_t* pixels,
                                         const epi_sculpt::SequenceFrameMetadata& frozen,
                                         bool isBgra) {
        ++entered;
        assert(session == oldRequest.session);
        assert(interleaved.stopRecording());
        assert(interleaved.startRecording("b"));
        assert(interleaved.captureSession() != session);
        const auto before = interleaved.stats();
        const bool accepted = interleaved.recordFrameForSession(session, w, h, pixels, frozen, isBgra);
        const auto after = interleaved.stats();
        assert(!accepted);
        assert(after.queuedFrameCount == before.queuedFrameCount);
        assert(after.recordedFrameCount == before.recordedFrameCount);
        assert(after.droppedFrameCount == before.droppedFrameCount);
        assert(after.metadataBudgetDroppedFrameCount == before.metadataBudgetDroppedFrameCount);
        assert(after.bufferedPixelBytes == before.bufferedPixelBytes);
        assert(after.sessionMetadataBytes == before.sessionMetadataBytes);
        return accepted;
    };
    assert(!epi_sculpt::deliverSequenceCapture(interleaved, oldRequest, image, transitionBeforeAdmission));
    assert(entered == 1);

    epi_sculpt::SequenceFrameMetadata newMetadata;
    newMetadata.presetName = "current-session-b";
    const epi_sculpt::SequenceCaptureRequest newRequest{interleaved.captureSession(), newMetadata};
    auto recordCurrent = [&](std::uint64_t session, std::uint32_t w, std::uint32_t h,
                             const std::uint8_t* pixels,
                             const epi_sculpt::SequenceFrameMetadata& frozen, bool isBgra) {
        return interleaved.recordFrameForSession(session, w, h, pixels, frozen, isBgra);
    };
    assert(epi_sculpt::deliverSequenceCapture(interleaved, newRequest, image, recordCurrent));
    assert(interleaved.stopRecording());
}

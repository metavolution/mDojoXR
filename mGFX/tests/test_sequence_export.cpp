#include "../../3dEpiSculpTMorph/SculptureSequenceRecorder.h"
#include <array>
#ifdef NDEBUG
#undef NDEBUG
#endif
#include <cassert>
#include <fstream>
#include <cstdlib>

extern "C" int stbi_write_png(const char* path, int width, int, int, const void*, int) {
    if (width == 2) return 0;
    std::ofstream file(path);
    file << "controlled image";
    return file.good() ? 1 : 0;
}

int main(int argc, char** argv) {
    assert(argc == 2 || argc == 3);
    epi_sculpt::SequenceRecorderConfig config;
    config.baseDirectory = argv[1];
    config.sequencePrefix = "seq '$(touch MARKER)'";
    config.targetFps = argc == 3 ? std::strtof(argv[2], nullptr) : 10.0f;
    epi_sculpt::SculptureSequenceRecorder recorder(config);
    std::array<unsigned char, 8> pixels{};
    assert(recorder.startRecording("gapped"));
    assert(recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.recordFrame(2, 1, pixels.data()));
    assert(recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.stopRecording());
    assert(recorder.startRecording("contiguous"));
    assert(recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.stopRecording());
    assert(recorder.startRecording("trailing"));
    assert(recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.recordFrame(2, 1, pixels.data()));
    assert(recorder.recordFrame(2, 1, pixels.data()));
    assert(recorder.stopRecording());
    assert(recorder.startRecording("leading"));
    assert(recorder.recordFrame(2, 1, pixels.data()));
    assert(recorder.recordFrame(1, 1, pixels.data()));
    assert(recorder.recordFrame(2, 1, pixels.data()));
    assert(recorder.stopRecording());
    assert(recorder.startRecording("allfailed"));
    assert(recorder.recordFrame(2, 1, pixels.data()));
    assert(recorder.stopRecording());
    if (argc == 3) {
        assert(recorder.startRecording("long"));
        for (int i = 0; i < 90; ++i)
            assert(recorder.recordFrame(1, 1, pixels.data()));
        assert(recorder.stopRecording());
    }
    assert(recorder.startRecording("empty"));
    assert(recorder.stopRecording());
    if (argc == 2) {
        // Changing the next-session preference cannot reinterpret frames that
        // were already recorded under this session's nominal clock.
        assert(recorder.startRecording("stable"));
        assert(recorder.recordFrame(1, 1, pixels.data()));
        recorder.setTargetFps(20.0f);
        assert(recorder.targetFps() == 20.0f);
        assert(recorder.stats().targetFps == 10.0f);
        assert(recorder.formatHudIndicator().find("10.0 fps") != std::string::npos);
        assert(recorder.recordFrame(1, 1, pixels.data()));
        assert(recorder.stopRecording());
        assert(recorder.stats().targetFps == 10.0f);
        assert(recorder.startRecording("next"));
        assert(recorder.stats().targetFps == 20.0f);
        assert(recorder.recordFrame(1, 1, pixels.data()));
        assert(recorder.recordFrame(1, 1, pixels.data()));
        assert(recorder.stopRecording());
    }
    config.maxBufferedPixelBytes = 4;
    epi_sculpt::SculptureSequenceRecorder limited(config);
    assert(limited.startRecording("rejected"));
    assert(limited.recordFrame(1, 1, pixels.data()));
    assert(!limited.recordFrame(2, 1, pixels.data()));
    assert(limited.stopRecording());
}

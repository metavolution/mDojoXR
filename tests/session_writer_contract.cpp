#include <cstdint>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "persistence/BinarySessionWriter.h"

namespace {

struct ParsedChunk {
    mdojo::SessionChunkHeader header{};
    mdojo::SessionChunkFooter footer{};
    std::vector<mdojo::TrackingFrame> frames;
};

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

template <typename T>
bool readPod(std::ifstream& in, T& out) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&out), sizeof(T)));
}

mdojo::TrackingFrame makeFrame(std::uint64_t idx) {
    mdojo::TrackingFrame f;
    f.frameIndex = idx;
    f.appTimeSeconds = static_cast<double>(idx) / 90.0;
    f.sourceTimestampNs = static_cast<std::int64_t>(1'000'000 + idx * 11'111'111);
    f.headsetTracked = 1;
    f.rightControllerTracked = 1;
    f.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    f.headsetPose.position[1] = 1.70f;
    f.rightControllerPose.position[0] = 0.1f * static_cast<float>(idx);
    f.rightControllerPose.position[1] = 1.25f;
    f.rightControllerPose.position[2] = -0.5f;
    f.rightControllerPose.orientation[3] = 1.0f;
    f.rightController.trigger = 0.25f * static_cast<float>(idx);
    return f;
}

bool parseSession(const std::string& path,
                  mdojo::SessionFileHeader& header,
                  std::vector<ParsedChunk>& chunks) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return fail("could not open generated session");

    if (!readPod(in, header)) return fail("could not read session header");
    if (std::memcmp(header.magic, "MDOJOXR1", 8) != 0) return fail("bad header magic");
    if (header.version != mdojo::kTrackingFileVersion) return fail("bad file version");
    if (header.frameSize != sizeof(mdojo::TrackingFrame)) return fail("bad frame size");
    if (header.endianProbe != mdojo::kTrackingEndianProbe) return fail("bad endian probe");

    while (in.peek() != std::ifstream::traits_type::eof()) {
        ParsedChunk chunk;
        if (!readPod(in, chunk.header)) return fail("truncated chunk header");
        if (std::memcmp(chunk.header.chunkMagic, "CHNK", 4) != 0) return fail("bad chunk magic");

        chunk.frames.resize(chunk.header.frameCount);
        const auto payloadBytes =
            static_cast<std::streamsize>(chunk.frames.size() * sizeof(mdojo::TrackingFrame));
        if (!in.read(reinterpret_cast<char*>(chunk.frames.data()), payloadBytes)) {
            return fail("truncated chunk payload");
        }
        if (!readPod(in, chunk.footer)) return fail("truncated chunk footer");
        if (std::memcmp(chunk.footer.chunkEndMagic, "CHND", 4) != 0) return fail("bad footer magic");
        if (chunk.footer.chunkCrc32 != chunk.header.crc32) return fail("footer CRC mismatch");

        const std::uint32_t actualCrc =
            mdojo::BinarySessionWriter::crc32(chunk.frames.data(),
                                              chunk.frames.size() * sizeof(mdojo::TrackingFrame));
        if (actualCrc != chunk.header.crc32) return fail("payload CRC mismatch");
        chunks.push_back(std::move(chunk));
    }
    return true;
}

bool checkCollisionDoesNotOverwrite(const std::filesystem::path& outDir,
                                    mdojo::BinarySessionWriter::Config cfg) {
    constexpr std::uint64_t kSessionId = 4242;
    const std::filesystem::path occupied = outDir / "session_4242.mdojoxr";
    {
        std::ofstream sentinel(occupied, std::ios::binary);
        sentinel << "preserve-existing-session";
        if (!sentinel) return fail("could not create collision sentinel");
    }

    cfg.sessionIdOverride = kSessionId;
    cfg.maxFramesPerChunk = 8;
    mdojo::BinarySessionWriter writer;
    if (!writer.beginSession(cfg)) return fail("collision-safe writer did not start");
    const std::string collisionSafePath = writer.filePath();
    if (collisionSafePath == occupied.string()) return fail("writer reused occupied session path");
    if (collisionSafePath.find("session_4242_1.mdojoxr") == std::string::npos) {
        return fail("writer did not use deterministic collision suffix");
    }
    if (!writer.pushFrame(makeFrame(9)) || !writer.endSession()) {
        return fail("collision-safe writer did not finish");
    }

    std::ifstream preserved(occupied, std::ios::binary);
    std::string original((std::istreambuf_iterator<char>(preserved)), {});
    if (original != "preserve-existing-session") return fail("occupied session was overwritten");

    mdojo::SessionFileHeader header{};
    std::vector<ParsedChunk> chunks;
    if (!parseSession(collisionSafePath, header, chunks)) return false;
    if (chunks.size() != 1 || chunks.front().frames.size() != 1 ||
        chunks.front().frames.front().frameIndex != 9) {
        return fail("collision-safe session payload mismatch");
    }
    return true;
}

bool checkEmptySessionIsDiscarded(mdojo::BinarySessionWriter::Config cfg) {
    cfg.sessionIdOverride = 4343;
    mdojo::BinarySessionWriter writer;
    if (!writer.beginSession(cfg)) return fail("empty-session writer did not start");
    const std::string path = writer.filePath();
    if (path.empty() || !std::filesystem::exists(path)) {
        return fail("empty-session file was not created before finalization");
    }
    if (writer.endSession()) return fail("empty session reported success");
    if (!writer.failed()) return fail("empty session did not enter failed state");
    if (!writer.filePath().empty()) return fail("empty session retained a completed path");
    if (std::filesystem::exists(path)) return fail("empty session artifact was not removed");
    return true;
}

bool checkInvalidBufferedFrameIsDiscarded(mdojo::BinarySessionWriter::Config cfg) {
    cfg.sessionIdOverride = 4444;
    cfg.maxFramesPerChunk = 8;
    mdojo::BinarySessionWriter writer;
    if (!writer.beginSession(cfg)) return fail("invalid-frame writer did not start");
    const std::string path = writer.filePath();
    if (!writer.pushFrame(makeFrame(0))) return fail("valid prefix frame was rejected");

    mdojo::TrackingFrame invalid = makeFrame(1);
    invalid.appTimeSeconds = std::numeric_limits<double>::quiet_NaN();
    if (writer.pushFrame(invalid)) return fail("non-finite recording frame was accepted");
    if (!writer.failed() || writer.isActive()) {
        return fail("invalid frame did not stop the recording");
    }
    if (!writer.filePath().empty()) return fail("invalid buffered recording retained a path");
    if (std::filesystem::exists(path)) return fail("invalid buffered artifact was not removed");
    return true;
}

bool checkInvalidSourceKindIsDiscarded(mdojo::BinarySessionWriter::Config cfg) {
    cfg.sessionIdOverride = 5555;
    mdojo::BinarySessionWriter writer;
    if (!writer.beginSession(cfg)) return fail("invalid-source writer did not start");
    const std::string path = writer.filePath();

    mdojo::TrackingFrame invalid = makeFrame(0);
    invalid.sourceKind = 255;
    if (writer.pushFrame(invalid)) return fail("unknown source kind was accepted");
    if (!writer.failed() || writer.isActive()) {
        return fail("unknown source kind did not stop the recording");
    }
    if (std::filesystem::exists(path)) return fail("invalid source recording artifact was not removed");
    return true;
}

bool checkInvalidConfigUsesBoundedBatch(const std::filesystem::path& outDir) {
    mdojo::BinarySessionWriter::Config cfg;
    cfg.outputDirectory = outDir.string();
    cfg.sessionIdOverride = 6666;
    cfg.chunkIntervalSec = -1.0;       // must not force a flush every frame
    cfg.maxFramesPerChunk = 0;         // must not become an always-true rollover

    mdojo::BinarySessionWriter writer;
    if (!writer.beginSession(cfg)) return fail("invalid-config writer did not start");
    for (std::uint64_t i = 0; i < 3; ++i) {
        if (!writer.pushFrame(makeFrame(i))) return fail("invalid-config frame was rejected");
    }
    const std::string path = writer.filePath();
    if (!writer.endSession()) return fail("invalid-config writer did not finish");
    if (writer.chunksWritten() != 1) {
        return fail("invalid config caused per-frame chunk flushing instead of fallback batching");
    }

    mdojo::SessionFileHeader header{};
    std::vector<ParsedChunk> chunks;
    if (!parseSession(path, header, chunks)) return false;
    if (chunks.size() != 1 || chunks.front().frames.size() != 3) {
        return fail("invalid-config fallback session had the wrong chunk shape");
    }
    return true;
}

bool checkOversizedFrameCapIsBounded(const std::filesystem::path& outDir) {
    mdojo::BinarySessionWriter::Config cfg;
    cfg.outputDirectory = outDir.string();
    cfg.sessionIdOverride = 7777;
    cfg.chunkIntervalSec = 1000.0;
    cfg.maxFramesPerChunk = std::numeric_limits<std::uint32_t>::max();

    mdojo::BinarySessionWriter writer;
    if (!writer.beginSession(cfg)) return fail("oversized-cap writer did not start");
    for (std::uint64_t i = 0; i <= mdojo::BinarySessionWriter::kMaxFramesPerChunk; ++i) {
        if (!writer.pushFrame(makeFrame(i))) return fail("oversized-cap frame was rejected");
    }
    const std::string path = writer.filePath();
    if (!writer.endSession()) return fail("oversized-cap writer did not finish");
    if (writer.chunksWritten() != 2) return fail("oversized cap was not bounded at the safe chunk limit");

    mdojo::SessionFileHeader header{};
    std::vector<ParsedChunk> chunks;
    if (!parseSession(path, header, chunks)) return false;
    if (chunks.size() != 2 ||
        chunks[0].frames.size() != mdojo::BinarySessionWriter::kMaxFramesPerChunk ||
        chunks[1].frames.size() != 1) {
        return fail("bounded oversized-cap session had the wrong chunk shape");
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    const std::filesystem::path outDir =
        argc > 1 ? std::filesystem::path(argv[1])
                 : std::filesystem::temp_directory_path() / "mdojo_session_writer_contract";
    std::filesystem::remove_all(outDir);
    std::filesystem::create_directories(outDir);

    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config cfg;
    cfg.outputDirectory = outDir.string();
    cfg.chunkIntervalSec = 1000.0;
    cfg.maxFramesPerChunk = 2;

    if (!writer.beginSession(cfg)) {
        fail("beginSession failed");
        return 1;
    }
    for (std::uint64_t i = 0; i < 3; ++i) {
        if (!writer.pushFrame(makeFrame(i))) {
            fail("pushFrame failed");
            return 1;
        }
    }
    const std::string path = writer.filePath();
    writer.endSession();

    if (writer.framesWritten() != 3) {
        fail("writer frame count mismatch");
        return 1;
    }
    if (writer.chunksWritten() != 2) {
        fail("writer chunk count mismatch");
        return 1;
    }

    mdojo::SessionFileHeader header{};
    std::vector<ParsedChunk> chunks;
    if (!parseSession(path, header, chunks)) return 1;
    if (chunks.size() != 2) {
        fail("parsed chunk count mismatch");
        return 1;
    }
    if (chunks[0].frames.size() != 2 || chunks[1].frames.size() != 1) {
        fail("chunk rollover shape mismatch");
        return 1;
    }
    if (chunks[0].frames[0].frameIndex != 0 || chunks[1].frames[0].frameIndex != 2) {
        fail("frame order mismatch");
        return 1;
    }
    if (chunks[0].header.timestampFirstNs != chunks[0].frames.front().sourceTimestampNs ||
        chunks[0].header.timestampLastNs != chunks[0].frames.back().sourceTimestampNs ||
        chunks[1].header.timestampFirstNs != chunks[1].frames.front().sourceTimestampNs ||
        chunks[1].header.timestampLastNs != chunks[1].frames.back().sourceTimestampNs) {
        fail("chunk source-time provenance mismatch");
        return 1;
    }
    if (!checkCollisionDoesNotOverwrite(outDir, cfg)) return 1;
    if (!checkEmptySessionIsDiscarded(cfg)) return 1;
    if (!checkInvalidBufferedFrameIsDiscarded(cfg)) return 1;
    if (!checkInvalidSourceKindIsDiscarded(cfg)) return 1;
    if (!checkInvalidConfigUsesBoundedBatch(outDir)) return 1;
    if (!checkOversizedFrameCapIsBounded(outDir)) return 1;

    std::printf("%s\n", path.c_str());
    return 0;
}

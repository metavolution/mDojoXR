#pragma once

// Chunked binary session file for TrackingFrame streams.
//
// Format discipline mined from MeTaDoJoXR's proven `.dojoxr` writer
// (magic + version + frameSize + endian probe header; CRC-guarded CHNK
// chunks with CHND footers), reduced to a synchronous single-thread stream:
// current v3 is 90 Hz × 168 B ≈ 15.1 KB/s and does not need a writer thread.
// v1/v2 recordings (152-/160-byte prefixes) remain reader-compatible.
//
// Layout:
//   FileHeader                       (56 B, "MDOJOXR1")
//   repeat: ChunkHeader "CHNK" (40 B) + frames raw + ChunkFooter "CHND" (8 B)
//
// A reader that sees a truncated trailing chunk (crash mid-write) drops it
// and keeps every CRC-verified chunk before it.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "tracking/TrackingFrame.h"

namespace mdojo {

constexpr uint32_t kTrackingFileVersionV1 = 1;
constexpr uint32_t kTrackingFileVersionV2 = 2;
constexpr uint32_t kTrackingFileVersion = 3;
constexpr uint32_t kTrackingEndianProbe = 0x01020304u;

[[nodiscard]] constexpr bool supportedTrackingFrameLayout(
    uint32_t version, uint32_t frameSize) noexcept {
    if (version == kTrackingFileVersionV1) {
        return frameSize == kTrackingFrameV1Size;
    }
    if (version == kTrackingFileVersionV2) {
        return frameSize == kTrackingFrameV2Size;
    }
    if (version == kTrackingFileVersion) {
        return frameSize == sizeof(TrackingFrame);
    }
    return false;
}

struct SessionFileHeader {
    char     magic[8];       // "MDOJOXR1"
    uint32_t version;
    uint32_t _pad;
    uint64_t sessionId;      // epoch milliseconds
    uint32_t frameSize;      // persisted frame bytes for this version
    uint32_t endianProbe;    // kTrackingEndianProbe
    char     reserved[24];
};
static_assert(sizeof(SessionFileHeader) == 56, "header must stay 56 bytes");

struct SessionChunkHeader {
    char     chunkMagic[4];  // "CHNK"
    uint32_t frameCount;
    int64_t  timestampFirstNs;
    int64_t  timestampLastNs;
    uint32_t crc32;          // over the raw frame bytes
    uint32_t _reserved[3];
};
static_assert(sizeof(SessionChunkHeader) == 40, "chunk header must stay 40 bytes");

struct SessionChunkFooter {
    char     chunkEndMagic[4];  // "CHND"
    uint32_t chunkCrc32;        // matches header crc32
};
static_assert(sizeof(SessionChunkFooter) == 8, "chunk footer must stay 8 bytes");

class BinarySessionWriter {
public:
    // Recorder buffering is part of the frame hot path. Keep the default
    // useful for normal sessions, and bound externally supplied values so one
    // malformed option can neither reserve an unbounded heap block nor turn a
    // short capture into per-frame disk I/O.
    static constexpr double   kDefaultChunkIntervalSec = 2.0;
    static constexpr uint32_t kDefaultMaxFramesPerChunk = 512;
    static constexpr uint32_t kMaxFramesPerChunk = 2'048;

    struct Config {
        std::string outputDirectory  = "sessions";
        double      chunkIntervalSec = kDefaultChunkIntervalSec;
        uint32_t    maxFramesPerChunk = kDefaultMaxFramesPerChunk;
        // Zero uses the wall clock. A non-zero value is useful for reproducible
        // tools/tests; filename collision handling still guarantees no overwrite.
        uint64_t    sessionIdOverride = 0;
    };

    BinarySessionWriter() = default;
    ~BinarySessionWriter();

    BinarySessionWriter(const BinarySessionWriter&) = delete;
    BinarySessionWriter& operator=(const BinarySessionWriter&) = delete;

    // Exclusively creates session_<id>[ _N].mdojoxr and writes the file header.
    bool beginSession(const Config& config);

    // Buffer one frame; flushes a chunk when the count/interval rolls over.
    bool pushFrame(const TrackingFrame& frame);

    // Flush the remaining frames, fsync, close. Safe to call twice; false
    // means this recording cannot be advertised as a complete session.
    bool endSession();

    bool isActive() const { return m_file != nullptr; }
    bool failed() const { return m_failed; }
    const std::string& filePath() const { return m_filePath; }
    uint64_t sessionId() const { return m_sessionId; }
    uint64_t framesWritten() const { return m_framesWritten; }
    uint32_t chunksWritten() const { return m_chunksWritten; }

    static uint32_t crc32(const void* data, size_t bytes);

private:
    bool flushChunk();

    Config m_config;
    std::FILE* m_file = nullptr;
    std::string m_filePath;
    uint64_t m_sessionId = 0;
    std::vector<TrackingFrame> m_pending;
    double m_lastFlushAppTime = 0.0;
    uint64_t m_framesWritten = 0;
    uint32_t m_chunksWritten = 0;
    bool m_failed = false;
    TrackingFrame m_lastAcceptedFrame{};
    uint64_t m_acceptedFrameCount = 0;
    bool m_hasAcceptedFrame = false;
};

}  // namespace mdojo

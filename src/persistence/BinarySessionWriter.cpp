#include "persistence/BinarySessionWriter.h"

#include <array>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <new>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

#include "tracking/TrackingFrameValidation.h"

namespace mdojo {

namespace {

std::array<uint32_t, 256> makeCrcTable() {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        table[i] = c;
    }
    return table;
}

// An epoch-millisecond ID is readable and useful for ordering, but is not a
// uniqueness proof: two short test or capture runs can begin in the same tick.
// Exclusive creation makes the filesystem the final authority and appends a
// stable suffix only when needed, without adding work to the frame hot path.
std::FILE* openUniqueSessionFile(const std::string& outputDirectory,
                                 uint64_t sessionId, std::string& pathOut) {
    constexpr uint32_t kMaxCollisionSuffix = 10'000;
    const std::filesystem::path directory(outputDirectory);
    for (uint32_t suffix = 0; suffix <= kMaxCollisionSuffix; ++suffix) {
        std::string filename = "session_" + std::to_string(sessionId);
        if (suffix > 0) filename += "_" + std::to_string(suffix);
        filename += ".mdojoxr";
        const std::filesystem::path candidate = directory / filename;
        // Finish allocating path work before acquiring a descriptor. Once
        // fdopen succeeds, publication must not throw before m_file owns it.
        std::string candidatePath = candidate.string();

        // Bind inheritance policy at acquisition. POSIX closes this descriptor
        // on exec; Windows excludes it from inherited CRT handles. fdopen below
        // adopts the same descriptor, retaining that policy without a race-prone
        // second configuration call after the file has already been opened.
#ifdef _WIN32
        const int fd = _open(candidatePath.c_str(),
                             _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT,
                             _S_IREAD | _S_IWRITE);
#else
        const int fd = open(candidate.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
#endif
        if (fd < 0) {
            if (errno == EEXIST) continue;
            return nullptr;
        }

#ifdef _WIN32
        std::FILE* file = _fdopen(fd, "wb");
#else
        std::FILE* file = fdopen(fd, "wb");
#endif
        if (file == nullptr) {
#ifdef _WIN32
            _close(fd);
#else
            close(fd);
#endif
            std::error_code ec;
            std::filesystem::remove(candidate, ec);
            return nullptr;
        }

        pathOut.swap(candidatePath);
        return file;
    }
    return nullptr;
}

}  // namespace

uint32_t BinarySessionWriter::crc32(const void* data, size_t bytes) {
    static const std::array<uint32_t, 256> kTable = makeCrcTable();
    uint32_t c = 0xFFFFFFFFu;
    const auto* p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < bytes; ++i) {
        c = kTable[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

BinarySessionWriter::~BinarySessionWriter() { endSession(); }

bool BinarySessionWriter::beginSession(const Config& config) {
    if (m_file) return false;
    m_config = config;
    // Normalise once at the ownership boundary, never per frame. Positive
    // intervals retain their caller-selected latency policy; only malformed
    // values fall back. The frame cap additionally bounds vector capacity and
    // guarantees count rollover eventually wins even when an interval is huge.
    if (!std::isfinite(m_config.chunkIntervalSec) || m_config.chunkIntervalSec <= 0.0) {
        std::fprintf(stderr,
                     "[mdojoxr::rec] invalid chunk interval; using %.1fs\n",
                     kDefaultChunkIntervalSec);
        m_config.chunkIntervalSec = kDefaultChunkIntervalSec;
    }
    if (m_config.maxFramesPerChunk == 0) {
        std::fprintf(stderr,
                     "[mdojoxr::rec] invalid chunk frame cap; using %u\n",
                     kDefaultMaxFramesPerChunk);
        m_config.maxFramesPerChunk = kDefaultMaxFramesPerChunk;
    } else if (m_config.maxFramesPerChunk > kMaxFramesPerChunk) {
        std::fprintf(stderr,
                     "[mdojoxr::rec] chunk frame cap %u exceeds safe limit; using %u\n",
                     m_config.maxFramesPerChunk, kMaxFramesPerChunk);
        m_config.maxFramesPerChunk = kMaxFramesPerChunk;
    }
    m_filePath.clear();
    m_sessionId = 0;
    m_pending.clear();
    m_framesWritten = 0;
    m_chunksWritten = 0;
    m_lastFlushAppTime = 0.0;
    m_failed = false;
    m_acceptedFrameCount = 0;
    m_hasAcceptedFrame = false;

    // Prepare bounded memory before mutating the session filesystem. A failed
    // allocation must not leave a flushed header that needs deletion under
    // the same memory pressure. No file/path identity has been published yet.
    try {
        m_pending.reserve(m_config.maxFramesPerChunk);
    } catch (const std::bad_alloc&) {
        m_failed = true;
        std::fprintf(stderr, "[mdojoxr::rec] cannot reserve chunk buffer\n");
        return false;
    }

    std::error_code ec;
    std::filesystem::create_directories(m_config.outputDirectory, ec);
    if (ec) {
        std::fprintf(stderr, "[mdojoxr::rec] cannot create session directory %s\n",
                     m_config.outputDirectory.c_str());
        m_failed = true;
        return false;
    }

    const uint64_t sessionId = m_config.sessionIdOverride != 0
        ? m_config.sessionIdOverride
        : static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::system_clock::now().time_since_epoch()).count());

    m_file = openUniqueSessionFile(m_config.outputDirectory, sessionId, m_filePath);
    if (!m_file) {
        std::fprintf(stderr, "[mdojoxr::rec] cannot create unique session file in %s\n",
                     m_config.outputDirectory.c_str());
        m_filePath.clear();
        m_failed = true;
        return false;
    }

    const auto rejectStartup = [this]() noexcept {
        // Failure/resource truth must survive even an allocation while
        // constructing the filesystem path for optional artifact deletion.
        m_failed = true;
        std::fclose(m_file);
        m_file = nullptr;
        try {
            std::error_code cleanupError;
            std::filesystem::remove(m_filePath, cleanupError);
        } catch (...) {
            // The primary startup rejection remains authoritative.
        }
        m_filePath.clear();
        return false;
    };

    SessionFileHeader header{};
    std::memcpy(header.magic, "MDOJOXR1", 8);
    header.version     = kTrackingFileVersion;
    header.sessionId   = sessionId;
    header.frameSize   = sizeof(TrackingFrame);
    header.endianProbe = kTrackingEndianProbe;
    if (std::fwrite(&header, sizeof(header), 1, m_file) != 1) {
        return rejectStartup();
    }
    if (std::fflush(m_file) != 0) {
        std::fprintf(stderr, "[mdojoxr::rec] session header flush failed\n");
        return rejectStartup();
    }

    // This is the durable identity in the already-written file header. It is
    // exposed only after that header is safely flushed, never synthesized by
    // a downstream sidecar writer.
    m_sessionId = sessionId;

    std::printf("[mdojoxr::rec] recording to %s\n", m_filePath.c_str());
    return true;
}

bool BinarySessionWriter::pushFrame(const TrackingFrame& frame) {
    if (!m_file) return false;

    const TrackingFrame* previous = m_hasAcceptedFrame ? &m_lastAcceptedFrame : nullptr;
    const TrackingFrameValidationIssue validationIssue =
        trackingFrameValidationIssue(frame, previous);
    if (validationIssue != TrackingFrameValidationIssue::None) {
        // Commit failure and release the file before diagnostic/path work.
        // Even error-code filesystem cleanup can allocate while converting a path.
        m_failed = true;
        std::fclose(m_file);
        m_file = nullptr;
        std::fprintf(stderr,
                     "[mdojoxr::rec] rejected invalid tracking frame: %s at recording frame %llu\n",
                     trackingFrameValidationIssueName(validationIssue),
                     static_cast<unsigned long long>(m_acceptedFrameCount));
        // Keep already-flushed chunks recoverable after a late bad sample,
        // but never leave a header-only/buffer-only artifact that replay
        // cannot open. The failed recording remains ineligible for sidecars.
        if (m_framesWritten == 0) {
            std::error_code ec;
            std::filesystem::remove(m_filePath, ec);
            m_filePath.clear();
        }
        return false;
    }

    m_lastAcceptedFrame = frame;
    ++m_acceptedFrameCount;
    m_hasAcceptedFrame = true;
    m_pending.push_back(frame);

    const bool countRollover = m_pending.size() >= m_config.maxFramesPerChunk;
    const bool timeRollover  =
        (frame.appTimeSeconds - m_lastFlushAppTime) >= m_config.chunkIntervalSec;
    if (countRollover || timeRollover) {
        m_lastFlushAppTime = frame.appTimeSeconds;
        return flushChunk();
    }
    return true;
}

bool BinarySessionWriter::flushChunk() {
    if (!m_file || m_pending.empty()) return true;

    const size_t bytes = m_pending.size() * sizeof(TrackingFrame);
    const uint32_t crc = crc32(m_pending.data(), bytes);

    SessionChunkHeader ch{};
    std::memcpy(ch.chunkMagic, "CHNK", 4);
    ch.frameCount       = static_cast<uint32_t>(m_pending.size());
    ch.timestampFirstNs = m_pending.front().sourceTimestampNs;
    ch.timestampLastNs  = m_pending.back().sourceTimestampNs;
    ch.crc32            = crc;

    SessionChunkFooter cf{};
    std::memcpy(cf.chunkEndMagic, "CHND", 4);
    cf.chunkCrc32 = crc;

    const bool ok =
        std::fwrite(&ch, sizeof(ch), 1, m_file) == 1 &&
        std::fwrite(m_pending.data(), sizeof(TrackingFrame), m_pending.size(), m_file)
            == m_pending.size() &&
        std::fwrite(&cf, sizeof(cf), 1, m_file) == 1;

    if (!ok) {
        std::fprintf(stderr, "[mdojoxr::rec] chunk write failed (disk full?)\n");
        std::fclose(m_file);
        m_file = nullptr;
        m_failed = true;
        return false;
    }

    if (std::fflush(m_file) != 0) {
        std::fprintf(stderr, "[mdojoxr::rec] chunk flush failed (disk full?)\n");
        std::fclose(m_file);
        m_file = nullptr;
        m_failed = true;
        return false;
    }
    m_framesWritten += m_pending.size();
    ++m_chunksWritten;
    m_pending.clear();
    return true;
}

bool BinarySessionWriter::endSession() {
    if (!m_file) return !m_failed;
    if (!flushChunk()) return false;
    if (m_file) {
        // A header-only file passes container validation but cannot be replayed
        // (there is no frame to seed simulation). Treat it as an unsuccessful
        // recording, remove it, and let the recorder's existing health path
        // report the outcome instead of leaving a misleading session artifact.
        if (m_framesWritten == 0) {
            m_failed = true;
            std::fclose(m_file);
            m_file = nullptr;
            try {
                std::error_code ec;
                std::filesystem::remove(m_filePath, ec);
            } catch (...) {
                // Path construction can allocate even with error-code removal.
                // Deletion is best-effort: preserve failure and allow automatic
                // destruction to finish without an escaping cleanup exception.
            }
            std::fprintf(stderr, "[mdojoxr::rec] discarded empty session recording\n");
            m_filePath.clear();
            return false;
        }

        bool ok = std::fflush(m_file) == 0;
#ifndef _WIN32
        ok &= fsync(fileno(m_file)) == 0;
#endif
        ok &= std::fclose(m_file) == 0;
        m_file = nullptr;
        if (!ok) {
            std::fprintf(stderr, "[mdojoxr::rec] session close failed: %s\n",
                         m_filePath.c_str());
            m_failed = true;
            return false;
        }
        std::printf("[mdojoxr::rec] session closed: %llu frames / %u chunks -> %s\n",
                    static_cast<unsigned long long>(m_framesWritten),
                    m_chunksWritten, m_filePath.c_str());
    }
    return !m_failed;
}

}  // namespace mdojo

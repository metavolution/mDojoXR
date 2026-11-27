#include "persistence/BinarySessionReader.h"

#include <cstring>
#include <fstream>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

#include "persistence/BinarySessionWriter.h"
#include "tracking/TrackingFrameValidation.h"

namespace mdojo {

namespace {

constexpr uint32_t kMaxReadableFramesPerChunk = 1'000'000;

template <typename T>
bool readPod(std::ifstream& in, T& out) {
    return static_cast<bool>(in.read(reinterpret_cast<char*>(&out), sizeof(T)));
}

void fail(BinarySessionReadResult& out, std::string message) {
    out.ok = false;
    out.error = std::move(message);
}

struct ChunkEnvelope {
    SessionChunkHeader header{};
    std::uint64_t payloadBytes = 0;
};

enum class ChunkEnvelopeStatus { Ready, TailDropped, Failed };

// Both the optional storage-planning pass and the decoder use this one
// envelope admission rule. Payload and footer bytes remain unread here.
ChunkEnvelopeStatus readChunkEnvelope(std::ifstream& in,
                                     std::uint64_t& remainingBytes,
                                     std::size_t persistedFrameSize,
                                     const std::string& path,
                                     BinarySessionReadResult& out,
                                     ChunkEnvelope& envelope) {
    auto& chunk = envelope.header;
    if (remainingBytes < sizeof(chunk)) {
        out.droppedTrailingChunk = true;
        out.diagnostics.push_back("dropped truncated trailing chunk header");
        return ChunkEnvelopeStatus::TailDropped;
    }
    if (!readPod(in, chunk)) {
        fail(out, "session changed or chunk header read failed: " + path);
        return ChunkEnvelopeStatus::Failed;
    }
    remainingBytes -= sizeof(chunk);
    if (std::memcmp(chunk.chunkMagic, "CHNK", 4) != 0) {
        fail(out, "bad chunk magic in session: " + path);
        return ChunkEnvelopeStatus::Failed;
    }
    if (chunk.frameCount > kMaxReadableFramesPerChunk) {
        fail(out, "chunk frame count is implausibly large: " + std::to_string(chunk.frameCount));
        return ChunkEnvelopeStatus::Failed;
    }
    envelope.payloadBytes = static_cast<std::uint64_t>(chunk.frameCount) * persistedFrameSize;
    if (envelope.payloadBytes > remainingBytes) {
        out.droppedTrailingChunk = true;
        out.diagnostics.push_back("dropped truncated trailing chunk payload");
        return ChunkEnvelopeStatus::TailDropped;
    }
    if (remainingBytes - envelope.payloadBytes < sizeof(SessionChunkFooter)) {
        out.droppedTrailingChunk = true;
        out.diagnostics.push_back("dropped truncated trailing chunk footer");
        return ChunkEnvelopeStatus::TailDropped;
    }
    return ChunkEnvelopeStatus::Ready;
}

struct DecodedStoragePlan {
    std::size_t totalFrames = 0;
};

// Plan exact decoded slot requirements without retaining a chunk index or
// reading/copying payloads. Historical records cost their expanded CPU size.
bool planDecodedStorage(std::ifstream& in, std::uint64_t remainingBytes,
                        std::size_t persistedFrameSize, const std::string& path,
                        std::uint64_t maxDecodedFrameBytes,
                        BinarySessionReadResult& out, DecodedStoragePlan& plan) {
    const std::streampos payloadStart = in.tellg();
    if (payloadStart == std::streampos(-1)) {
        fail(out, "cannot determine session chunk position: " + path);
        return false;
    }
    const std::uint64_t maxSlots = maxDecodedFrameBytes / sizeof(TrackingFrame);
    BinarySessionReadResult scan;
    while (remainingBytes > 0) {
        ChunkEnvelope envelope;
        const auto status = readChunkEnvelope(in, remainingBytes, persistedFrameSize, path, scan, envelope);
        if (status == ChunkEnvelopeStatus::TailDropped) break;
        if (status == ChunkEnvelopeStatus::Failed) {
            fail(out, std::move(scan.error));
            return false;
        }
        const std::uint64_t count = envelope.header.frameCount;
        // Guard additions with subtraction before performing any size math.
        if (count > maxSlots - plan.totalFrames) {
            fail(out, "session exceeds decoded frame storage budget of " +
                std::to_string(maxDecodedFrameBytes) + " bytes: " + path);
            return false;
        }
        const std::uint64_t total = plan.totalFrames + count;
        if (total > out.frames.max_size()) {
            fail(out, "decoded frame storage exceeds addressable vector size: " + path);
            return false;
        }
        plan.totalFrames = static_cast<std::size_t>(total);
        const auto skipBytes = envelope.payloadBytes + sizeof(SessionChunkFooter);
        if (skipBytes > static_cast<std::uint64_t>(std::numeric_limits<std::streamoff>::max()) ||
            !in.seekg(static_cast<std::streamoff>(skipBytes), std::ios::cur)) {
            fail(out, "cannot seek session chunk during storage admission: " + path);
            return false;
        }
        remainingBytes -= skipBytes;
    }
    // Tail diagnostics belong to the actual decoding pass, once. The planning
    // pass does not make a truncated tail or unverified payload replay-ready.
    if (!in.seekg(payloadStart)) {
        fail(out, "cannot rewind session after storage admission: " + path);
        return false;
    }
    return true;
}

// This guard belongs to the decoding helper below, never to the outer reader.
// A return/move of BinarySessionReadResult must happen only AFTER rollback;
// relying on the reader's local destructor would be too late without NRVO.
class UncommittedFrameSuffix {
public:
    explicit UncommittedFrameSuffix(std::vector<TrackingFrame>& frames) noexcept
        : m_frames(frames), m_prefixSize(frames.size()) {}
    UncommittedFrameSuffix(const UncommittedFrameSuffix&) = delete;
    UncommittedFrameSuffix& operator=(const UncommittedFrameSuffix&) = delete;

    ~UncommittedFrameSuffix() noexcept {
        // TrackingFrame is a plain value. Shrinking destroys only the tail;
        // it neither allocates nor moves any previously committed frame.
        if (!m_committed && m_frames.size() > m_prefixSize)
            m_frames.resize(m_prefixSize);
    }

    void commit() noexcept { m_committed = true; }

private:
    std::vector<TrackingFrame>& m_frames;
    std::size_t m_prefixSize;
    bool m_committed = false;
};

bool appendVerifiedChunk(std::ifstream& in, std::uint64_t& remainingBytes,
                         const ChunkEnvelope& envelope, std::size_t persistedFrameSize,
                         const std::string& path, BinarySessionReadResult& out) {
    const auto& chunk = envelope.header;
    const std::size_t first = out.frames.size();
    const std::size_t count = chunk.frameCount;
    if (count > out.frames.max_size() - first) {
        fail(out, "decoded frame storage exceeds addressable vector size: " + path);
        return false;
    }

    UncommittedFrameSuffix suffix(out.frames);
    try {
        // The bounded path reserved the complete output once. Unrestricted
        // inspection may grow here, before taking any pointers into the vector.
        out.frames.resize(first + count);
    } catch (const std::bad_alloc&) {
        fail(out, "cannot allocate decoded frame suffix: " + path);
        return false;
    } catch (const std::length_error&) {
        fail(out, "decoded frame suffix exceeds vector allocation limits: " + path);
        return false;
    }

    // The suffix has current-size slots, but the initial read is packed at the
    // persisted stride. It cannot overwrite the already verified prefix.
    char* const compactPayload = count == 0 ? nullptr
        : reinterpret_cast<char*>(out.frames.data() + first);
    if (envelope.payloadBytes > 0 &&
        !in.read(compactPayload, static_cast<std::streamsize>(envelope.payloadBytes))) {
        fail(out, "session changed or chunk payload read failed: " + path);
        return false;
    }
    remainingBytes -= envelope.payloadBytes;

    SessionChunkFooter footer{};
    if (!readPod(in, footer)) {
        fail(out, "session changed or chunk footer read failed: " + path);
        return false;
    }
    remainingBytes -= sizeof(footer);
    if (std::memcmp(footer.chunkEndMagic, "CHND", 4) != 0) {
        fail(out, "bad chunk footer magic in session: " + path);
        return false;
    }
    if (footer.chunkCrc32 != chunk.crc32) {
        fail(out, "chunk footer CRC mismatch in session: " + path);
        return false;
    }
    const uint32_t actualCrc = BinarySessionWriter::crc32(
        compactPayload, static_cast<std::size_t>(envelope.payloadBytes));
    if (actualCrc != chunk.crc32) {
        fail(out, "chunk payload CRC mismatch in session: " + path);
        return false;
    }

    if (persistedFrameSize < sizeof(TrackingFrame)) {
        // Expand backwards within this suffix so destination writes never
        // destroy an unread historical prefix. Missing calibration stays zero;
        // missing v3 acquisition continuity remains explicitly Unknown.
        for (std::size_t i = count; i-- > 0;) {
            char* const source = compactPayload + i * persistedFrameSize;
            char* const destination = compactPayload + i * sizeof(TrackingFrame);
            std::memmove(destination, source, persistedFrameSize);
            std::memset(destination + persistedFrameSize, 0,
                        sizeof(TrackingFrame) - persistedFrameSize);
        }
    }
    if (count > 0 &&
        (chunk.timestampFirstNs != out.frames[first].sourceTimestampNs ||
         chunk.timestampLastNs != out.frames.back().sourceTimestampNs)) {
        fail(out, "chunk timestamp endpoints mismatch in session: " + path);
        return false;
    }

    // Acquire the previous-frame pointer after resize: unrestricted growth may
    // have relocated the prefix. Canonical indices exclude the unverified tail.
    const TrackingFrame* previous = first == 0 ? nullptr : &out.frames[first - 1];
    std::string frameError;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& frame = out.frames[first + i];
        if (!validateTrackingFrame(frame, previous, first + i, frameError)) {
            fail(out, std::move(frameError));
            return false;
        }
        previous = &frame;
    }
    suffix.commit();
    return true;
}

}  // namespace

BinarySessionReadResult readBinarySessionFrames(const std::string& path,
                                              std::uint64_t maxBytes,
                                              std::uint64_t maxDecodedFrameBytes) {
    BinarySessionReadResult out;

    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) {
        fail(out, "cannot open session: " + path);
        return out;
    }

    // Bound this read to the bytes present at open. A declared chunk count
    // must not trigger a large allocation for bytes that were never written.
    const std::streamoff fileBytes = in.tellg();
    if (fileBytes < 0 || !in.seekg(0, std::ios::beg)) {
        fail(out, "cannot determine session byte extent: " + path);
        return out;
    }
    std::uint64_t remainingBytes = static_cast<std::uint64_t>(fileBytes);
    if (remainingBytes > maxBytes) {
        fail(out, "session exceeds byte budget of " + std::to_string(maxBytes) +
                      " bytes: " + path);
        return out;
    }

    SessionFileHeader header{};
    if (remainingBytes < sizeof(header) || !readPod(in, header)) {
        fail(out, "cannot read session header: " + path);
        return out;
    }
    remainingBytes -= sizeof(header);
    if (std::memcmp(header.magic, "MDOJOXR1", 8) != 0) {
        fail(out, "bad session magic: " + path);
        return out;
    }
    if (header.endianProbe != kTrackingEndianProbe) {
        fail(out, "bad endian probe in session: " + path);
        return out;
    }
    if (!supportedTrackingFrameLayout(header.version, header.frameSize)) {
        fail(out, "unsupported tracking layout: version " +
                      std::to_string(header.version) + ", frame size " +
                      std::to_string(header.frameSize));
        return out;
    }
    // Zero is the unavailable identity sentinel used by replay and sidecar
    // binding. Never publish a ready recording that cannot identify itself.
    if (header.sessionId == 0) {
        fail(out, "zero session ID in session: " + path);
        return out;
    }
    const std::size_t persistedFrameSize = header.frameSize;
    DecodedStoragePlan plan;
    const bool boundedStorage = maxDecodedFrameBytes != std::numeric_limits<std::uint64_t>::max();
    if (boundedStorage) {
        if (!planDecodedStorage(in, remainingBytes, persistedFrameSize, path,
                                maxDecodedFrameBytes, out, plan)) return out;
        try {
            // Reserve the sole decoded buffer once, before reading payloads.
            out.frames.reserve(plan.totalFrames);
        } catch (const std::bad_alloc&) {
            std::vector<TrackingFrame>().swap(out.frames);
            fail(out, "cannot allocate admitted decoded frame storage: " + path);
            return out;
        } catch (const std::length_error&) {
            std::vector<TrackingFrame>().swap(out.frames);
            fail(out, "decoded frame storage exceeds vector allocation limits: " + path);
            return out;
        }
        // reserve() may provide extra capacity. Admit actual retained frame
        // capacity too; allocator overhead is outside scope.
        const std::uint64_t maxSlots = maxDecodedFrameBytes / sizeof(TrackingFrame);
        if (out.frames.capacity() > maxSlots) {
            std::vector<TrackingFrame>().swap(out.frames);
            fail(out, "decoded frame capacities exceed storage budget: " + path);
            return out;
        }
    }
    out.identity = ReplayRecordingIdentity{
        .sessionId = header.sessionId,
        .trackingFormatVersion = header.version,
        .persistedFrameSize = header.frameSize,
    };

    // Only complete, validated suffixes become returned frames. The helper's
    // guard is gone before any reader result is returned or moved.
    while (remainingBytes > 0) {
        ChunkEnvelope envelope;
        const auto status = readChunkEnvelope(in, remainingBytes, persistedFrameSize, path, out, envelope);
        if (status == ChunkEnvelopeStatus::TailDropped) break;
        if (status == ChunkEnvelopeStatus::Failed) return out;
        if (boundedStorage &&
            (out.frames.size() > plan.totalFrames ||
             envelope.header.frameCount > plan.totalFrames - out.frames.size())) {
            // A file edited in place between passes must not trigger an
            // unplanned allocation or bypass the admitted capacity envelope.
            fail(out, "session chunk exceeds admitted decoded storage plan: " + path);
            return out;
        }

        if (!appendVerifiedChunk(in, remainingBytes, envelope, persistedFrameSize, path, out))
            return out;
    }

    out.ok = true;
    return out;
}

}  // namespace mdojo

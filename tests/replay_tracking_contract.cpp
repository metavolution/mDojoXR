#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <variant>
#include <vector>

#include "app/AppOptions.h"
#include "persistence/BinarySessionReader.h"
#include "persistence/BinarySessionWriter.h"
#include "tracking/ReplayTrackingSource.h"
#include "tracking/TrackingPipeline.h"
#include "support/ReplayClockFixtures.h"

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool near(double a, double b, double eps = 1.0e-9) {
    return std::fabs(a - b) <= eps;
}

mdojo::TrackingFrame makeFrame(std::uint64_t idx) {
    mdojo::TrackingFrame frame;
    frame.frameIndex = idx;
    frame.appTimeSeconds = 10.0 + static_cast<double>(idx) / 90.0;
    frame.sourceTimestampNs = static_cast<std::int64_t>(1'000'000 + idx * 11'111'111);
    frame.sourceKind = static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber);
    frame.headsetTracked = 1;
    frame.rightControllerTracked = 1;
    frame.rightControllerPose.position[0] = 0.1f * static_cast<float>(idx);
    frame.rightControllerPose.position[1] = 1.25f;
    frame.rightControllerPose.position[2] = -0.5f;
    frame.rightControllerPose.orientation[3] = 1.0f;
    return frame;
}

std::string writeSession(const std::filesystem::path& outDir,
                         const std::vector<mdojo::TrackingFrame>& frames) {
    std::filesystem::remove_all(outDir);
    std::filesystem::create_directories(outDir);

    mdojo::BinarySessionWriter writer;
    mdojo::BinarySessionWriter::Config cfg;
    cfg.outputDirectory = outDir.string();
    cfg.chunkIntervalSec = 1000.0;
    cfg.maxFramesPerChunk = 2;

    if (!writer.beginSession(cfg)) return {};
    for (const mdojo::TrackingFrame& frame : frames) {
        if (!writer.pushFrame(frame)) return {};
    }
    const std::string path = writer.filePath();
    writer.endSession();
    return path;
}

std::string writeFixtureSession(const std::filesystem::path& outDir) {
    std::vector<mdojo::TrackingFrame> frames;
    for (std::uint64_t i = 0; i < 4; ++i) frames.push_back(makeFrame(i));
    return writeSession(outDir, frames);
}

bool writeTruncatedCopy(const std::string& src, const std::filesystem::path& dst) {
    std::ifstream in(src, std::ios::binary);
    std::ofstream out(dst, std::ios::binary);
    if (!in || !out) return false;

    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    if (size <= 8) return false;
    in.seekg(0, std::ios::beg);

    std::string bytes(static_cast<size_t>(size - 8), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

bool checkReader(const std::string& path) {
    const mdojo::BinarySessionReadResult result = mdojo::readBinarySessionFrames(path);
    if (!result.ok) return fail("reader rejected generated session");
    if (result.frames.size() != 4) return fail("reader frame count mismatch");
    for (std::uint64_t i = 0; i < result.frames.size(); ++i) {
        const mdojo::TrackingFrame& frame = result.frames[i];
        if (frame.frameIndex != i) return fail("reader frame index mismatch");
        if (frame.sourceKind != static_cast<uint8_t>(mdojo::TrackingSourceKind::MockSaber)) {
            return fail("reader lost mock source truth");
        }
        if (frame.rightControllerTracked != 1) return fail("reader lost tracked flag");
        if (frame.rightControllerPose.position[0] != 0.1f * static_cast<float>(i)) {
            return fail("reader pose payload mismatch");
        }
    }
    return true;
}

bool checkTruncatedTail(const std::string& path, const std::filesystem::path& truncated) {
    if (!writeTruncatedCopy(path, truncated)) return fail("could not write truncated copy");
    const mdojo::BinarySessionReadResult result =
        mdojo::readBinarySessionFrames(truncated.string());
    if (!result.ok) return fail("reader rejected truncated trailing chunk");
    if (!result.droppedTrailingChunk) return fail("reader did not report dropped trailing chunk");
    if (result.frames.size() != 2) return fail("reader kept partial trailing chunk");
    return true;
}

// Distinct from truncation: a *complete* chunk (correct length, intact
// magic/CRC-field bytes) whose payload bytes were corrupted in place. The
// reader must fail loudly (CRC mismatch), not silently accept bad frame data.
bool writeCorruptedPayloadCopy(const std::string& src, const std::filesystem::path& dst) {
    std::ifstream in(src, std::ios::binary);
    std::ofstream out(dst, std::ios::binary);
    if (!in || !out) return false;

    in.seekg(0, std::ios::end);
    const std::streamoff size = in.tellg();
    in.seekg(0, std::ios::beg);

    std::string bytes(static_cast<size_t>(size), '\0');
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;

    // The first chunk's payload starts right after the file header and that
    // chunk's own header; flip one byte in there so only the CRC-guarded
    // frame payload changes, not any magic/length/CRC field itself.
    constexpr size_t kFirstChunkPayloadOffset =
        sizeof(mdojo::SessionFileHeader) + sizeof(mdojo::SessionChunkHeader);
    if (bytes.size() <= kFirstChunkPayloadOffset) return false;
    bytes[kFirstChunkPayloadOffset] = static_cast<char>(bytes[kFirstChunkPayloadOffset] ^ 0xFF);

    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(out);
}

bool checkCorruptedChunk(const std::string& path, const std::filesystem::path& corrupted) {
    if (!writeCorruptedPayloadCopy(path, corrupted)) return fail("could not write corrupted copy");

    const mdojo::BinarySessionReadResult result =
        mdojo::readBinarySessionFrames(corrupted.string());
    if (result.ok) return fail("reader accepted a corrupted chunk payload");
    if (result.error.find("CRC") == std::string::npos) {
        return fail("corrupted-chunk error did not report a CRC mismatch");
    }

    // Control, same run: the unmodified original must still read cleanly —
    // proves the failure is specific to the corrupted byte, not a fixture bug.
    const mdojo::BinarySessionReadResult control = mdojo::readBinarySessionFrames(path);
    if (!control.ok) return fail("control (unmodified) session unexpectedly failed to read");
    return true;
}

bool sameIdentity(const mdojo::ReplayRecordingIdentity& a,
                  const mdojo::ReplayRecordingIdentity& b) {
    return a.sessionId == b.sessionId &&
        a.trackingFormatVersion == b.trackingFormatVersion &&
        a.persistedFrameSize == b.persistedFrameSize;
}

bool sameFrames(const std::vector<mdojo::TrackingFrame>& a,
                const std::vector<mdojo::TrackingFrame>& b) {
    // TrackingFrame is the fixed binary record: compare all persisted fields,
    // including source time and calibration, rather than only a pose subset.
    return a.size() == b.size() &&
        (a.empty() || std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0);
}

bool writeIdentityFixture(const std::filesystem::path& path,
                          const std::vector<mdojo::TrackingFrame>& frames,
                          std::uint32_t version, std::uint64_t sessionId,
                          std::size_t framesPerChunk = std::numeric_limits<std::size_t>::max()) {
    // Author historical prefixes separately from the current writer.
    mdojo::SessionFileHeader header{};
    std::memcpy(header.magic, "MDOJOXR1", 8);
    header.version = version;
    header.sessionId = sessionId;
    header.frameSize = version == mdojo::kTrackingFileVersionV1
        ? mdojo::kTrackingFrameV1Size : version == mdojo::kTrackingFileVersionV2
        ? mdojo::kTrackingFrameV2Size : sizeof(mdojo::TrackingFrame);
    header.endianProbe = mdojo::kTrackingEndianProbe;
    if (frames.empty() || framesPerChunk == 0) return false;
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&header), sizeof(header));
    for (std::size_t first = 0; first < frames.size();) {
        const auto count = std::min(framesPerChunk, frames.size() - first);
        std::vector<char> payload;
        for (std::size_t i = first; i < first + count; ++i) {
            const auto* bytes = reinterpret_cast<const char*>(&frames[i]);
            payload.insert(payload.end(), bytes, bytes + header.frameSize);
        }
        mdojo::SessionChunkHeader chunk{};
        std::memcpy(chunk.chunkMagic, "CHNK", 4);
        chunk.frameCount = static_cast<std::uint32_t>(count);
        chunk.timestampFirstNs = frames[first].sourceTimestampNs;
        chunk.timestampLastNs = frames[first + count - 1].sourceTimestampNs;
        chunk.crc32 = mdojo::BinarySessionWriter::crc32(payload.data(), payload.size());
        mdojo::SessionChunkFooter footer{};
        std::memcpy(footer.chunkEndMagic, "CHND", 4);
        footer.chunkCrc32 = chunk.crc32;
        out.write(reinterpret_cast<const char*>(&chunk), sizeof(chunk));
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
        out.write(reinterpret_cast<const char*>(&footer), sizeof(footer));
        first += count;
    }
    out.close();
    return static_cast<bool>(out);
}

bool checkRecordingIdentityAdmission(const std::string& path,
                                     const std::filesystem::path& outDir) {
    const auto original = replay_clock_fixture::bytes(path);
    const auto control = mdojo::readBinarySessionFrames(path);
    if (!control.ok || control.frames.size() != 4 || !control.identity.valid()) {
        return fail("invalid recording-identity control fixture");
    }
    mdojo::ReplayTrackingSource currentReplay;
    if (!currentReplay.load(path) || !sameIdentity(currentReplay.identity(), control.identity)) {
        return fail("identity admission rejected current positive-ID replay");
    }
    for (const auto& frame : control.frames) {
        const auto sample = currentReplay.nextSample(false);
        if (!sample || std::memcmp(&sample->frame, &frame, sizeof(frame)) != 0) {
            return fail("current identity control changed canonical replay payload");
        }
    }
    struct IdentityCase {
        const char* name;
        std::uint32_t version;
        std::uint64_t id;
    };
    const IdentityCase cases[] = {
        {"identity_zero_v3.mdojoxr", mdojo::kTrackingFileVersion, 0},
        {"identity_zero_v2.mdojoxr", mdojo::kTrackingFileVersionV2, 0},
        {"identity_zero_v1.mdojoxr", mdojo::kTrackingFileVersionV1, 0},
        {"identity_max_v1.mdojoxr", mdojo::kTrackingFileVersionV1,
         std::numeric_limits<std::uint64_t>::max()},
    };
    for (const auto& test : cases) {
        const auto fixture = outDir / test.name;
        if (!writeIdentityFixture(fixture, control.frames, test.version, test.id)) {
            return fail("could not write recording-identity fixture");
        }
        const auto before = replay_clock_fixture::bytes(fixture);
        const auto result = mdojo::readBinarySessionFrames(fixture.string());
        mdojo::ReplayTrackingSource replay;
        const bool loaded = replay.load(fixture.string());
        if (test.id == 0) {
            if (result.ok || !result.frames.empty() || !sameIdentity(result.identity, {}) ||
                result.droppedTrailingChunk || result.error.find("zero session ID") == std::string::npos ||
                loaded || replay.valid() || replay.frameCount() != 0 ||
                !sameIdentity(replay.identity(), {}) || replay.nextSample() ||
                replay.error().find("zero session ID") == std::string::npos) {
                return fail("zero recording identity admitted native evidence or replay");
            }
        } else {
            const mdojo::ReplayRecordingIdentity expected{
                .sessionId = test.id, .trackingFormatVersion = test.version,
                .persistedFrameSize = static_cast<std::uint32_t>(mdojo::kTrackingFrameV1Size),
            };
            if (!result.ok || !loaded || !replay.valid() ||
                !sameIdentity(result.identity, expected) || !sameIdentity(replay.identity(), expected) ||
                !sameFrames(result.frames, control.frames)) {
                return fail("identity admission rejected unsigned/legacy recording or changed its frames");
            }
            for (const auto& frame : control.frames) {
                const auto sample = replay.nextSample(false);
                if (!sample || std::memcmp(&sample->frame, &frame, sizeof(frame)) != 0) {
                    return fail("legacy identity control changed canonical replay payload");
                }
            }
        }
        if (replay_clock_fixture::bytes(fixture) != before ||
            replay_clock_fixture::bytes(path) != original) {
            return fail("recording-identity admission rewrote source evidence");
        }
    }
    std::puts("recording identity: zero v1/v2 rejected; current/unsigned legacy controls PASS");
    return true;
}

bool checkByteBudgetAdmission(const std::string& path,
                             const std::filesystem::path& outDir) {
    static_assert(mdojo::ReplayTrackingSource::kDefaultMaxRecordingBytes ==
                  128ULL * 1024 * 1024);
    const auto original = replay_clock_fixture::bytes(path);
    const auto baseline = mdojo::readBinarySessionFrames(path);
    if (original.empty() || !baseline.ok || baseline.frames.size() != 4 ||
        !baseline.identity.valid()) return fail("invalid byte-budget control fixture");

    const auto corrupted = outDir / "budget_corrupted.mdojoxr";
    const auto truncated = outDir / "budget_truncated.mdojoxr";
    if (!writeCorruptedPayloadCopy(path, corrupted) ||
        !writeTruncatedCopy(path, truncated)) return fail("could not write budget fixtures");
    const auto corruptedBytes = replay_clock_fixture::bytes(corrupted);
    const auto truncatedBytes = replay_clock_fixture::bytes(truncated);

    const auto size = static_cast<std::uint64_t>(original.size());
    for (const auto limit : {size, std::numeric_limits<std::uint64_t>::max()}) {
        const auto admitted = mdojo::readBinarySessionFrames(path, limit);
        if (!admitted.ok || admitted.droppedTrailingChunk || !admitted.error.empty() ||
            !sameIdentity(admitted.identity, baseline.identity) ||
            !sameFrames(admitted.frames, baseline.frames)) {
            return fail("adequate reader budget changed canonical frames or identity");
        }
        mdojo::ReplayTrackingSource replay;
        if (!replay.load(path, limit) || !sameIdentity(replay.identity(), baseline.identity) ||
            replay.frameCount() != baseline.frames.size()) {
            return fail("adequate replay budget changed readiness or identity");
        }
        for (const auto& expected : baseline.frames) {
            const auto sample = replay.nextSample(false);
            if (!sample || std::memcmp(&sample->frame, &expected, sizeof(expected)) != 0) {
                return fail("adequate replay budget changed persisted frame bytes");
            }
        }
    }
    mdojo::ReplayTrackingSource defaultReplay;
    if (!defaultReplay.load(path) ||
        !sameIdentity(defaultReplay.identity(), baseline.identity) ||
        defaultReplay.frameCount() != baseline.frames.size()) {
        return fail("default replay budget rejected small control recording");
    }

    // Reject the whole opened extent before CRC/tail handling can admit a
    // prefix. All three fixtures stay tiny; no large decoded recording is needed.
    for (const auto& fixture : {std::filesystem::path(path), corrupted, truncated}) {
        const auto fixtureSize = static_cast<std::uint64_t>(std::filesystem::file_size(fixture));
        for (const auto limit : {std::uint64_t{0}, fixtureSize - 1}) {
            const auto rejected = mdojo::readBinarySessionFrames(fixture.string(), limit);
            if (rejected.ok || !rejected.frames.empty() || rejected.droppedTrailingChunk ||
                !sameIdentity(rejected.identity, {}) || !rejected.diagnostics.empty() ||
                rejected.error.find("session exceeds byte budget of " + std::to_string(limit)) != 0) {
                return fail("oversize input exposed evidence or reached CRC/tail policy");
            }
            mdojo::ReplayTrackingSource replay;
            if (replay.load(fixture.string(), limit) || replay.valid() ||
                replay.frameCount() != 0 || replay.cursor() != 0 ||
                !sameIdentity(replay.identity(), {}) || replay.nextSample() ||
                replay.error() != rejected.error || replay.exhausted() ||
                replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None) {
                return fail("oversize replay exposed frames or lost cold-load rejection");
            }
        }
    }
    const auto corruptAtLimit = mdojo::readBinarySessionFrames(corrupted.string(),
                                                              corruptedBytes.size());
    const auto tailAtLimit = mdojo::readBinarySessionFrames(truncated.string(),
                                                           truncatedBytes.size());
    if (corruptAtLimit.ok || corruptAtLimit.error.find("CRC") == std::string::npos ||
        !tailAtLimit.ok || !tailAtLimit.droppedTrailingChunk || tailAtLimit.frames.size() != 2 ||
        !sameIdentity(tailAtLimit.identity, baseline.identity) ||
        std::memcmp(tailAtLimit.frames.data(), baseline.frames.data(),
                    2 * sizeof(mdojo::TrackingFrame)) != 0) {
        return fail("adequate budget changed existing CRC rejection or tail recovery");
    }
    if (replay_clock_fixture::bytes(path) != original ||
        replay_clock_fixture::bytes(corrupted) != corruptedBytes ||
        replay_clock_fixture::bytes(truncated) != truncatedBytes) {
        return fail("byte-budget admission modified originating evidence");
    }
    std::puts("replay byte admission: exact/unlimited, six rejections, CRC/tail precedence PASS");
    return true;
}

bool checkByteBudgetReplacement(const std::string& path) {
    const auto original = replay_clock_fixture::bytes(path);
    const auto baseline = mdojo::readBinarySessionFrames(path);
    if (original.empty() || !baseline.ok || baseline.frames.size() != 4) {
        return fail("invalid budget replacement fixture");
    }
    const auto size = static_cast<std::uint64_t>(original.size());
    mdojo::ReplayTrackingSource replay;
    if (!replay.load(path, size) || !replay.nextSample(false) || replay.cursor() != 1) {
        return fail("could not advance replay before rejected replacement");
    }
    if (replay.load(path, size - 1) || replay.valid() || replay.frameCount() != 0 ||
        replay.cursor() != 0 || !sameIdentity(replay.identity(), {}) ||
        replay.nextSample() || replay.nextSample(false) || replay.exhausted() ||
        replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None ||
        replay.error().find("session exceeds byte budget") != 0) {
        return fail("rejected replacement retained old playback evidence or state");
    }
    if (!replay.load(path, size) || !replay.valid() || replay.cursor() != 0 ||
        replay.frameCount() != baseline.frames.size() || replay.exhausted() ||
        !sameIdentity(replay.identity(), baseline.identity) || !replay.error().empty() ||
        !replay.diagnostics().empty() ||
        replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None) {
        return fail("adequate replacement did not restore clean playback readiness");
    }
    const auto first = replay.nextSample(false);
    if (!first || first->simulationTimeSeconds != 0.0 || first->beginsNewLoop ||
        replay.cursor() != 1 ||
        std::memcmp(&first->frame, &baseline.frames.front(), sizeof(first->frame)) != 0 ||
        replay_clock_fixture::bytes(path) != original) {
        return fail("replacement did not restart at unchanged first source frame");
    }
    std::puts("replay byte admission: advanced source -> rejected replacement -> clean reload PASS");
    return true;
}

bool checkChunkTimestampEndpoints(const std::string& path,
                                  const std::filesystem::path& outDir) {
    // Change only header timestamps: payload CRC and frame truth stay valid.
    for (int chunkIndex = 0; chunkIndex < 2; ++chunkIndex) {
        for (bool first : {true, false}) {
            const auto mutated = outDir / ("timestamp_" + std::to_string(chunkIndex) +
                                           (first ? "_first.mdojoxr" : "_last.mdojoxr"));
            std::filesystem::copy_file(path, mutated,
                                      std::filesystem::copy_options::overwrite_existing);
            std::fstream file(mutated, std::ios::binary | std::ios::in | std::ios::out);
            std::streamoff offset = sizeof(mdojo::SessionFileHeader);
            mdojo::SessionChunkHeader header{};
            for (int i = 0; i <= chunkIndex; ++i) {
                file.seekg(offset);
                if (!file.read(reinterpret_cast<char*>(&header), sizeof(header))) {
                    return fail("could not read timestamp fixture header");
                }
                if (i < chunkIndex) {
                    offset += sizeof(header) + header.frameCount * sizeof(mdojo::TrackingFrame) +
                              sizeof(mdojo::SessionChunkFooter);
                }
            }
            if (first) ++header.timestampFirstNs;
            else ++header.timestampLastNs;
            file.seekp(offset);
            file.write(reinterpret_cast<const char*>(&header), sizeof(header));
            file.close();
            if (!file) return fail("could not write timestamp fixture header");
            const auto result = mdojo::readBinarySessionFrames(mutated.string());
            if (result.ok || result.error.find("timestamp endpoints") == std::string::npos ||
                result.frames.size() != static_cast<std::size_t>(chunkIndex * 2)) {
                return fail("reader admitted mismatched chunk timestamp metadata");
            }
            mdojo::ReplayTrackingSource replay;
            if (replay.load(mutated.string())) {
                return fail("timestamp-corrupt session activated replay");
            }
            if (chunkIndex == 1 &&
                !checkTruncatedTail(mutated.string(), outDir /
                    (first ? "timestamp_first_truncated.mdojoxr"
                           : "timestamp_last_truncated.mdojoxr"))) {
                return false;
            }
        }
    }

    // Timestamp endpoints describe raw source clocks, not app-time ordering.
    // Cover a clock reset and a one-frame final chunk without changing format.
    std::vector<mdojo::TrackingFrame> frames{makeFrame(0), makeFrame(1), makeFrame(2)};
    frames[0].sourceTimestampNs = 100;
    frames[1].sourceTimestampNs = -100;
    frames[2].sourceTimestampNs = 0;
    const auto clocks = writeSession(outDir / "source_clocks", frames);
    const auto result = mdojo::readBinarySessionFrames(clocks);
    if (!result.ok || result.frames.size() != frames.size()) {
        return fail("reader rejected matching source-clock endpoints");
    }
    return true;
}

enum class SemanticMutation {
    NonFinitePose,
    DuplicateFrameIndex,
    DecreasingAppTime,
};

// The writer now rejects invalid live frames by design. Reader ingress still
// needs to defend against old/external producers, so create CRC-valid hostile
// fixtures by mutating a known-good recording and resealing the affected chunk.
bool writeSemanticMutationCopy(const std::string& src, const std::filesystem::path& dst,
                               std::size_t ordinal, SemanticMutation mutation) {
    std::ifstream in(src, std::ios::binary);
    if (!in) return false;
    in.seekg(0, std::ios::end);
    std::vector<char> bytes(static_cast<std::size_t>(in.tellg()));
    in.seekg(0, std::ios::beg);
    if (!in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()))) return false;

    std::size_t offset = sizeof(mdojo::SessionFileHeader);
    std::size_t remaining = ordinal;
    while (offset + sizeof(mdojo::SessionChunkHeader) <= bytes.size()) {
        mdojo::SessionChunkHeader chunk{};
        std::memcpy(&chunk, bytes.data() + offset, sizeof(chunk));
        if (std::memcmp(chunk.chunkMagic, "CHNK", 4) != 0) return false;
        const std::size_t payloadOffset = offset + sizeof(chunk);
        const std::size_t payloadBytes =
            static_cast<std::size_t>(chunk.frameCount) * sizeof(mdojo::TrackingFrame);
        const std::size_t footerOffset = payloadOffset + payloadBytes;
        if (footerOffset + sizeof(mdojo::SessionChunkFooter) > bytes.size()) return false;

        if (remaining >= chunk.frameCount) {
            remaining -= chunk.frameCount;
            offset = footerOffset + sizeof(mdojo::SessionChunkFooter);
            continue;
        }

        const std::size_t frameOffset =
            payloadOffset + remaining * sizeof(mdojo::TrackingFrame);
        mdojo::TrackingFrame frame{};
        std::memcpy(&frame, bytes.data() + frameOffset, sizeof(frame));
        switch (mutation) {
            case SemanticMutation::NonFinitePose:
                frame.rightControllerPose.position[0] = std::numeric_limits<float>::quiet_NaN();
                break;
            case SemanticMutation::DuplicateFrameIndex:
                frame.frameIndex -= 1;
                break;
            case SemanticMutation::DecreasingAppTime:
                frame.appTimeSeconds -= 1.0;
                break;
        }
        std::memcpy(bytes.data() + frameOffset, &frame, sizeof(frame));

        chunk.crc32 = mdojo::BinarySessionWriter::crc32(
            bytes.data() + payloadOffset, payloadBytes);
        std::memcpy(bytes.data() + offset, &chunk, sizeof(chunk));
        mdojo::SessionChunkFooter footer{};
        std::memcpy(&footer, bytes.data() + footerOffset, sizeof(footer));
        if (std::memcmp(footer.chunkEndMagic, "CHND", 4) != 0) return false;
        footer.chunkCrc32 = chunk.crc32;
        std::memcpy(bytes.data() + footerOffset, &footer, sizeof(footer));

        std::ofstream out(dst, std::ios::binary);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        return static_cast<bool>(out);
    }
    return false;
}

bool checkSemanticFrameRejection(const std::filesystem::path& outDir) {
    std::vector<mdojo::TrackingFrame> frames;
    for (std::uint64_t i = 0; i < 4; ++i) frames.push_back(makeFrame(i));

    const std::string validPath = writeSession(outDir / "valid", frames);
    if (validPath.empty()) return fail("could not write valid semantic fixture");

    const std::filesystem::path nanPath = outDir / "nan.mdojoxr";
    if (!writeSemanticMutationCopy(validPath, nanPath, 1, SemanticMutation::NonFinitePose)) {
        return fail("could not write CRC-valid NaN session");
    }
    const mdojo::BinarySessionReadResult nanResult =
        mdojo::readBinarySessionFrames(nanPath.string());
    if (nanResult.ok || nanResult.error.find("non-finite") == std::string::npos) {
        return fail("reader accepted CRC-valid NaN tracking data");
    }
    if (!nanResult.frames.empty()) return fail("reader exposed a partial rejected first chunk");

    const auto lateNanPath = outDir / "late_nan.mdojoxr";
    if (!writeSemanticMutationCopy(validPath, lateNanPath, 3, SemanticMutation::NonFinitePose)) {
        return fail("could not write late-chunk NaN fixture");
    }
    const auto lateNan = mdojo::readBinarySessionFrames(lateNanPath.string());
    if (lateNan.ok || lateNan.frames.size() != 2 ||
        lateNan.error.find("non-finite") == std::string::npos ||
        lateNan.frames[0].frameIndex != 0 || lateNan.frames[1].frameIndex != 1) {
        return fail("semantic failure must retain only earlier complete chunks");
    }
    mdojo::TrackingPipelineConfig nanReplayConfig;
    nanReplayConfig.replayPath = nanPath.string();
    mdojo::TrackingPipeline nanPipeline(nanReplayConfig);
    if (nanPipeline.replaying()) return fail("NaN session activated replay pipeline");

    const std::filesystem::path indexPath = outDir / "frame_order.mdojoxr";
    if (!writeSemanticMutationCopy(validPath, indexPath, 2, SemanticMutation::DuplicateFrameIndex)) {
        return fail("could not write CRC-valid frame-order session");
    }
    const mdojo::BinarySessionReadResult indexResult =
        mdojo::readBinarySessionFrames(indexPath.string());
    if (indexResult.ok || indexResult.error.find("frame index") == std::string::npos) {
        return fail("reader accepted non-monotonic frame index");
    }

    const std::filesystem::path timePath = outDir / "time_order.mdojoxr";
    if (!writeSemanticMutationCopy(validPath, timePath, 2, SemanticMutation::DecreasingAppTime)) {
        return fail("could not write CRC-valid time-order session");
    }
    const mdojo::BinarySessionReadResult timeResult =
        mdojo::readBinarySessionFrames(timePath.string());
    if (timeResult.ok || timeResult.error.find("app time") == std::string::npos) {
        return fail("reader accepted non-monotonic app time");
    }
    return true;
}

bool checkDecodedStorageAdmission(const std::string& path,
                                  const std::filesystem::path& outDir) {
    using namespace mdojo;
    constexpr auto unlimited = std::numeric_limits<std::uint64_t>::max();
    static_assert(ReplayTrackingSource::kDefaultMaxDecodedFrameBytes == 256ULL * 1024 * 1024);
    const auto original = replay_clock_fixture::bytes(path);
    const auto baseline = readBinarySessionFrames(path);
    if (!baseline.ok || baseline.frames.size() != 4) return fail("invalid decoded-storage fixture");
    const std::uint64_t storage = baseline.frames.size() * sizeof(TrackingFrame);
    const auto fixture = outDir / "decoded-storage.mdojoxr";

    // The same two chunks exercise current records and packed legacy prefixes.
    // Distinct nonzero calibration verifies v2 retention and v1 zero-extension.
    auto frames = baseline.frames;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        frames[i].bodyCalibration = makeReachReferenceCalibration(0.75f, BodyCalibrationSource::SyntheticAuthored);
        frames[i].acquisitionContinuity = static_cast<AcquisitionContinuity>(i % 3);
    }
    for (const auto version : {kTrackingFileVersionV1, kTrackingFileVersionV2, kTrackingFileVersion}) {
        if (!writeIdentityFixture(fixture, frames, version, baseline.identity.sessionId, 2)) {
            return fail("could not write two-chunk decoded-storage fixture");
        }
        const auto bytes = replay_clock_fixture::bytes(fixture);
        const auto byteLimit = static_cast<std::uint64_t>(bytes.size());
        auto expected = frames;
        if (version == kTrackingFileVersionV1) {
            for (auto& frame : expected) frame.bodyCalibration = {};
        }
        if (version != kTrackingFileVersion) {
            for (auto& frame : expected) frame.acquisitionContinuity = AcquisitionContinuity::Unknown;
        }
        const auto direct = readBinarySessionFrames(fixture.string());
        if (!direct.ok || !sameFrames(direct.frames, expected) ||
            direct.identity.trackingFormatVersion != version) {
            return fail("unrestricted legacy/current control changed canonical values");
        }
        for (const auto budget : {storage, unlimited}) {
            const auto admitted = readBinarySessionFrames(fixture.string(), byteLimit, budget);
            ReplayTrackingSource replay;
            if (!admitted.ok || !sameFrames(admitted.frames, expected) ||
                !sameIdentity(admitted.identity, direct.identity) ||
                (budget != unlimited && admitted.frames.capacity() * sizeof(TrackingFrame) > budget) ||
                !replay.load(fixture.string(), byteLimit, budget)) {
                return fail("N-slot decoded budget rejected or changed N frames (no scratch allowance)");
            }
            for (const auto& frame : expected) {
                const auto sample = replay.nextSample(false);
                if (!sample || std::memcmp(&sample->frame, &frame, sizeof(frame)) != 0) {
                    return fail("bounded legacy/current replay changed canonical payload");
                }
            }
        }
        for (const auto budget : {std::uint64_t{0}, storage - 1}) {
            const auto rejected = readBinarySessionFrames(fixture.string(), byteLimit, budget);
            ReplayTrackingSource replay;
            if (!replay.load(path) || !replay.nextSample(false)) return fail("replacement control failed");
            if (rejected.ok || !rejected.frames.empty() || rejected.identity.valid() ||
                rejected.error.find("session exceeds decoded frame storage budget of ") != 0 ||
                replay.load(fixture.string(), byteLimit, budget) || replay.valid() ||
                replay.frameCount() != 0 || replay.cursor() != 0 || replay.identity().valid() ||
                replay.nextSample() || replay.exhausted() ||
                replay.playbackFailure() != ReplayPlaybackFailure::None || replay.error() != rejected.error) {
                return fail("decoded rejection exposed old/new replay evidence or lost its load cause");
            }
        }
        const auto inputRejected = readBinarySessionFrames(fixture.string(), byteLimit - 1, storage);
        if (inputRejected.ok || !inputRejected.frames.empty() || inputRejected.identity.valid() ||
            inputRejected.error.find("session exceeds byte budget of ") != 0 ||
            replay_clock_fixture::bytes(fixture) != bytes) {
            return fail("independent input budget or read-only decoded admission changed");
        }
    }
    if (replay_clock_fixture::bytes(path) != original) return fail("decoded admission changed origin");
    std::puts("decoded storage: v1/v2/v3 exact/short/zero/unlimited, replacement and byte isolation PASS");
    return true;
}

bool checkDecodedChunkPublication(const std::string& path,
                                  const std::filesystem::path& outDir) {
    using namespace mdojo;
    const auto baseline = readBinarySessionFrames(path);
    const auto original = replay_clock_fixture::bytes(path);
    if (!baseline.ok || baseline.frames.size() != 4) return fail("invalid suffix rollback fixture");
    const std::uint64_t storage = baseline.frames.size() * sizeof(TrackingFrame);
    const auto fixture = outDir / "decoded-storage.mdojoxr";
    auto frames = baseline.frames;
    for (std::size_t i = 0; i < frames.size(); ++i) {
        frames[i].bodyCalibration = makeReachReferenceCalibration(
            0.75f, BodyCalibrationSource::SyntheticAuthored);
        frames[i].acquisitionContinuity = static_cast<AcquisitionContinuity>(i % 3);
    }
    // Reuse one tiny file. Every read must preserve the exact offered bytes.
    for (const auto version : {kTrackingFileVersionV1, kTrackingFileVersionV2, kTrackingFileVersion}) {
        if (!writeIdentityFixture(fixture, frames, version, baseline.identity.sessionId, 2)) {
            return fail("could not write rollback fixture");
        }
        const auto good = replay_clock_fixture::bytes(fixture);
        const std::size_t stride = version == kTrackingFileVersionV1
            ? kTrackingFrameV1Size : version == kTrackingFileVersionV2
            ? kTrackingFrameV2Size : sizeof(TrackingFrame);
        std::vector<TrackingFrame> prefix(frames.begin(), frames.begin() + 2);
        for (auto& frame : prefix) {
            if (version == kTrackingFileVersionV1) frame.bodyCalibration = {};
            if (version != kTrackingFileVersion) {
                frame.acquisitionContinuity = AcquisitionContinuity::Unknown;
            }
        }
        const std::size_t second = sizeof(SessionFileHeader) + sizeof(SessionChunkHeader) +
            2 * stride + sizeof(SessionChunkFooter);
        for (const auto fault : {"semantic", "crc", "timestamp", "tail"}) {
            auto bytes = good;
            SessionChunkHeader chunk{};
            std::memcpy(&chunk, bytes.data() + second, sizeof(chunk));
            const auto payload = second + sizeof(chunk);
            if (std::strcmp(fault, "semantic") == 0) {
                // First frame in this suffix validates; the next must discard both.
                const float nan = std::numeric_limits<float>::quiet_NaN();
                const auto field = payload + stride + offsetof(TrackingFrame, rightControllerPose);
                std::memcpy(bytes.data() + field, &nan, sizeof(nan));
                chunk.crc32 = BinarySessionWriter::crc32(bytes.data() + payload, 2 * stride);
                std::memcpy(bytes.data() + second, &chunk, sizeof(chunk));
                SessionChunkFooter footer{};
                std::memcpy(footer.chunkEndMagic, "CHND", 4);
                footer.chunkCrc32 = chunk.crc32;
                std::memcpy(bytes.data() + payload + 2 * stride, &footer, sizeof(footer));
            } else if (std::strcmp(fault, "crc") == 0) {
                bytes[payload] ^= 1;
            } else if (std::strcmp(fault, "timestamp") == 0) {
                ++chunk.timestampLastNs;
                std::memcpy(bytes.data() + second, &chunk, sizeof(chunk));
            } else {
                bytes.resize(bytes.size() - 1); // Incomplete footer is recoverable.
            }
            { std::ofstream out(fixture, std::ios::binary);
              out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
              if (!out) return fail("could not write suffix fault fixture"); }
            for (const auto budget : {storage, std::numeric_limits<std::uint64_t>::max()}) {
                const auto result = readBinarySessionFrames(fixture.string(), bytes.size(), budget);
                const bool tail = std::strcmp(fault, "tail") == 0;
                const char* cause = std::strcmp(fault, "semantic") == 0 ? "non-finite"
                    : std::strcmp(fault, "crc") == 0 ? "CRC" : "timestamp endpoints";
                if (result.ok != tail || result.droppedTrailingChunk != tail ||
                    !sameFrames(result.frames, prefix) || !result.identity.valid() ||
                    result.identity.trackingFormatVersion != version ||
                    result.identity.persistedFrameSize != stride ||
                    (tail ? (!result.error.empty() || result.diagnostics.size() != 1)
                          : result.error.find(cause) == std::string::npos)) {
                    return fail("reader returned a rejected suffix or changed tail/CRC/timestamp semantics");
                }
                ReplayTrackingSource replay;
                if (!replay.load(path)) return fail("rollback replacement control failed");
                if (replay.load(fixture.string(), bytes.size(), budget) != tail ||
                    replay.frameCount() != (tail ? 2U : 0U) || replay.valid() != tail ||
                    replay.identity().valid() != tail || (!tail && replay.nextSample())) {
                    return fail("replay adopted a failed reader prefix or lost recovered-tail readiness");
                }
                if (tail) {
                    for (const auto& expected : prefix) {
                        const auto sample = replay.nextSample(false);
                        if (!sample || std::memcmp(&sample->frame, &expected, sizeof(expected)) != 0) {
                            return fail("replay changed a recovered legacy or current prefix");
                        }
                    }
                    if (replay.nextSample(false)) return fail("replay exposed an unverified trailing chunk");
                }
            }
            if (replay_clock_fixture::bytes(fixture) != bytes) return fail("rollback read changed bytes");
        }
    }
    if (replay_clock_fixture::bytes(path) != original) return fail("rollback changed original recording");
    std::puts("decoded publication: v1/v2/v3 bounded/unrestricted semantic/CRC/timestamp/tail PASS");
    return true;
}

bool checkReplaySource(const std::string& path) {
    mdojo::ReplayTrackingSource replay;
    if (!replay.load(path)) return fail("replay source did not load generated session");
    if (replay.frameCount() != 4) return fail("replay source frame count mismatch");

    for (std::uint64_t i = 0; i < 12; ++i) {
        const auto sample = replay.nextSample();
        if (!sample) return fail("looping replay ended unexpectedly");
        if (sample->frame.frameIndex != (i % 4)) return fail("replay source did not loop in order");
        if (sample->beginsNewLoop != (i != 0 && i % 4 == 0)) {
            return fail("wrap marker must name only the first frame of each repeated pass");
        }
        if (!near(sample->simulationTimeSeconds, static_cast<double>(i) / 90.0)) {
            return fail("replay source simulation time was not monotonic across loop");
        }
    }
    return true;
}

bool checkReplaySourceOnce(const std::string& path) {
    mdojo::ReplayTrackingSource replay;
    if (!replay.load(path)) return fail("one-shot replay source did not load generated session");

    for (std::uint64_t i = 0; i < 4; ++i) {
        const auto sample = replay.nextSample(false);
        if (!sample) return fail("one-shot replay ended before its final sample");
        if (sample->frame.frameIndex != i) return fail("one-shot replay order mismatch");
        if (sample->beginsNewLoop) return fail("finite replay invented a loop boundary");
        if (replay.exhausted() != (i == 3)) return fail("one-shot exhaustion timing mismatch");
    }
    if (replay.nextSample(false)) return fail("one-shot replay returned data after exhaustion");
    return true;
}

bool checkLoopMarkersForShortRecordings(const std::filesystem::path& outDir) {
    for (const std::size_t count : {std::size_t(1), std::size_t(2)}) {
        const std::string path = replay_clock_fixture::write(
            outDir / (count == 1 ? "single-frame" : "duplicate-frames"),
            std::vector<double>(count, 0.0));
        mdojo::ReplayTrackingSource replay;
        if (path.empty() || !replay.load(path)) return fail("could not load short loop fixture");
        for (std::size_t i = 0; i < count * 3; ++i) {
            const auto sample = replay.nextSample();
            if (!sample || sample->frame.frameIndex != i % count ||
                sample->beginsNewLoop != (i != 0 && i % count == 0) || replay.exhausted()) {
                return fail("short/zero-span replay confused initial and repeated first frames");
            }
        }
    }
    return true;
}

bool checkReplayClockFailures(const std::filesystem::path& outDir,
                             const std::string& reloadPath) {
    for (const auto& fixture : replay_clock_fixture::cases()) {
        const auto reject = [&](const char* message) {
            std::fprintf(stderr, "replay clock fixture: %s\n", fixture.name);
            return fail(message);
        };
        const std::string path = replay_clock_fixture::write(
            outDir / fixture.name, fixture.sourceTimes);
        if (path.empty() || !mdojo::readBinarySessionFrames(path).ok) {
            return reject("clock fixture must be valid canonical binary evidence");
        }
        const std::string original = replay_clock_fixture::bytes(path);
        mdojo::ReplayTrackingSource replay;
        const bool expectedLoaded = !fixture.acceptedTimes.empty();
        if (replay.load(path) != expectedLoaded || replay.valid() != expectedLoaded ||
            replay.identity().valid() != expectedLoaded ||
            replay.frameCount() != (expectedLoaded ? fixture.sourceTimes.size() : 0)) {
            return reject("replay timeline admission published incorrect readiness/identity");
        }
        const auto identity = replay.identity();
        for (std::size_t i = 0; i < fixture.acceptedTimes.size(); ++i) {
            const auto sample = replay.nextSample();
            const std::size_t index = i % fixture.sourceTimes.size();
            if (!sample || sample->simulationTimeSeconds != fixture.acceptedTimes[i] ||
                !replay_clock_fixture::retainsSource(sample->frame, index, fixture.sourceTimes[index]) ||
                replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None ||
                replay.exhausted()) {
                return reject("replay changed source payload or rejected a representable instant");
            }
        }
        for (unsigned attempt = 0; attempt < 3; ++attempt) {
            // Selecting finite playback after a fault must not clear its latch.
            if (replay.nextSample(attempt != 1) || replay.playbackFailure() != fixture.failure ||
                replay.cursor() != fixture.cursorAtFailure || replay.exhausted() ||
                replay.valid() != expectedLoaded ||
                replay.frameCount() != (expectedLoaded ? fixture.sourceTimes.size() : 0) ||
                replay.identity().sessionId != identity.sessionId ||
                replay.identity().trackingFormatVersion != identity.trackingFormatVersion ||
                replay.identity().persistedFrameSize != identity.persistedFrameSize) {
                return reject("clock failure was not latched without cursor/identity publication");
            }
        }
        if (fixture.failure == mdojo::ReplayPlaybackFailure::LoopDurationUnrepresentable) {
            // An unavailable padded period cannot invalidate finite playback.
            if (!replay.load(path)) return reject("could not reload finite-only recording");
            for (std::size_t i = 0; i < fixture.sourceTimes.size(); ++i) {
                const auto sample = replay.nextSample(false);
                if (!sample || sample->simulationTimeSeconds != fixture.acceptedTimes[i] ||
                    replay.exhausted() != (i + 1 == fixture.sourceTimes.size())) {
                    return reject("unrepresentable loop period broke first-pass/finite completion");
                }
            }
            if (replay.nextSample(false) || !replay.exhausted() ||
                replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None) {
                return reject("finite completion became a playback fault");
            }
        }
        if (!replay.load(reloadPath) || !replay.valid() || replay.exhausted() ||
            replay.cursor() != 0 || replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None ||
            !replay.nextSample(false) || replay_clock_fixture::bytes(path) != original) {
            return reject("successful reload did not clear failure or replay rewrote its evidence");
        }
    }
    return true;
}

bool checkDuplicateSourceTimesRemainPlayable(const std::filesystem::path& outDir) {
    const std::vector<double> times{0.0, 0.0, 1.0};
    const std::string path = replay_clock_fixture::write(outDir / "duplicate-times", times);
    mdojo::ReplayTrackingSource replay;
    if (path.empty() || !replay.load(path)) return fail("could not load duplicate-time recording");
    const double expected[] = {0.0, 0.0, 1.0, 1.5, 1.5, 2.5};
    for (std::size_t i = 0; i < 6; ++i) {
        const auto sample = replay.nextSample();
        if (!sample || sample->simulationTimeSeconds != expected[i] ||
            !replay_clock_fixture::retainsSource(sample->frame, i % times.size(), times[i % times.size()]) ||
            replay.playbackFailure() != mdojo::ReplayPlaybackFailure::None || replay.exhausted()) {
            return fail("genuine duplicate source timestamps became a playback precision fault");
        }
    }
    return true;
}

bool checkTrackingPipelineReplay(const std::string& path) {
    mdojo::TrackingPipelineConfig replayConfig;
    replayConfig.replayPath = path;
    mdojo::TrackingPipeline pipeline(replayConfig);
    if (!pipeline.replaying()) return fail("tracking pipeline did not enter replay mode");
    if (pipeline.startupSource() != mdojo::TrackingStartupSource::Replay ||
        std::string(mdojo::trackingStartupSourceName(pipeline.startupSource())) != "replay") {
        return fail("tracking pipeline replay startup source mismatch");
    }
    if (pipeline.replayFrameCount() != 4) return fail("pipeline replay frame count mismatch");
    if (pipeline.beginRecording("/tmp/mdojo_replay_should_not_record").status !=
        mdojo::TrackingPipeline::RecordingStartStatus::ReplayReadOnly) {
        return fail("replay pipeline should not begin a new recording");
    }

    for (std::uint64_t i = 0; i < 12; ++i) {
        const mdojo::TrackingPipeline::CaptureResult result =
            pipeline.capture(static_cast<double>(i) / 90.0);
        const auto* capture = std::get_if<mdojo::TrackingPipeline::TrackingSample>(&result);
        if (!capture) return fail("looping replay did not yield a tracking sample");
        if (capture->live) return fail("replay capture must not report live XR");
        if (capture->frame.frameIndex != (i % 4)) return fail("pipeline replay order mismatch");
        if (capture->replayLoopRestart != (i != 0 && i % 4 == 0) ||
            capture->acquisitionContinuityReset || capture->endAfterSample) {
            return fail("pipeline wrap metadata became acquisition reset or finite termination");
        }
        if (!near(capture->simulationTimeSeconds, static_cast<double>(i) / 90.0)) {
            return fail("pipeline replay simulation time mismatch");
        }
    }
    pipeline.shutdown();
    return true;
}

bool checkAcquisitionContinuityRoundTrip(const std::filesystem::path& outDir) {
    using namespace mdojo;
    std::vector<TrackingFrame> frames;
    for (std::uint64_t i = 0; i < 4; ++i) {
        auto frame = makeFrame(i);
        frame.acquisitionContinuity = static_cast<AcquisitionContinuity>(i % 3);
        frames.push_back(frame);
    }
    const std::string path = writeSession(outDir / "continuity-writer", frames);
    if (path.empty()) return fail("could not write v3 continuity recording");
    const auto original = replay_clock_fixture::bytes(path);
    const auto read = readBinarySessionFrames(path);
    if (!read.ok || read.identity.trackingFormatVersion != kTrackingFileVersion ||
        read.identity.persistedFrameSize != sizeof(TrackingFrame) || !sameFrames(read.frames, frames)) {
        return fail("v3 writer/reader did not preserve continuity values");
    }
    TrackingPipelineConfig config;
    config.replayPath = path;
    config.replayOnce = true;
    TrackingPipeline pipeline(config);
    if (!pipeline.replaying()) return fail("v3 continuity replay failed to load");
    for (const auto& frame : frames) {
        const auto result = pipeline.capture(frame.appTimeSeconds);
        const auto* sample = std::get_if<TrackingPipeline::TrackingSample>(&result);
        if (!sample || sample->frame.acquisitionContinuity != frame.acquisitionContinuity ||
            sample->acquisitionContinuityReset != (frame.acquisitionContinuity == AcquisitionContinuity::Reset)) {
            return fail("replay continuity reset did not match persisted edge");
        }
    }
    pipeline.shutdown();
    if (replay_clock_fixture::bytes(path) != original) return fail("continuity replay changed recording");

    frames[1].acquisitionContinuity = static_cast<AcquisitionContinuity>(3);
    const auto invalid = outDir / "invalid-continuity.mdojoxr";
    if (!writeIdentityFixture(invalid, frames, kTrackingFileVersion, read.identity.sessionId, 2))
        return fail("could not write invalid continuity fixture");
    const auto invalidBytes = replay_clock_fixture::bytes(invalid);
    const auto rejected = readBinarySessionFrames(invalid.string());
    ReplayTrackingSource replay;
    if (rejected.ok || rejected.error.find("unknown acquisition continuity evidence") == std::string::npos ||
        replay.load(invalid.string()) || replay.valid() ||
        replay_clock_fixture::bytes(invalid) != invalidBytes) {
        return fail("invalid persisted continuity was admitted or recording changed");
    }
    return true;
}

bool checkTrackingPipelineReplayOnce(const std::string& path) {
    mdojo::TrackingPipelineConfig replayOnceConfig;
    replayOnceConfig.replayPath = path;
    replayOnceConfig.replayOnce = true;
    mdojo::TrackingPipeline pipeline(replayOnceConfig);
    if (!pipeline.replaying()) return fail("replay-once pipeline did not enter replay mode");

    for (std::uint64_t i = 0; i < 4; ++i) {
        const mdojo::TrackingPipeline::CaptureResult result =
            pipeline.capture(static_cast<double>(i) / 90.0);
        const auto* capture = std::get_if<mdojo::TrackingPipeline::TrackingSample>(&result);
        if (!capture || capture->frame.frameIndex != i) {
            return fail("replay-once pipeline order mismatch");
        }
        if (capture->replayLoopRestart || capture->acquisitionContinuityReset) {
            return fail("finite replay invented pose-origin or loop metadata");
        }
        if (capture->endAfterSample.has_value() != (i == 3)) {
            return fail("replay-once final-sample boundary mismatch");
        }
    }
    const mdojo::TrackingPipeline::CaptureResult afterComplete =
        pipeline.capture(10.0);
    const auto* end = std::get_if<mdojo::TrackingPipeline::TrackingEnd>(&afterComplete);
    if (!end || end->reason != mdojo::TrackingPipeline::CaptureEndReason::ReplayExhausted) {
        return fail("post-completion capture did not report replay end");
    }
    pipeline.shutdown();
    return true;
}

bool checkOptions(const std::string& path) {
    char arg0[] = "mdojoxr";
    char arg1[] = "--replay=/tmp/session.mdojoxr";
    char arg2[] = "--replay-once";
    char* argv[] = {arg0, arg1, arg2};
    const mdojo::AppOptions options = mdojo::parseOptions(3, argv);
    if (options.replayPath != "/tmp/session.mdojoxr") return fail("options replay path mismatch");
    if (options.recordingPolicy != mdojo::RecordingPolicy::Disabled) {
        return fail("options replay should disable recording by default");
    }
    if (!options.replayOnce) return fail("options replay-once flag mismatch");
    (void)path;
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    // Keep the new admission seam runnable without unrelated replay/CLI cases.
    const bool byteAdmissionOnly = argc == 3 &&
        std::string(argv[2]) == "--byte-admission-only";
    const bool recordingIdentityOnly = argc == 3 &&
        std::string(argv[2]) == "--recording-identity-only";
    const bool decodedStorageOnly = argc == 3 &&
        std::string(argv[2]) == "--decoded-storage-only";
    if (argc > 3 || (argc == 3 && !byteAdmissionOnly && !recordingIdentityOnly && !decodedStorageOnly)) {
        fail("usage: replay_tracking_contract [output-dir [--byte-admission-only|--recording-identity-only|--decoded-storage-only]]");
        return 1;
    }
    const std::filesystem::path outDir =
        argc > 1 ? std::filesystem::path(argv[1])
                 : std::filesystem::temp_directory_path() / "mdojo_replay_tracking_contract";

    const std::string path = writeFixtureSession(outDir / "session");
    if (path.empty()) {
        fail("could not write fixture session");
        return 1;
    }

    if (recordingIdentityOnly) return checkRecordingIdentityAdmission(path, outDir) ? 0 : 1;
    if (decodedStorageOnly) return checkDecodedStorageAdmission(path, outDir) &&
        checkDecodedChunkPublication(path, outDir) ? 0 : 1;
    if (!checkByteBudgetAdmission(path, outDir) || !checkByteBudgetReplacement(path)) return 1;
    if (byteAdmissionOnly) return 0;
    if (!checkRecordingIdentityAdmission(path, outDir)) return 1;
    if (!checkDecodedStorageAdmission(path, outDir) || !checkDecodedChunkPublication(path, outDir)) return 1;
    if (!checkAcquisitionContinuityRoundTrip(outDir)) return 1;

    if (!checkReader(path)) return 1;
    if (!checkTruncatedTail(path, outDir / "truncated_tail.mdojoxr")) return 1;
    if (!checkCorruptedChunk(path, outDir / "corrupted_chunk.mdojoxr")) return 1;
    if (!checkChunkTimestampEndpoints(path, outDir)) return 1;
    if (!checkSemanticFrameRejection(outDir / "semantic_invalid")) return 1;
    if (!checkReplaySource(path)) return 1;
    if (!checkReplaySourceOnce(path)) return 1;
    if (!checkLoopMarkersForShortRecordings(outDir / "loop-markers")) return 1;
    if (!checkReplayClockFailures(outDir / "clock-failures", path)) return 1;
    if (!checkDuplicateSourceTimesRemainPlayable(outDir / "clock-failures")) return 1;
    if (!checkTrackingPipelineReplay(path)) return 1;
    if (!checkTrackingPipelineReplayOnce(path)) return 1;
    if (!checkOptions(path)) return 1;

    std::printf("replay tracking contract ok\n");
    return 0;
}

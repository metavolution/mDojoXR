#pragma once

// Verified reader for mDojoXR tracking sessions.
// This is the inverse of BinarySessionWriter for the append-only tracking
// format: current frames are read directly, historical v1/v2 152-/160-byte prefixes
// are zero-extended into the current TrackingFrame, verified chunks are returned,
// a truncated trailing chunk is dropped,
// and CRC/magic/version mismatches fail loudly. Complete nonempty chunks
// must bind their header timestamps to the first/last raw frame timestamps;
// this does not require source clocks to be monotonic.
// Reads require a seekable file and stop at its initial byte extent. Chunk
// storage is allocated only when that extent contains its payload and footer.
// Concurrent in-place modification is not an atomic file snapshot.
// Missing bytes in that initial extent recover as a dropped tail; unexpected
// failures reading bytes within the extent fail the session.

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "tracking/ReplayRecordingIdentity.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct BinarySessionReadResult {
    bool ok = false;
    bool droppedTrailingChunk = false;
    std::string error;
    std::vector<std::string> diagnostics;
    ReplayRecordingIdentity identity{};
    // Returned frames contain complete validated chunks only, even on failure.
    // Replay must still reject a failed result rather than replay this prefix.
    std::vector<TrackingFrame> frames;
};

// The caller owns resource policy. Reject an initial file extent greater than
// maxBytes before reading a header or allocating chunk/frame storage. Equality
// is admitted; this never truncates an oversized recording into a valid prefix.
// maxDecodedFrameBytes admits the sole decoded output buffer before decoding.
// A limit below UINT64_MAX enables a metadata-only pass and one reservation;
// retained frame capacity is also checked. Each chunk is decoded into an
// uncommitted suffix, removed on failure before the result can return/move.
// Defaults preserve unrestricted direct inspection. This excludes allocator,
// stream and diagnostic overhead and is not a whole-process/RSS limit.
BinarySessionReadResult readBinarySessionFrames(
    const std::string& path,
    std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max(),
    std::uint64_t maxDecodedFrameBytes = std::numeric_limits<std::uint64_t>::max());

}  // namespace mdojo

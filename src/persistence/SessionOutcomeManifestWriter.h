#pragma once

// Session outcome manifest — a compact commit receipt for one completed
// recorder-backed result. The four per-recording sidecars remain independent
// truths with their own schemas; this document only says that they were all
// published for the same finalized recording and under the exact schemas this
// runtime emitted. It is deliberately written last by SessionOutcome, after
// each sidecar's atomic publication succeeds. It does not duplicate summaries,
// lifecycle finalization, optional evidence, or career progression.

#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <string>
#include <system_error>

#include "persistence/BoundedFormat.h"
#include "persistence/SessionArtifactSchemas.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

// Reusing artifact paths starts a new publication, even if recording identity
// and frame count are unchanged. Retire the previous commit receipt before
// replacing any member; otherwise a failed fan-out leaves a stale receipt
// apparently committing a mixture of old and new documents.
[[nodiscard]] inline bool invalidateSessionOutcomeManifest(const std::string& path) noexcept {
    try {
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(path, ec);
        if (ec == std::errc::no_such_file_or_directory) return true;
        if (!ec && status.type() == std::filesystem::file_type::not_found) return true;
        if (!ec && std::filesystem::is_directory(status)) {
            // A malformed destination is not permission to delete a directory.
            std::fprintf(stderr, "[mdojoxr] outcome receipt invalidation blocked by directory: %s\n",
                         path.c_str());
            return false;
        }
        if (!ec) std::filesystem::remove(path, ec);
        if (!ec) return true;
        std::fprintf(stderr, "[mdojoxr] outcome receipt invalidation failed: %s (%s:%d)\n",
                     path.c_str(), ec.category().name(), ec.value());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[mdojoxr] outcome receipt invalidation threw: %s (%s)\n",
                     path.c_str(), error.what());
    } catch (...) {
        std::fprintf(stderr, "[mdojoxr] outcome receipt invalidation threw: %s (unknown exception)\n",
                     path.c_str());
    }
    return false;
}

inline std::string sessionOutcomeManifestJson(uint64_t recordingSessionId, uint32_t frames,
                                              bool* ok = nullptr) {
    char buf[640];
    const bool fit = formatInto(buf, sizeof(buf),
        "{\n"
        "  \"schema\": \"%s\",\n"
        "  \"recordingSessionId\": %llu,\n"
        "  \"frames\": %u,\n"
        "  \"artifacts\": {\n"
        "    \"combat\": \"%s\",\n"
        "    \"movement\": \"%s\",\n"
        "    \"achievements\": \"%s\",\n"
        "    \"context\": \"%s\"\n"
        "  }\n"
        "}\n",
        kSessionOutcomeSchema,
        static_cast<unsigned long long>(recordingSessionId), frames,
        kCombatSummarySchema, kMovementSummarySchema, kAchievementsSchema,
        kSessionRunContextSchema);
    if (ok) *ok = fit;
    return std::string(buf);
}

inline bool writeSessionOutcomeManifest(const std::string& path,
                                        uint64_t recordingSessionId, uint32_t frames) {
    bool fit = true;
    const std::string json = sessionOutcomeManifestJson(recordingSessionId, frames, &fit);
    return fit && writeSidecarText(path, json);
}

}  // namespace mdojo

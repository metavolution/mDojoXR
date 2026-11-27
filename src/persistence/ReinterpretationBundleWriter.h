#pragma once

// Durable review-only output for replaying historical canonical evidence
// through the current runtime. This is intentionally *not* an originating
// session outcome: it never writes beside the source recording, never updates
// career.json, and publishes bundle.json last as a commit receipt.

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#include "gameplay/GameplayDerivationProvenance.h"
#include "movement/MovementDerivationProvenance.h"
#include "persistence/AchievementsWriter.h"
#include "persistence/CombatSummaryWriter.h"
#include "persistence/MovementSummaryWriter.h"
#include "persistence/SessionRunContextWriter.h"
#include "session/SessionRunContext.h"
#include "tracking/ReplayRecordingIdentity.h"

namespace mdojo {

inline constexpr const char* kReinterpretationBundleSchema =
    "mdojoxr.reinterpretationBundle.v1";

struct ReinterpretationBundleInput {
    std::string sessionDir;
    ReplayRecordingIdentity replayIdentity{};
    SessionSummary combat{};
    MovementSummary movement{};
    AchievementSet achievements{};
    SessionRunContext context{};
};

struct ReinterpretationBundleResult {
    bool written = false;
    std::string directory;
    std::string manifestPath;
    std::string digestHex;
};

inline uint64_t reinterpretationFnv1a(uint64_t hash, const std::string& text) noexcept {
    constexpr uint64_t kPrime = 1099511628211ull;
    for (unsigned char c : text) {
        hash ^= static_cast<uint64_t>(c);
        hash *= kPrime;
    }
    return hash;
}

inline std::string reinterpretationDigestHex(uint64_t hash) {
    char text[17]{};
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
    return text;
}

inline ReinterpretationBundleResult writeReinterpretationBundle(
    const ReinterpretationBundleInput& in) {
    ReinterpretationBundleResult out;
    if (!in.replayIdentity.valid() ||
        in.context.interpretationKind != SessionInterpretationKind::CurrentRuntimeReinterpretation ||
        in.context.gameplayDerivationRevision != kGameplayDerivationRevision ||
        in.context.movementDerivationRevision != kMovementDerivationRevision) {
        return out;
    }

    bool combatOk = true;
    bool movementOk = true;
    bool contextOk = true;
    const std::string combatJson = combatSummaryJson(
        in.combat, &combatOk, in.replayIdentity.sessionId);
    const std::string movementJson = movementSummaryJson(
        in.movement, &movementOk, in.replayIdentity.sessionId);
    const std::string achievements = achievementsJson(
        in.achievements, in.replayIdentity.sessionId);
    const std::string contextJson = sessionRunContextJson(
        in.context, &contextOk, in.replayIdentity.sessionId);
    if (!combatOk || !movementOk || !contextOk) return out;

    uint64_t digest = 1469598103934665603ull;
    digest = reinterpretationFnv1a(digest, combatJson);
    digest = reinterpretationFnv1a(digest, movementJson);
    digest = reinterpretationFnv1a(digest, achievements);
    digest = reinterpretationFnv1a(digest, contextJson);
    out.digestHex = reinterpretationDigestHex(digest);

    const std::filesystem::path dir = std::filesystem::path(in.sessionDir) /
        "reinterpretations" /
        ("session_" + std::to_string(in.replayIdentity.sessionId) + "_" + out.digestHex);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return out;

    const std::filesystem::path combatPath = dir / "combat.json";
    const std::filesystem::path movementPath = dir / "movement.json";
    const std::filesystem::path achievementsPath = dir / "achievements.json";
    const std::filesystem::path contextPath = dir / "context.json";
    const std::filesystem::path manifestPath = dir / "bundle.json";

    if (!writeSidecarText(combatPath.string(), combatJson) ||
        !writeSidecarText(movementPath.string(), movementJson) ||
        !writeSidecarText(achievementsPath.string(), achievements) ||
        !writeSidecarText(contextPath.string(), contextJson)) {
        return out;
    }

    char manifest[1536];
    const bool manifestFits = formatInto(manifest, sizeof(manifest),
        "{\n"
        "  \"schema\": \"%s\",\n"
        "  \"interpretationKind\": \"%s\",\n"
        "  \"bundleDigest\": \"%s\",\n"
        "  \"rawRecordingSessionId\": %llu,\n"
        "  \"rawTrackingFormatVersion\": %u,\n"
        "  \"rawPersistedFrameSize\": %u,\n"
        "  \"gameplayDerivationRevision\": %u,\n"
        "  \"gameplayDerivationRevisionName\": \"%s\",\n"
        "  \"movementDerivationRevision\": %u,\n"
        "  \"movementDerivationRevisionName\": \"%s\",\n"
        "  \"completedSessionSteps\": %u,\n"
        "  \"artifacts\": {\n"
        "    \"combat\": \"combat.json\",\n"
        "    \"movement\": \"movement.json\",\n"
        "    \"achievements\": \"achievements.json\",\n"
        "    \"context\": \"context.json\"\n"
        "  },\n"
        "  \"originatingArtifactsModified\": false,\n"
        "  \"careerModified\": false\n"
        "}\n",
        kReinterpretationBundleSchema,
        sessionInterpretationKindName(in.context.interpretationKind),
        out.digestHex.c_str(),
        static_cast<unsigned long long>(in.replayIdentity.sessionId),
        in.replayIdentity.trackingFormatVersion,
        in.replayIdentity.persistedFrameSize,
        kGameplayDerivationRevision,
        kGameplayDerivationRevisionName,
        kMovementDerivationRevision,
        kMovementDerivationRevisionName,
        in.combat.frames);
    if (!manifestFits || !writeSidecarText(manifestPath.string(), manifest)) return out;

    out.written = true;
    out.directory = dir.string();
    out.manifestPath = manifestPath.string();
    return out;
}

}  // namespace mdojo

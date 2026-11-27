#pragma once
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <nlohmann/json.hpp>
#include "app/Room03mSelection.h"
#include "render/procedural2A/Room03mFacts.h"

namespace mdojo {
inline bool room03mCanonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64) return false;
    for (char c : value)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    return true;
}
inline bool room03mCodeResidencyValid(const Room03mFacts& f) noexcept {
    if (!f.codeResidency) return true; // Legacy facts make no residency claim.
    const auto selection = lookupRoom03mSelection(f.uri);
    if (!selection || f.uri == "room03m") return false;
    const bool shared = selection->columnFlow != Room03mColumnFlow::Uniform;
    const auto& residency = *f.codeResidency;
    return residency.mode == (shared ? Room03mCodeReplayMode::SharedPanelScene
                                    : Room03mCodeReplayMode::SeparateFrameScenes) &&
           residency.residentCodeMeshes != 0 &&
           residency.residentCodeMeshes == (shared ? 1u : f.codeFrameCount);
}
inline bool room03mFactsValid(const Room03mFacts& f) noexcept {
    if (!room03mCycleMultiplier(f.uri) || f.uri == "room03m" ||
        !room03mCanonicalSha256(f.recipeSha256) ||
        !room03mCanonicalSha256(f.modulesSha256) || !room03mCanonicalSha256(f.budgetSha256) ||
        !room03mCanonicalSha256(f.layoutSha256) || !room03mCanonicalSha256(f.outputSha256) ||
        !room03mCanonicalSha256(f.animationSha256) || f.codeFrameCount < 2 ||
        f.codeFrameCount > 64 || !std::isfinite(f.framesPerSecond) ||
        f.framesPerSecond <= 0 || f.framesPerSecond > 120 ||
        f.textureSha256.size() < f.codeFrameCount || !f.uniqueTriangles ||
        !f.expandedTriangles || f.expandedTriangles > f.uniqueTriangles ||
        f.instances <= f.codeFrameCount || f.materials <= f.codeFrameCount ||
        !f.textureBytes || !f.transientBytes || !f.work ||
        !f.architectureBatches || !f.maxCodeBatches ||
        std::uint64_t(f.residentCodeBatches) < std::uint64_t(f.maxCodeBatches) + f.codeFrameCount - 1 ||
        std::uint64_t(f.activeReplayItems) < std::uint64_t(f.architectureBatches) + f.maxCodeBatches ||
        f.activeReplayItems > f.replayItemLimit || !room03mCodeResidencyValid(f)) return false;
    for (const auto& hash : f.textureSha256) if (!room03mCanonicalSha256(hash)) return false;
    return true;
}
inline nlohmann::json room03mFactsJson(const Room03mFacts& f) {
    if (!room03mCodeResidencyValid(f))
        throw std::invalid_argument("Room03m native code residency mismatch");
    nlohmann::json result = {{"schema",f.codeResidency
            ? "mdojoxr.room03m.generation.v2" : "mdojoxr.room03m.generation.v1"},
        {"recipeSha256",f.recipeSha256},{"modulesSha256",f.modulesSha256},
        {"budgetSha256",f.budgetSha256},{"layoutSha256",f.layoutSha256},
        {"outputSha256",f.outputSha256},{"animationSha256",f.animationSha256},
        {"textureSha256",f.textureSha256},
        {"cpu",{{"uniqueTriangles",f.uniqueTriangles},{"expandedTriangles",f.expandedTriangles},
            {"instances",f.instances},{"textureBytes",f.textureBytes},{"transientBytes",f.transientBytes},
            {"work",f.work},{"materials",f.materials},{"codeFrameCount",f.codeFrameCount},
            {"framesPerSecond",f.framesPerSecond}}},
        {"native",{{"architectureBatches",f.architectureBatches},{"maxCodeBatches",f.maxCodeBatches},
            {"residentCodeBatches",f.residentCodeBatches},{"activeReplayItems",f.activeReplayItems},
            {"replayItemLimit",f.replayItemLimit},
            {"scope","environment-pre-cull-main-pass-per-eye-including-owned-floor"}}}};
    if (f.codeResidency) {
        result["native"]["codeReplayMode"] =
            f.codeResidency->mode == Room03mCodeReplayMode::SharedPanelScene
                ? "shared-panel-scene" : "separate-frame-scenes";
        result["native"]["residentCodeMeshes"] = f.codeResidency->residentCodeMeshes;
    }
    return result;
}
} // namespace mdojo

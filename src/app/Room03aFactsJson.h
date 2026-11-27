#pragma once
#include <nlohmann/json.hpp>
#include "render/procedural2A/Room03aFacts.h"

namespace mdojo {
inline nlohmann::json room03aFactsJson(const Room03aFacts&f) {
    return {{"schema","mdojoxr.room03a.generation.v1"},
        {"recipeSha256",f.recipeSha256},{"modulesSha256",f.modulesSha256},
        {"budgetSha256",f.budgetSha256},{"layoutSha256",f.layoutSha256},
        {"outputSha256",f.outputSha256},{"animationSha256",f.animationSha256},
        {"textureSha256",f.textureSha256},
        {"cpu",{{"uniqueTriangles",f.uniqueTriangles},{"expandedTriangles",f.expandedTriangles},
            {"instances",f.instances},{"textureBytes",f.textureBytes},{"transientBytes",f.transientBytes},
            {"work",f.work},{"nodes",f.nodes},{"edges",f.edges},{"materials",f.materials},
            {"dynamicInstances",f.dynamicInstances},{"requestedFeatures",f.requestedFeatures},
            {"admittedFeatures",f.admittedFeatures},{"saturated",f.saturated}}},
        {"native",{{"staticBatches",f.staticBatches},{"dynamicBatches",f.dynamicBatches},
            {"replayItems",f.replayItems},{"replayItemLimit",f.replayItemLimit},
            {"scope","environment-pre-cull-main-pass-per-eye-including-floor"}}}};
}
} // namespace mdojo

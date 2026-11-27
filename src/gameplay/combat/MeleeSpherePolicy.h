#pragma once

namespace mdojo {

// Plain interpretation values shared by collision, presentation and provenance.
// A sphere is the current proxy; this policy does not describe rotating knives.
struct MeleeSpherePolicy {
    static constexpr const char* kName = "sphere-toi-v1";
    static constexpr float kBodyRadiusM = 0.207f;
    // Existing combined drone/head gameplay envelope, not anatomical head size.
    static constexpr float kHeadReachRadiusM = 0.28f;
    static constexpr float kTieFraction = 1.0e-5f;
};

}  // namespace mdojo

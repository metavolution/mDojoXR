#pragma once

// Fixed modern response policy. Keep units and review identity beside the
// parameters; platform roots do not select different hidden physics defaults.
namespace mdojo {

struct SaberImpactPolicy {
    static constexpr const char* kName = "moving-surface-v1";
    static constexpr float kRestitution = 0.95f;
    static constexpr float kBoltMassKg = 0.01f;  // virtual projectile, not a hand mass
    static constexpr float kClosingToleranceMps = 0.0001f;
    static constexpr float kSeparationM = 0.0002f;  // numerical slop, not forgiveness
    static constexpr bool kFriendlyReturnImmune = true;
    static constexpr unsigned kMaxBladeImpulsesPerStep = 1;
};

}  // namespace mdojo

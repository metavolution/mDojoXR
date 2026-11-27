#include <cstdio>
#include <cmath>
#include <limits>
#include <iterator>

#include "app/GameModeResolver.h"
#include "app/GameSystemSpecResolver.h"
#include "gameplay/GameSystemFactory.h"
#include "render/procedural/Room02sRecipe.h"
#include "gameplay/SimpleDojoMode.h"
#include "gameplay/immortal/MeTaImmOrTaLSystem.h"
#include "gameplay/wellness/FlowGuideMode.h"

// Contract for the mode-selection -> resolved-spec -> construction seams:
//   - each mode flag resolves to, and constructs, its own concrete system;
//   - the default (no mode flag) is the basic free-play system;
//   - a --metaimmortal/--wellness conflict resolves deterministically to
//     MetaImmortal rather than silently dropping one flag — this is the
//     regression test for the bug the explicit GameMode resolution seam
//     was written to close.
//
// This does not assert on the stderr conflict warning's text — capturing
// stdio streams would add real complexity for a debug-only message; the
// resolved *behavior* (which system actually gets built) is the contract
// that matters and is what this file checks.

namespace {

using mdojo::AppOptions;
using mdojo::FlowGuideMode;
using mdojo::GameMode;
using mdojo::MeTaImmOrTaLSystem;
using mdojo::SimpleDojoMode;

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

bool checkGlobalDoubleTurnSpeed() {
    for (auto mode : {GameMode::Basic, GameMode::MetaImmortal, GameMode::Wellness}) {
        for (auto room : {std::string_view{"assets/gltf/room01-complete.glb"}, mdojo::procedural::kRoom02s1Uri, mdojo::procedural::kRoom02s2Uri}) {
            AppOptions options;
            options.roomAsset = room;
            auto game = mdojo::makeGameSystem(mdojo::resolveGameSystemSpec(mode, options));
            mdojo::TrackingFrame raw{};
            raw.headsetTracked = raw.rightControllerTracked = 1;
            raw.headsetPose.position[1] = 1.7f;
            game->update(0, 1.f/72, 0, raw); // Acquire the ordinary room/target anchor first.
            if (mode == GameMode::Basic && game->practiceTargets().empty())
                return fail("Basic did not acquire its neutral target anchor");
            const auto targetBefore = mode == GameMode::Basic ? game->practiceTargets()[0].position : glm::vec3(0.f);
            for (int pass = 0; pass < 2; ++pass) {
                raw.rightController.thumbstickX = 1;
                for (int i = 0; i < 72; ++i) game->update((i + 1) / 72., 1.f/72, 1.f/72, raw);
                const glm::vec3 forward = glm::vec3(game->worldFromTracking() * glm::vec4(0,0,-1,0));
                if (std::abs(forward.x - 1.f) > .0001f ||
                    std::abs(forward.z) > .0001f)
                    return fail("global turn speed or reset persistence incorrect");
                if (mode == GameMode::Basic && pass == 0 && glm::length(game->practiceTargets()[0].position - targetBefore) > .0001f)
                    return fail("double-speed turning moved anchored targets");
                game->breakKinematicContinuity();
            }
        }
    }
    return true;
}

bool checkDefaultResolvesToBasic() {
    AppOptions o;
    if (mdojo::resolveGameMode(o) != GameMode::Basic) {
        return fail("no mode flags should resolve to GameMode::Basic");
    }
    auto game = mdojo::makeGameSystem(
        mdojo::resolveGameSystemSpec(mdojo::resolveGameMode(o, false), o));
    if (dynamic_cast<SimpleDojoMode*>(game.get()) == nullptr) {
        return fail("default options did not construct SimpleDojoMode");
    }
    return true;
}

bool checkMetaImmortalResolvesAndConstructs() {
    AppOptions o;
    o.metaImmortal = true;
    if (mdojo::resolveGameMode(o) != GameMode::MetaImmortal) {
        return fail("--metaimmortal did not resolve to GameMode::MetaImmortal");
    }
    auto game = mdojo::makeGameSystem(
        mdojo::resolveGameSystemSpec(mdojo::resolveGameMode(o, false), o));
    if (dynamic_cast<MeTaImmOrTaLSystem*>(game.get()) == nullptr) {
        return fail("--metaimmortal did not construct MeTaImmOrTaLSystem");
    }
    return true;
}

bool checkWellnessResolvesAndConstructs() {
    AppOptions o;
    o.wellness = true;
    if (mdojo::resolveGameMode(o) != GameMode::Wellness) {
        return fail("--wellness did not resolve to GameMode::Wellness");
    }
    auto game = mdojo::makeGameSystem(
        mdojo::resolveGameSystemSpec(mdojo::resolveGameMode(o, false), o));
    if (dynamic_cast<FlowGuideMode*>(game.get()) == nullptr) {
        return fail("--wellness did not construct FlowGuideMode");
    }
    return true;
}

// The regression case: both exclusive-mode flags set at once used to make
// --wellness vanish silently (see GameSystemFactory.h's history). It must
// still resolve deterministically — to MetaImmortal, by documented
// precedence — rather than crash, hang, or pick unpredictably.
bool checkConflictingFlagsResolveDeterministically() {
    AppOptions o;
    o.metaImmortal = true;
    o.wellness     = true;
    if (mdojo::resolveGameMode(o) != GameMode::MetaImmortal) {
        return fail("a --metaimmortal + --wellness conflict did not resolve to MetaImmortal");
    }
    // The composition layer resolves once and the factory consumes that resolved spec.
    const GameMode resolved = mdojo::resolveGameMode(o, false);
    auto game = mdojo::makeGameSystem(
        mdojo::resolveGameSystemSpec(resolved, o));
    if (dynamic_cast<MeTaImmOrTaLSystem*>(game.get()) == nullptr) {
        return fail("a --metaimmortal + --wellness conflict did not construct MeTaImmOrTaLSystem");
    }
    if (dynamic_cast<FlowGuideMode*>(game.get()) != nullptr) {
        return fail("a --metaimmortal + --wellness conflict unexpectedly constructed FlowGuideMode");
    }
    return true;
}

bool checkEffectiveTuningIsObservableAndClamped() {
    AppOptions o;
    const mdojo::SessionTuning requested{
        .reachEmphasis = -1.0f,
        .symmetryEmphasis = 0.5f,
        .smoothnessEmphasis = 2.0f,
    };
    auto game = mdojo::makeGameSystem(
        mdojo::resolveGameSystemSpec(mdojo::resolveGameMode(o, false), o, requested));
    const mdojo::SessionTuning& effective = game->sessionTuning();
    if (effective.reachEmphasis != 0.0f || effective.symmetryEmphasis != 0.5f ||
        effective.smoothnessEmphasis != 1.0f) {
        return fail("effective session tuning was not clamped/readable at the factory seam");
    }
    return true;
}

bool checkResolvedAndEffectiveTuningAgreeAcrossModes() {
    using Tuning = mdojo::SessionTuning;
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    const Tuning requests[] = {
        {}, {0.0f, 0.5f, 1.0f}, {-1.0f, 0.5f, 2.0f},
        {nan, 0.5f, 0.75f}, {0.25f, nan, 0.75f}, {0.25f, 0.5f, nan},
        {inf, 0.5f, 0.75f}, {0.25f, inf, 0.75f}, {0.25f, 0.5f, inf},
        {-inf, 0.5f, 0.75f}, {0.25f, -inf, 0.75f}, {0.25f, 0.5f, -inf},
        {nan, inf, -inf},
    };
    const Tuning expected[] = {
        {}, {0.0f, 0.5f, 1.0f}, {0.0f, 0.5f, 1.0f},
        {0.0f, 0.5f, 0.75f}, {0.25f, 0.0f, 0.75f}, {0.25f, 0.5f, 0.0f},
        {0.0f, 0.5f, 0.75f}, {0.25f, 0.0f, 0.75f}, {0.25f, 0.5f, 0.0f},
        {0.0f, 0.5f, 0.75f}, {0.25f, 0.0f, 0.75f}, {0.25f, 0.5f, 0.0f},
        {},
    };
    auto equal = [](const Tuning& a, const Tuning& b) {
        return std::isfinite(a.reachEmphasis) && std::isfinite(a.symmetryEmphasis) &&
            std::isfinite(a.smoothnessEmphasis) && a.reachEmphasis == b.reachEmphasis &&
            a.symmetryEmphasis == b.symmetryEmphasis && a.smoothnessEmphasis == b.smoothnessEmphasis;
    };
    for (const auto mode : {GameMode::Basic, GameMode::Wellness, GameMode::MetaImmortal}) {
        for (std::size_t i = 0; i < std::size(requests); ++i) {
            const AppOptions options;
            const auto spec = mdojo::resolveGameSystemSpec(mode, options, requests[i]);
            if (!equal(spec.tuning, expected[i])) {
                return fail("resolved spec retained invalid/raw tuning instead of effective bounded values");
            }
            auto game = mdojo::makeGameSystem(spec);
            if (!equal(game->sessionTuning(), spec.tuning)) {
                return fail("resolved spec and actual gameplay tuning disagree");
            }
            // Direct callers bypass the app resolver, so runtime admission
            // must independently enforce the same policy and replace old bias.
            game->setSessionTuning(Tuning{1.0f, 1.0f, 1.0f});
            game->setSessionTuning(requests[i]);
            if (!equal(game->sessionTuning(), expected[i])) {
                return fail("direct tuning admission left non-finite values or stale emphasis");
            }
            const auto effective = game->sessionTuning();
            game->setSessionTuning(effective);
            if (!equal(game->sessionTuning(), effective)) {
                return fail("effective tuning was not idempotent");
            }
        }
    }
    return true;
}

}  // namespace

int main() {
    bool ok = true;
    ok = checkGlobalDoubleTurnSpeed() && ok;
    ok = checkDefaultResolvesToBasic() && ok;
    ok = checkMetaImmortalResolvesAndConstructs() && ok;
    ok = checkWellnessResolvesAndConstructs() && ok;
    ok = checkConflictingFlagsResolveDeterministically() && ok;
    ok = checkEffectiveTuningIsObservableAndClamped() && ok;
    ok = checkResolvedAndEffectiveTuningAgreeAcrossModes() && ok;
    if (!ok) return 1;
    std::printf("game system factory contract ok\n");
    return 0;
}

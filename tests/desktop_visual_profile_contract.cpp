#include <cmath>
#include <cstdio>

#include "render/DojoDesktopVisualProfile.h"
#include "render/DojoSceneProfile.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool near(float actual, float expected) {
    return std::fabs(actual - expected) < 0.0001f;
}

}  // namespace

int main() {
    const mdojo::DojoDesktopVisualProfile profile = mdojo::dojoDesktopVisualProfile();
    if (!near(profile.exposure, 0.95f)) return fail("desktop exposure drifted");
    if (!near(profile.atmosphere.worldRadiance, 0.30f)) {
        return fail("dark-space atmospheric boundary drifted");
    }
    static_assert(sizeof(mdojo::DojoVisualProfile) < 4096,
                  "authored visual intent must remain safe for native host stacks");
    if (profile.lights.size() != 2) return fail("desktop rig must remain bounded to two lights");
    const auto& key = profile.lights[0];
    const auto& fill = profile.lights[1];
    if (!near(key.radiance, 3.6f) || !near(fill.radiance, 2.0f)) {
        return fail("calibrated direct-light strengths drifted");
    }
    if (!(fill.color.z > fill.color.y && fill.color.y > fill.color.x)) {
        return fail("fill must retain its blue-dominant cool-room response");
    }
    const mdojo::HexFloorParams deck = mdojo::dojoBaselineDeckParams();
    if (!near(deck.glowWidth, 0.042f) || !near(deck.glowColor.x, 0.20f) ||
        !near(deck.glowColor.y, 1.55f) || !near(deck.glowColor.z, 2.00f)) {
        return fail("desktop deck glow calibration drifted");
    }
    if (!(deck.tileColor.z > deck.tileColor.y && deck.tileColor.y > deck.tileColor.x) ||
        deck.glowColor.z > 2.0f) {
        return fail("desktop deck must remain cool and bounded");
    }
    std::printf("desktop visual profile contract ok\n");
    return 0;
}

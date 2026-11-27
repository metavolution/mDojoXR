#include <cmath>
#include <cstdio>
#include <limits>

#include "gameplay/combat/CombatArena.h"
#include "render/DojoMaterialPalette.h"
#include "render/DojoRenderState.h"

namespace {
bool ok = true;
void expect(bool value, const char* message) {
    if (!value) { ok = false; std::fprintf(stderr, "FAIL: %s\n", message); }
}

void checkFiniteVelocityNormalization() {
    using namespace mdojo;
    const float max = std::numeric_limits<float>::max();
    const glm::vec3 position(0.3f, 1.4f, -2.0f);
    const glm::vec3 velocities[] = {
        {max, 0, 0}, {0, -max, 0}, {0, 0, max},
        {max, -max, max}, {-max, max * 0.5f, -max * 0.25f},
    };
    for (const auto& velocity : velocities) {
        // Compute the reference independently in double: squaring float maxima
        // overflows a float norm but remains comfortably representable here.
        const double x = velocity.x, y = velocity.y, z = velocity.z;
        const double length = std::sqrt(x * x + y * y + z * z);
        const glm::dvec3 expected(x / length, y / length, z / length);
        const auto state = boltDrawState(position, velocity, true, 0.1875f, true);
        const glm::dvec3 actual(state.direction);
        expect(state.visible && state.hasTracer &&
                   std::isfinite(actual.x) && std::isfinite(actual.y) &&
                   std::isfinite(actual.z) &&
                   std::abs(glm::length(actual) - 1.0) < 1.0e-6 &&
                   glm::length(actual - expected) < 1.0e-6,
               "finite overflow velocity must produce the correct unit direction");
        const auto tracer = boltTracerDrawState(position, state);
        expect(tracer.visible && finiteSaberMatrix(tracer.model),
               "finite overflow velocity must produce a representable near-origin tracer");
        const auto& style = boltEnergyStyle(BoltEnergyBand::High);
        expect(state.energyBand == BoltEnergyBand::High &&
                   state.headRadiusM == style.headRadiusM &&
                   state.tailLengthM == style.tailLengthM && state.tracerRadiusM == 0.028f,
               "overflow normalization must preserve returned energy styling");
    }

    const float invalidValues[] = {std::numeric_limits<float>::quiet_NaN(),
                                   std::numeric_limits<float>::infinity(),
                                   -std::numeric_limits<float>::infinity()};
    for (int axis = 0; axis < 3; ++axis) {
        for (float invalid : invalidValues) {
            glm::vec3 badPosition = position;
            badPosition[axis] = invalid;
            glm::vec3 badVelocity(1, 2, 3);
            badVelocity[axis] = invalid;
            expect(!boltDrawState(badPosition, {1, 2, 3}, false, 0, false).visible &&
                       !boltDrawState(position, badVelocity, false, 0, false).visible,
                   "nonfinite position or velocity on any axis must reject the bolt");
        }
    }

    const glm::vec3 farPosition(1.0e8f, 0, 0);
    const auto farBolt = boltDrawState(farPosition, {max, 0, 0}, false, 0, false);
    expect(farBolt.visible && farBolt.hasTracer &&
               !boltTracerDrawState(farPosition, farBolt).visible,
           "an unrepresentable overflow-velocity tracer must not suppress its head");
}

void checkTracerProjection() {
    using namespace mdojo;
    const glm::vec3 position(0.3f, 1.4f, -2.0f);
    const auto moving = boltDrawState(position, {2.0f, 3.0f, -4.0f}, false, 0, false);
    const auto tracer = boltTracerDrawState(position, moving);
    const auto near = [](const glm::vec3& a, const glm::vec3& b) {
        return glm::length(a - b) < 1.0e-5f;
    };
    expect(moving.visible && moving.hasTracer && tracer.visible && finiteSaberMatrix(tracer.model),
           "ordinary bolt must admit a finite tracer and a visible head");
    expect(near(tracer.segment.tip, position) &&
           near(tracer.segment.base, position - moving.direction * moving.tailLengthM) &&
           near(glm::vec3(tracer.model * glm::vec4(0, -0.5f, 0, 1)), tracer.segment.base) &&
           near(glm::vec3(tracer.model * glm::vec4(0, 0.5f, 0, 1)), tracer.segment.tip),
           "tracer model endpoints must match the segment used for bounds");

    const auto stationary = boltDrawState(position, {}, true, 0, true);
    expect(stationary.visible && !boltTracerDrawState(position, stationary).visible,
           "stationary head must remain admitted without a fabricated tracer");

    const glm::vec3 farPosition(1.0e8f, 0, 0);
    const auto farBolt = boltDrawState(farPosition, {1, 0, 0}, false, 0, false);
    expect(farPosition - farBolt.direction * farBolt.tailLengthM == farPosition,
           "far-position fixture must actually collapse the tail in float arithmetic");
    expect(farBolt.visible && farBolt.hasTracer &&
               !boltTracerDrawState(farPosition, farBolt).visible,
           "collapsed tracer must reject without rejecting the head state");

    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    for (float invalid : {0.0f, -1.0f, infinity, nan}) {
        auto malformed = moving;
        malformed.tracerRadiusM = invalid;
        expect(!boltTracerDrawState(position, malformed).visible,
               "invalid tracer radius must reject");
        malformed = moving;
        malformed.tailLengthM = invalid;
        expect(!boltTracerDrawState(position, malformed).visible,
               "invalid tracer tail length must reject");
    }
    auto malformed = moving;
    malformed.direction.x = nan;
    expect(!boltTracerDrawState(position, malformed).visible &&
               !boltTracerDrawState({infinity, 0, 0}, moving).visible,
           "non-finite tracer segment must reject");
    malformed = moving;
    malformed.tailLengthM = std::numeric_limits<float>::max();
    expect(!boltTracerDrawState(position, malformed).visible,
           "overflowing tracer segment length must reject");
    expect(boltTracerDrawState(position, moving).visible,
           "ordinary tracer must recover after rejected projections");
}
}

int main() {
    using namespace mdojo;
    expect(std::abs(kBoltReferenceEnergyJ - 0.5f * SaberImpactPolicy::kBoltMassKg *
        CombatArena::kBoltSpeed * CombatArena::kBoltSpeed) < 1.0e-7f,
        "visual reference must describe the declared virtual projectile family");
    expect(returnedBoltEnergyBand(0, true) == BoltEnergyBand::Low,
           "measured zero energy is a valid low-energy return");
    expect(returnedBoltEnergyBand(0, false) == BoltEnergyBand::Unknown,
           "missing energy must not be measured low energy");
    expect(returnedBoltEnergyBand(0.0625f, true) == BoltEnergyBand::Normal &&
           returnedBoltEnergyBand(0.1875f, true) == BoltEnergyBand::High &&
           returnedBoltEnergyBand(0.375f, true) == BoltEnergyBand::Intense,
           "energy bin boundaries must be deterministic");
    expect(returnedBoltEnergyBand(kBoltReferenceEnergyJ, true) == BoltEnergyBand::Normal,
           "baseline projectile energy must have the normal return appearance");
    expect(returnedBoltEnergyBand(-1, true) == BoltEnergyBand::Unknown &&
           returnedBoltEnergyBand(std::numeric_limits<float>::quiet_NaN(), true) == BoltEnergyBand::Unknown &&
           returnedBoltEnergyBand(std::numeric_limits<float>::infinity(), true) == BoltEnergyBand::Unknown,
           "invalid energy must use the explicit unknown appearance");
    expect(returnedBoltEnergyBand(std::numeric_limits<float>::max(), true) == BoltEnergyBand::Intense,
           "finite extreme energy must select a bounded appearance without overflow");
    expect(boltEnergyMaterialIndex(static_cast<BoltEnergyBand>(255)) == 0,
           "invalid band must not index outside the palette");
    float lastBrightness = 0, lastHead = 0;
    for (std::size_t i = 1; i < kBoltEnergyMaterialCount; ++i) {
        const auto material = returnedBoltEnergyMaterial(static_cast<BoltEnergyBand>(i));
        const auto& style = boltEnergyStyle(static_cast<BoltEnergyBand>(i));
        const auto radiance = material.emissiveFactor * material.emissiveStrength;
        const float brightness = radiance.r + radiance.g + radiance.b;
        expect(material.unlit && material.alphaMode == mgfx::pbr::AlphaMode::Opaque,
               "return feedback must remain available without lighting/bloom/transparency");
        expect(brightness > lastBrightness && style.headRadiusM > lastHead &&
               style.headRadiusM <= 0.058f && style.tailLengthM <= 0.64f,
               "energy emphasis must be ordered and bounded");
        expect(radiance.b > radiance.r && radiance.g > radiance.r,
               "returned emission must remain cool and distinct from hostile red");
        lastBrightness = brightness; lastHead = style.headRadiusM;
    }
    const auto stopped = boltDrawState({}, {}, true, 0, true);
    expect(stopped.visible && !stopped.hasTracer && stopped.energyBand == BoltEnergyBand::Low,
           "stationary return must keep its marker without a fake direction");
    const auto hostile = boltDrawState({}, {0,0,5}, false, 100, true);
    expect(hostile.visible && hostile.hasTracer && hostile.headRadiusM == 0.04f &&
           hostile.energyBand == BoltEnergyBand::Unknown,
           "incoming appearance must not inherit returned energy colors or scaling");
    expect(!boltDrawState({std::numeric_limits<float>::quiet_NaN(),0,0}, {},true,1,true).visible &&
           !boltDrawState({}, {0,std::numeric_limits<float>::infinity(),0},true,1,true).visible,
           "invalid completed geometry must not produce a draw");
    const auto unavailable = boltDrawState({}, {0,0,5},true,0,false);
    expect(unavailable.visible && unavailable.energyBand == BoltEnergyBand::Unknown,
           "unavailable energy must preserve the marker with explicit unknown styling");
    PresentationCue legacy{CueId::BoltDeflect, {}};
    expect(!legacy.impactEnergyValid,"an absent impact payload must not imply measured zero energy");
    const auto zero = solveSaberImpact({5,0,0}, {5*0.95f/1.95f,0,0}, {-1,0,0});
    expect(zero.status == SaberResponseStatus::Applied && zero.outgoingEnergyJ < 1.0e-9f &&
        !boltDrawState({},zero.velocity,true,zero.outgoingEnergyJ,true).hasTracer,
        "a valid near-zero physical return must be drawable as a stationary marker");
    checkTracerProjection();
    checkFiniteVelocityNormalization();
    if (ok) std::puts("bolt energy feedback contract ok");
    return ok ? 0 : 1;
}

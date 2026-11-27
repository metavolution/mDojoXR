#pragma once

// ============================================================================
// ForestWorldField.h — Geomorphology, Clearing Field, Footpath & WorldCell
// ----------------------------------------------------------------------------
// Implements the continuous mathematical baseline of the Forest Lichtung:
//   1. Irregular Clearing Field L(x, z):
//        L(x, z) = 1 - smoothstep(r_0, r_1, r_ellip(x, z) + alpha * fBm(x, z))
//   2. Winding Dirt Footpath Centerline & Mask M_path(x, z):
//        x_path(z) = A_p * sin(omega_p * z) + fBm_1D(z)
//        M_path(x, z) = smoothstep(w_inner, w_outer, |x - x_path(z)| + warp)
//   3. Gradient-Damped Eroded Valley Terrain Heightfield H_terrain(x, z):
//        Combines a gentle U-shaped forest valley bowl, gradient-damped fBm
//        erosion ridges, a worn sunken footpath rut, and a comfortable level
//        footing zone at the dojo player origin.
//   4. Canopy Shade & Boulder Proximity Influence Stamps
//   5. Multi-Color Flower Ground Bounce Irradiance Field
// ============================================================================

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "mgfx/math/Types.h"
#include "render/forest/ForestNoiseField.h"

namespace mdojo::forest {

struct ForestWorldFieldConfig {
    std::uint32_t seed = 1337u;

    // Matches kDojoDeckY (0.60m) so the clearing ground aligns with the
    // canonical dojo player standing height and preview camera framing.
    float baseFloorY = 0.60f;

    // Sunlit clearing (Waldlichtung) centered slightly ahead of the camera
    // along -Z so the over-the-shoulder view looks directly into the glade.
    mgfx::math::vec2 clearingCenter{0.0f, -4.8f};
    float clearingInnerRadius    = 4.6f;
    float clearingOuterRadius    = 12.2f;
    float clearingZStretch       = 1.22f;  // elongated along the sightline corridor
    float clearingNoiseAmplitude = 2.15f;
    float clearingNoiseScale     = 0.14f;

    // Dojo combat / saber play-space comfort zone around the player/targets.
    mgfx::math::vec2 dojoPlayCenter{0.05f, -0.35f};
    float dojoPlayFlatRadius  = 1.65f;
    float dojoPlayBlendRadius = 3.20f;

    // Winding dirt footpath parameters.
    float pathAmplitude   = 1.05f;
    float pathFrequency   = 0.24f;
    float pathInnerWidth  = 0.58f;
    float pathOuterWidth  = 1.48f;
    float pathRutDepth    = 0.13f;

    // Valley geomorphology & gradient-damped erosion parameters.
    float valleyCrossSlope        = 0.0065f;
    float valleyLongitudinalSlope = 0.032f;
    float macroHeightAmp          = 0.28f;
    float mesoHeightAmp           = 0.09f;
    float microHeightAmp          = 0.024f;
    float erosionKappa            = 0.90f;
};

struct ForestWorldCell {
    mgfx::math::vec3 position{0.0f};
    float height              = 0.60f;
    float localRelief         = 0.0f;
    mgfx::math::vec3 normal{0.0f, 1.0f, 0.0f};
    float slope               = 0.0f;  // radians: acos(normal.y)
    float clearing            = 1.0f;  // L(x,z) in [0,1]: 1 = open glade, 0 = dense forest
    float pathDistance        = 10.0f; // domain-warped distance to path centerline
    float pathMask            = 1.0f;  // M_path(x,z) in [0,1]: 0 = dirt trail, 1 = off trail
    float playClearanceMask   = 1.0f;  // 0 inside player/target zone, 1 outside
    float moisture            = 0.5f;  // [0,1] soil wetness
    float openness            = 1.0f;  // [0,1] sky visibility
    float canopyTransmittance = 1.0f;  // [0,1] dappled light transmittance
    float canopyShade         = 0.0f;  // [0,1] canopy shadow intensity (1 - canopyTransmittance)
    float boulderProximity    = 0.0f;  // [0,1] proximity to mossy boulders
};

struct ForestInfluenceStamp {
    mgfx::math::vec2 centerXZ{0.0f};
    float radius   = 1.0f;
    float strength = 1.0f;
};

struct ForestFlowerLightEmitter {
    mgfx::math::vec3 position{0.0f};
    mgfx::math::vec3 color{1.0f, 0.5f, 0.8f};
    float intensity = 1.0f;
    float radius    = 1.85f;
};

class ForestBounceLightField {
public:
    void clear() noexcept { m_emitters.clear(); }
    void reserve(std::size_t n) { m_emitters.reserve(n); }

    void addEmitter(const ForestFlowerLightEmitter& emitter) {
        m_emitters.push_back(emitter);
    }

    [[nodiscard]] const std::vector<ForestFlowerLightEmitter>& emitters() const noexcept {
        return m_emitters;
    }

    // Evaluates localized ground/foliage bounce irradiance from nearby rooted
    // glowing bell-flowers:
    //   Delta I(p, N) = sum_j C_j * Phi_j * max(0, N . d_hat + wrap) / (1 + r^2 / R_j^2)^2
    [[nodiscard]] mgfx::math::vec3 sampleBounceIrradiance(
        const mgfx::math::vec3& worldPos,
        const mgfx::math::vec3& worldNormal) const noexcept {
        mgfx::math::vec3 accum(0.0f);
        for (const auto& e : m_emitters) {
            const mgfx::math::vec3 toLight = e.position - worldPos;
            const float distSq = glm::dot(toLight, toLight);
            const float maxDist = e.radius * 2.6f;
            if (distSq > maxDist * maxDist) continue;

            const float invRadiusSq = 1.0f / std::max(0.08f, e.radius * e.radius);
            const float u = distSq * invRadiusSq;
            const float atten = 1.0f / ((1.0f + u) * (1.0f + u));

            const float dist = std::sqrt(std::max(1e-6f, distSq));
            const mgfx::math::vec3 dir = toLight / dist;
            const float wrappedNdotL = std::clamp(glm::dot(worldNormal, dir) * 0.65f + 0.45f, 0.0f, 1.0f);

            accum += e.color * (e.intensity * atten * wrappedNdotL);
        }
        // Soft saturation ceiling so overlapping flower colonies stay rich and saturated
        return glm::min(accum, mgfx::math::vec3(1.45f));
    }

    [[nodiscard]] mgfx::math::vec3 evalGroundBounce(
        const mgfx::math::vec3& worldPos,
        const mgfx::math::vec3& worldNormal) const noexcept {
        return sampleBounceIrradiance(worldPos, worldNormal);
    }

private:
    std::vector<ForestFlowerLightEmitter> m_emitters;
};

class ForestWorldField {
public:
    explicit ForestWorldField(ForestWorldFieldConfig config = {}) noexcept
        : m_cfg(config) {}

    [[nodiscard]] const ForestWorldFieldConfig& config() const noexcept { return m_cfg; }

    void clearInfluences() noexcept {
        m_canopyStamps.clear();
        m_boulderStamps.clear();
    }

    void addCanopyCrown(const mgfx::math::vec2& xz, float radius, float strength = 0.78f) {
        m_canopyStamps.push_back(ForestInfluenceStamp{xz, std::max(0.5f, radius), strength});
    }

    void addBoulderInfluence(const mgfx::math::vec2& xz, float radius, float strength = 1.0f) {
        m_boulderStamps.push_back(ForestInfluenceStamp{xz, std::max(0.25f, radius), strength});
    }

    // Winding footpath centerline x_path(z):
    // Passes smoothly near x = 0.08 at z = -0.6 (in front of the camera) and
    // meanders through the clearing into the far forest.
    [[nodiscard]] float pathCenterX(float z) const noexcept {
        const float zRel = z + 1.2f;
        const float primaryWave = m_cfg.pathAmplitude * std::sin(m_cfg.pathFrequency * zRel + 0.35f);
        const float secondaryDrift = 0.55f * fbm1D(z * 0.11f, 3, 2.02f, 0.5f, m_cfg.seed + 19u);
        // Gently anchor near x = 0.05 in the immediate foreground so the trail
        // leads directly away from the viewer's feet.
        const float foregroundWeight = smoothstep01(0.4f, 3.8f, std::fabs(z - (-0.4f)));
        return 0.05f + (primaryWave + secondaryDrift) * (0.32f + 0.68f * foregroundWeight);
    }

    // Domain-warped unsigned distance to the winding footpath.
    [[nodiscard]] float pathDistance(float x, float z) const noexcept {
        const float center = pathCenterX(z);
        const float edgeWarp =
            0.22f * fbm2D(x * 0.65f, z * 0.65f, 3, 2.03f, 0.5f, m_cfg.seed + 41u);
        return std::max(0.0f, std::fabs(x - center) + edgeWarp);
    }

    // M_path(x, z) in [0, 1]: 0 on the worn footpath center, 1 in the meadow/forest.
    [[nodiscard]] float pathMask(float x, float z) const noexcept {
        return smoothstep01(m_cfg.pathInnerWidth, m_cfg.pathOuterWidth, pathDistance(x, z));
    }

    // Irregular Waldlichtung clearing field L(x, z) in [0, 1]:
    // 1 inside the sunlit clearing, 0 in the surrounding forest canopy ring.
    [[nodiscard]] float clearingField(float x, float z) const noexcept {
        const float dx = x - m_cfg.clearingCenter.x;
        const float dz = (z - m_cfg.clearingCenter.y) / std::max(0.25f, m_cfg.clearingZStretch);
        const float radial = std::sqrt(dx * dx + dz * dz);
        const float boundaryWarp =
            m_cfg.clearingNoiseAmplitude *
            fbm2D(x * m_cfg.clearingNoiseScale,
                  z * m_cfg.clearingNoiseScale,
                  4, 2.03f, 0.5f, m_cfg.seed + 73u);
        return 1.0f - smoothstep01(m_cfg.clearingInnerRadius,
                                   m_cfg.clearingOuterRadius,
                                   radial + boundaryWarp);
    }

    // Play-space obstacle clearance mask: 0 inside the player/saber zone and
    // camera sightline foreground, 1 outside.
    [[nodiscard]] float playClearanceMask(float x, float z) const noexcept {
        const float dx = x - m_cfg.dojoPlayCenter.x;
        const float dz = z - m_cfg.dojoPlayCenter.y;
        const float distPlay = std::sqrt(dx * dx + dz * dz);
        const float playMask = smoothstep01(m_cfg.dojoPlayFlatRadius,
                                            m_cfg.dojoPlayBlendRadius,
                                            distPlay);

        // Also keep the immediate camera stand point (0, 1.6) clear of tall obstacles.
        const float camDx = x;
        const float camDz = z - 1.6f;
        const float distCam = std::sqrt(camDx * camDx + camDz * camDz);
        const float camMask = smoothstep01(1.35f, 2.60f, distCam);
        return playMask * camMask;
    }

    // Full geomorphological terrain height H_terrain(x, z).
    [[nodiscard]] float terrainHeight(float x, float z) const noexcept {
        const float clearing = clearingField(x, z);
        const float pMask    = pathMask(x, z);
        const float playMask = playClearanceMask(x, z);

        // 1. Gentle U-shaped forest valley bowl rising outside the clearing
        //    and sloping softly upward into the distant background (-Z) so the
        //    clearing and winding trail stay richly visible in the camera frame.
        const float xRel = x - pathCenterX(z);
        const float valleyCross =
            m_cfg.valleyCrossSlope * (xRel * xRel) * (0.28f + 0.72f * (1.0f - clearing));
        const float zBackRise =
            m_cfg.valleyLongitudinalSlope * std::max(0.0f, -(z + 2.5f));
        const float perimeterRim =
            (1.0f - clearing) * 0.32f *
            (0.55f + 0.45f * fbm2D(x * 0.08f, z * 0.08f, 3, 2.0f, 0.5f, m_cfg.seed + 109u));

        // 2. Gradient-damped eroded fBm macro & meso relief.
        const float macroEroded =
            m_cfg.macroHeightAmp *
            erodedFbm2D(x * 0.095f, z * 0.095f, 5, 2.02f, 0.5f,
                        m_cfg.erosionKappa, m_cfg.seed + 151u);
        const float mesoRelief =
            m_cfg.mesoHeightAmp *
            erodedFbm2D(x * 0.28f, z * 0.28f, 4, 2.04f, 0.48f,
                        m_cfg.erosionKappa * 0.6f, m_cfg.seed + 199u);

        // Attenuate macro undulations inside the clearing & on the trail.
        const float reliefMask = (0.18f + 0.82f * (1.0f - clearing * 0.72f)) *
                                 (0.25f + 0.75f * pMask);
        const float naturalRelief =
            valleyCross + zBackRise + perimeterRim + (macroEroded + mesoRelief) * reliefMask;

        // 3. Worn sunken footpath depression with subtle raised bank shoulders.
        const float trailCenterDepression = -m_cfg.pathRutDepth * (1.0f - pMask);
        const float bankShoulder =
            0.045f * std::exp(-std::pow((pathDistance(x, z) - 1.15f) / 0.48f, 2.0f));

        // 4. Soil & root micro-relief.
        const float micro =
            m_cfg.microHeightAmp *
            fbm2D(x * 1.45f, z * 1.45f, 3, 2.05f, 0.5f, m_cfg.seed + 241u) *
            (0.35f + 0.65f * pMask);

        const float totalLocalRelief =
            (naturalRelief + trailCenterDepression + bankShoulder + micro) *
            (0.12f + 0.88f * playMask);

        return m_cfg.baseFloorY + totalLocalRelief;
    }

    [[nodiscard]] mgfx::math::vec3 terrainNormal(float x, float z) const noexcept {
        constexpr float kEps = 0.08f;
        const float hL = terrainHeight(x - kEps, z);
        const float hR = terrainHeight(x + kEps, z);
        const float hD = terrainHeight(x, z - kEps);
        const float hU = terrainHeight(x, z + kEps);
        const mgfx::math::vec3 n(hL - hR, 2.0f * kEps, hD - hU);
        const float lenSq = glm::dot(n, n);
        return (lenSq > 1e-12f) ? (n / std::sqrt(lenSq)) : mgfx::math::vec3(0.0f, 1.0f, 0.0f);
    }

    [[nodiscard]] float sampleCanopyCover(float x, float z) const noexcept {
        float cover = 0.0f;
        const mgfx::math::vec2 p(x, z);
        for (const auto& s : m_canopyStamps) {
            const mgfx::math::vec2 d = p - s.centerXZ;
            const float distSq = glm::dot(d, d);
            const float rSq = s.radius * s.radius;
            if (distSq >= rSq) continue;
            const float falloff = 1.0f - distSq / rSq;
            cover = 1.0f - (1.0f - cover) * (1.0f - s.strength * falloff * falloff);
        }
        return std::clamp(cover, 0.0f, 0.95f);
    }

    [[nodiscard]] float sampleBoulderProximity(float x, float z) const noexcept {
        float prox = 0.0f;
        const mgfx::math::vec2 p(x, z);
        for (const auto& s : m_boulderStamps) {
            const mgfx::math::vec2 d = p - s.centerXZ;
            const float dist = std::sqrt(glm::dot(d, d));
            const float ring = std::exp(-std::max(0.0f, dist - s.radius * 0.55f) /
                                        std::max(0.25f, s.radius * 0.85f));
            prox = std::max(prox, ring * s.strength);
        }
        return std::clamp(prox, 0.0f, 1.0f);
    }

    [[nodiscard]] float clearingFactor(float x, float z) const noexcept {
        return clearingField(x, z);
    }

    [[nodiscard]] ForestWorldCell sampleCell(float x, float z) const noexcept {
        ForestWorldCell cell;
        cell.height            = terrainHeight(x, z);
        cell.localRelief       = cell.height - m_cfg.baseFloorY;
        cell.position          = mgfx::math::vec3(x, cell.height, z);
        cell.normal            = terrainNormal(x, z);
        cell.slope             = std::acos(std::clamp(cell.normal.y, -1.0f, 1.0f));
        cell.clearing          = clearingField(x, z);
        cell.pathDistance      = pathDistance(x, z);
        cell.pathMask          = pathMask(x, z);
        cell.playClearanceMask = playClearanceMask(x, z);
        cell.boulderProximity  = sampleBoulderProximity(x, z);

        const float canopyCover = sampleCanopyCover(x, z);
        cell.openness = std::clamp(
            cell.clearing * (1.0f - 0.65f * canopyCover) + 0.18f * (1.0f - canopyCover),
            0.05f, 1.0f);

        const float dappleNoise =
            0.5f + 0.5f * fbm2D(x * 0.85f, z * 0.85f, 3, 2.02f, 0.5f, m_cfg.seed + 313u);
        cell.canopyTransmittance = std::clamp(
            cell.openness * (0.72f + 0.28f * dappleNoise), 0.08f, 1.0f);
        cell.canopyShade = std::clamp(1.0f - cell.canopyTransmittance, 0.0f, 1.0f);

        // Soil moisture is highest along the sunken footpath banks, boulder bases,
        // and shaded low-elevation humus pockets.
        const float moistureNoise =
            0.5f + 0.5f * fbm2D(x * 0.35f, z * 0.35f, 3, 2.0f, 0.5f, m_cfg.seed + 379u);
        const float trailBankMoisture =
            std::exp(-std::pow((cell.pathDistance - 0.95f) / 0.85f, 2.0f));
        cell.moisture = std::clamp(
            0.32f + 0.30f * moistureNoise + 0.22f * trailBankMoisture +
                0.24f * cell.boulderProximity + 0.15f * canopyCover,
            0.0f, 1.0f);

        return cell;
    }

private:
    ForestWorldFieldConfig m_cfg{};
    std::vector<ForestInfluenceStamp> m_canopyStamps;
    std::vector<ForestInfluenceStamp> m_boulderStamps;
};

}  // namespace mdojo::forest

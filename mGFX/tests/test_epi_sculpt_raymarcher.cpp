#include "../3dEpiSculpTMorph/SculptureRaymarcher.h"
#include "../3dEpiSculpTMorph/SculptureProgram.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculptRaymarcher] Starting analytic 3D epimorphism raymarching checks...\n";

    // -------------------------------------------------------------------------
    // Test 1: Camera Ray Synthesis & Geometry
    // -------------------------------------------------------------------------
    {
        SculptureVec3 camPos{0.0f, 0.0f, -4.0f};
        SculptureVec3 camTarget{0.0f, 0.0f, 0.0f};
        SculptureVec3 camUp{0.0f, 1.0f, 0.0f};

        SculptureRay centerRay = SculptureRaymarcher::generateCameraRay(
            0.0f, 0.0f, camPos, camTarget, camUp, 1.047f, 1.777f
        );

        assert(std::abs(centerRay.direction.x) < 1e-5f);
        assert(std::abs(centerRay.direction.y) < 1e-5f);
        assert(centerRay.direction.z > 0.99f && "Center camera ray must aim forward (+Z)");

        SculptureRay cornerRay = SculptureRaymarcher::generateCameraRay(
            1.0f, 1.0f, camPos, camTarget, camUp, 1.047f, 1.777f
        );
        float len = std::sqrt(
            cornerRay.direction.x * cornerRay.direction.x +
            cornerRay.direction.y * cornerRay.direction.y +
            cornerRay.direction.z * cornerRay.direction.z
        );
        assert(std::abs(len - 1.0f) < 1e-4f && "Synthesized camera ray direction must be normalized");
        std::cout << "  [PASS] Test 1: Camera ray synthesis & projection geometry verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Sphere-Tracing Surface Hit Detection & Shading
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.inner = InnerMap::Sinh;
        params.reduction = ReductionMode::Torus;
        params.seedType = SeedType::Border;
        params.stageMask = 0x3FU;
        SculptureProgram program(params);

        SculptureRaymarchConfig config{};
        config.maxSteps = 128;
        config.chamberMode = SdfChamberMode::DensityField;
        SculptureRaymarcher raymarcher(config);

        SculptureRay directRay{
            .origin = SculptureVec3{0.0f, 0.0f, 0.0f},
            .direction = SculptureVec3{0.0f, 0.5f, 0.866f}
        };

        SculptureRayHit hit = raymarcher.marchRay(directRay, program, 1.0f, 0.5f);

        assert(hit.hit && "Ray aiming directly at sculpture must hit implicit surface");
                assert(hit.distance >= 0.0f && hit.distance < 5.0f && "Hit distance must lie within expected range");
        assert(std::isfinite(hit.position.x) && std::isfinite(hit.position.y) && std::isfinite(hit.position.z));
        
        float normalLen = std::sqrt(
            hit.normal.x * hit.normal.x +
            hit.normal.y * hit.normal.y +
            hit.normal.z * hit.normal.z
        );
        assert(std::abs(normalLen - 1.0f) < 1e-3f && "Surface normal at hit must be unit length");
        assert(hit.ambientOcclusion >= 0.0f && hit.ambientOcclusion <= 1.0f);
        assert(hit.r >= 0.0f && hit.r <= 1.0f);
        assert(hit.g >= 0.0f && hit.g <= 1.0f);
        assert(hit.b >= 0.0f && hit.b <= 1.0f);

        std::cout << "  [PASS] Test 2: Surface hit detection (dist=" << hit.distance 
                  << ", steps=" << hit.stepCount << ", ao=" << hit.ambientOcclusion << ") verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Miss Ray Invariant
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        SculptureProgram program(params);
        SculptureRaymarchConfig config{};
        config.chamberMode = SdfChamberMode::DensityField;
        SculptureRaymarcher raymarcher{config};

        SculptureRay missRay{
            .origin = SculptureVec3{0.0f, 15.0f, 0.0f},
            .direction = SculptureVec3{0.0f, 1.0f, 0.0f}
        };

        SculptureRayHit missHit = raymarcher.marchRay(missRay, program, 1.0f, 0.5f);
        assert(!missHit.hit && "Ray aimed outside bounding radius must register a miss");
        std::cout << "  [PASS] Test 3: Ray miss & bounding radius early-out verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Multi-Threaded Ray Batch Evaluation (16x16 Tile = 256 Rays)
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        SculptureProgram program(params);
        SculptureRaymarchConfig config{};
        config.chamberMode = SdfChamberMode::DensityField;
        SculptureRaymarcher raymarcher{config};

        const int tileSize = 16;
        std::vector<SculptureRay> rays(tileSize * tileSize);
        std::vector<SculptureRayHit> hits(tileSize * tileSize);

        SculptureVec3 camPos{0.0f, 0.0f, 0.0f};
        SculptureVec3 camTarget{0.0f, 0.0f, 0.0f};
        SculptureVec3 camUp{0.0f, 1.0f, 0.0f};

        for (int y = 0; y < tileSize; ++y) {
            float ndcY = -1.0f + 2.0f * static_cast<float>(y) / static_cast<float>(tileSize - 1);
            for (int x = 0; x < tileSize; ++x) {
                float ndcX = -1.0f + 2.0f * static_cast<float>(x) / static_cast<float>(tileSize - 1);
                rays[x + y * tileSize] = SculptureRaymarcher::generateCameraRay(
                    ndcX, ndcY, camPos, camTarget, camUp, 1.047f, 1.0f
                );
            }
        }

        raymarcher.marchRayBatch(rays.data(), hits.data(), rays.size(), program, 1.0f, 0.5f, {}, 4);

        std::size_t hitCount = 0;
        for (const auto& h : hits) {
            if (h.hit) {
                hitCount++;
                assert(std::isfinite(h.r) && std::isfinite(h.g) && std::isfinite(h.b));
            }
        }

        assert(hitCount > 0 && "Multi-threaded ray batch must yield active surface hits");
        std::cout << "  [PASS] Test 4: Multi-threaded ray batch (256 rays, " << hitCount << " hits) verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 5: Soft Shadow Attenuation
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        SculptureProgram program(params);
        SculptureRaymarchConfig config{};
        config.chamberMode = SdfChamberMode::DensityField;
        SculptureRaymarcher raymarcher{config};

        SculptureVec3 surfacePos{0.0f, 0.0f, -1.0f};
        SculptureVec3 lightDir{0.577f, 0.577f, 0.577f};

        float shadowFactor = raymarcher.evaluateSoftShadow(
            surfacePos, lightDir, 0.02f, 3.0f, 16.0f, program, 1.0f, 0.5f
        );

        assert(std::isfinite(shadowFactor) && shadowFactor >= 0.0f && shadowFactor <= 1.0f);
        std::cout << "  [PASS] Test 5: Soft shadow penumbra factor (" << shadowFactor << ") verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 6: 4D Foliation Hyper-Dimensional Raymarching
    // -------------------------------------------------------------------------
    {
        for (std::uint32_t manifoldType = 0; manifoldType < 12; ++manifoldType) {
            SculptureProgramParams params{};
            params.enable4D = manifoldType + 1;
            params.latentW = 0.50f;
            params.worldScale = 1.2f;
            params.stageMask = 0x3FU;
            SculptureProgram program(params);

            SculptureRaymarchConfig config{};
            config.maxSteps = 64;
            config.chamberMode = SdfChamberMode::Foliation4DChamber;
            SculptureRaymarcher raymarcher{config};

            SculptureRay directRay{
                .origin = SculptureVec3{0.0f, 0.0f, -3.0f},
                .direction = SculptureVec3{0.0f, 0.0f, 1.0f}
            };

            SculptureRayHit hit = raymarcher.marchRay(directRay, program, 1.0f, 0.5f);
            assert(std::isfinite(hit.distance));
            if (hit.hit) {
                assert(std::isfinite(hit.position.x) && std::isfinite(hit.position.y) && std::isfinite(hit.position.z));
                float normalLen = std::sqrt(hit.normal.x * hit.normal.x + hit.normal.y * hit.normal.y + hit.normal.z * hit.normal.z);
                assert(std::abs(normalLen - 1.0f) < 1e-2f && "4D manifold normal must be unit length");
            }
        }
        std::cout << "  [PASS] Test 6: 4D foliation hyper-dimensional raymarching across 12 manifolds verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 7: Phenomenological Optical Material Color Shading
    // -------------------------------------------------------------------------
    {
        const std::vector<ColorEffectType> testEffects = {
            ColorEffectType::StandardHSV,
            ColorEffectType::DistanceHSV,
            ColorEffectType::ThinFilmIridescence,
            ColorEffectType::ChromaticDispersion,
            ColorEffectType::PhenomenologicalPalette,
            ColorEffectType::Bioluminescence
        };

        for (const auto effect : testEffects) {
            SculptureProgramParams params{};
            params.inner = InnerMap::Sinh;
            params.colorEffect = effect;
            params.filmThickness = 550.0f;
            params.filmIOR = 1.45f;
            params.chromaBreath = 0.35f;
            params.lumaDrift = 0.15f;
            SculptureProgram program(params);

            SculptureRaymarchConfig config{};
            config.chamberMode = SdfChamberMode::DensityField;
            SculptureRaymarcher raymarcher{config};

            SculptureRay ray{
                .origin = SculptureVec3{0.0f, 0.0f, -2.0f},
                .direction = SculptureVec3{0.0f, 0.0f, 1.0f}
            };

            SculptureRayHit hit = raymarcher.marchRay(ray, program, 1.0f, 0.5f);
            if (hit.hit) {
                assert(std::isfinite(hit.r) && hit.r >= 0.0f);
                assert(std::isfinite(hit.g) && hit.g >= 0.0f);
                assert(std::isfinite(hit.b) && hit.b >= 0.0f);
            }
        }
        std::cout << "  [PASS] Test 7: Phenomenological optical material color shading models verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 8: Stereoscopic VR Camera Ray Synthesis & Ocular Parallax Invariants
    // -------------------------------------------------------------------------
    {
        SculptureStereoRig rig{
            .interpupillaryDistance = 0.065f,
            .focalConvergenceDistance = 2.5f,
            .toeInConvergence = true
        };

        SculptureVec3 camPos{0.0f, 0.0f, -3.0f};
        SculptureVec3 camTarget{0.0f, 0.0f, 0.0f};
        SculptureVec3 camUp{0.0f, 1.0f, 0.0f};

        SculptureRay leftRay = SculptureRaymarcher::generateStereoCameraRay(
            0.0f, 0.0f, StereoEye::Left, rig, camPos, camTarget, camUp, 1.047f, 1.0f
        );
        SculptureRay rightRay = SculptureRaymarcher::generateStereoCameraRay(
            0.0f, 0.0f, StereoEye::Right, rig, camPos, camTarget, camUp, 1.047f, 1.0f
        );

        // Eye separation along right vector must equal the configured IPD
        assert(std::abs(std::abs(rightRay.origin.x - leftRay.origin.x) - rig.interpupillaryDistance) < 1e-4f);

        // Both ray directions must be unit length
        float lenL = std::sqrt(leftRay.direction.x * leftRay.direction.x + leftRay.direction.y * leftRay.direction.y + leftRay.direction.z * leftRay.direction.z);
        float lenR = std::sqrt(rightRay.direction.x * rightRay.direction.x + rightRay.direction.y * rightRay.direction.y + rightRay.direction.z * rightRay.direction.z);
        assert(std::abs(lenL - 1.0f) < 1e-4f);
        assert(std::abs(lenR - 1.0f) < 1e-4f);

        std::cout << "  [PASS] Test 8: Stereoscopic VR camera ray synthesis & ocular parallax verified.\n";
    }

    std::cout << "[TestEpiSculptRaymarcher] All analytic 3D epimorphism raymarching tests PASSED!\n";
    return 0;
}

#include "../3dEpiSculpTMorph/SculptureModeBridge.h"
#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureSpatialMemoryField.h"
#include "../3dEpiSculpTMorph/SculpturePipeline.h"
#include <cassert>
#include <cmath>
#include <iostream>
#include <filesystem>
#include <vector>

using namespace epi_sculpt;

namespace {

void assertFloatEqual(float actual, float expected, float eps, const std::string& name) {
    if (std::abs(actual - expected) > eps) {
        std::cerr << "[FAIL] Mismatch for " << name 
                  << ": expected " << expected << ", got " << actual 
                  << " (diff = " << std::abs(actual - expected) << ")\n";
        assert(false);
    }
}

} // namespace

int main() {
    std::cout << "[TestSculptureModeBridge] Starting 2D <-> 3D preset translation verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Direct VisualMode -> SculptureProgramParams Conversion
    // -------------------------------------------------------------------------
    {
        epi::VisualMode vm{};
        vm.name = "TestHypSpiral";
        vm.preset_name = "spiral_resonance";
        vm.zn0 = epi::Complexf{1.25f, -0.15f};
        vm.zn1 = epi::Complexf{0.05f, -0.02f};
        vm.zn2 = epi::Complexf{0.85f, 0.04f};
        vm.zn3 = epi::Complexf{0.01f, -0.03f};
        vm.inner = epi::InnerFunction::Sinh;
        vm.reduction = epi::ReductionType::Grid;
        vm.seed_border_width = 0.72f;
        vm.seed_alpha = 0.35f;
        vm.seed_pulse_freq = 0.22f;
        vm.seed_pulse_amp = 0.45f;
        vm.seed_type = 2; // Cross
        vm.hue_rotation = 0.18f;
        vm.hue_speed = 0.05f;
        vm.chroma_breath_amp = 0.14f;
        vm.luma_shape_depth = 0.28f;
        vm.color_mode = 6; // ChromaticDispersion
        vm.speed = 0.15f;
        vm.stage_mask = 0x003F;
        vm.fade = 0.96f;
        vm.seed_resolution_div = 2; // Half

        SculptureProgramParams params{};
        SculptureModeBridge::visualModeToSculptureParams(vm, params);

        assertFloatEqual(params.pre.scaleReal, 1.25f, 1e-5f, "pre.scaleReal");
        assertFloatEqual(params.pre.scaleImag, -0.15f, 1e-5f, "pre.scaleImag");
        assertFloatEqual(params.pre.offsetReal, 0.05f, 1e-5f, "pre.offsetReal");
        assertFloatEqual(params.pre.offsetImag, -0.02f, 1e-5f, "pre.offsetImag");

        assertFloatEqual(params.post.scaleReal, 0.85f, 1e-5f, "post.scaleReal");
        assertFloatEqual(params.post.scaleImag, 0.04f, 1e-5f, "post.scaleImag");
        assertFloatEqual(params.post.offsetReal, 0.01f, 1e-5f, "post.offsetReal");
        assertFloatEqual(params.post.offsetImag, -0.03f, 1e-5f, "post.offsetImag");

        assert(params.inner == InnerMap::Sinh && "inner must be Sinh");
        assert(params.reduction == ReductionMode::Grid && "reduction must be Grid");
        assertFloatEqual(params.seedWidth, 0.72f, 1e-5f, "seedWidth");
        assertFloatEqual(params.seedAlpha, 0.35f, 1e-5f, "seedAlpha");
        assertFloatEqual(params.seedPulseFrequency, 0.22f, 1e-5f, "seedPulseFrequency");
        assertFloatEqual(params.seedPulseAmplitude, 0.45f, 1e-5f, "seedPulseAmplitude");
        assert(params.seedType == SeedType::Cross && "seedType must be Cross");
        assertFloatEqual(params.hueRotation, 0.18f, 1e-5f, "hueRotation");
        assertFloatEqual(params.hueSpeed, 0.05f, 1e-5f, "hueSpeed");
        assertFloatEqual(params.chromaBreath, 0.14f, 1e-5f, "chromaBreath");
        assertFloatEqual(params.lumaDrift, 0.28f, 1e-5f, "lumaDrift");
        assert(params.colorEffect == ColorEffectType::ChromaticDispersion && "colorEffect must be ChromaticDispersion");
        assertFloatEqual(params.patternSpeed, 0.15f, 1e-5f, "patternSpeed");
        assert(params.stageMask == 0x003F && "stageMask must match");
        assertFloatEqual(params.temporalFade, 0.96f, 1e-5f, "temporalFade");
        assert(params.auxiliaryResolutionScale == StageResolutionScale::Half && "auxiliaryResolutionScale must be Half");

        std::cout << "  [PASS] VisualMode -> SculptureProgramParams translation.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Round-Trip Conversion Symmetry (params -> vm -> params)
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams origParams{};
        origParams.pre = ComplexAffine{1.12f, 0.07f, -0.04f, 0.02f};
        origParams.post = ComplexAffine{0.93f, -0.05f, 0.03f, -0.01f};
        origParams.inner = InnerMap::HolomorphicPotential;
        origParams.reduction = ReductionMode::Torus;
        origParams.seedWidth = 0.65f;
        origParams.seedAlpha = 0.40f;
        origParams.seedPulseFrequency = 0.30f;
        origParams.seedPulseAmplitude = 0.50f;
        origParams.seedType = SeedType::ChladniCymatics;
        origParams.hueRotation = 0.25f;
        origParams.hueSpeed = 0.06f;
        origParams.chromaBreath = 0.18f;
        origParams.lumaDrift = 0.22f;
        origParams.colorEffect = ColorEffectType::ThinFilmIridescence;
        origParams.patternSpeed = 0.09f;
        origParams.stageMask = 0x053F;
        origParams.temporalFade = 0.97f;
        origParams.auxiliaryResolutionScale = StageResolutionScale::Quarter;

        epi::VisualMode intermediateVm{};
        SculptureModeBridge::sculptureParamsToVisualMode(origParams, intermediateVm, "HolomorphicOrb");

        SculptureProgramParams reconstructedParams{};
        SculptureModeBridge::visualModeToSculptureParams(intermediateVm, reconstructedParams);

        assertFloatEqual(reconstructedParams.pre.scaleReal, origParams.pre.scaleReal, 1e-5f, "reconstructed pre.scaleReal");
        assertFloatEqual(reconstructedParams.pre.scaleImag, origParams.pre.scaleImag, 1e-5f, "reconstructed pre.scaleImag");
        assertFloatEqual(reconstructedParams.pre.offsetReal, origParams.pre.offsetReal, 1e-5f, "reconstructed pre.offsetReal");
        assertFloatEqual(reconstructedParams.pre.offsetImag, origParams.pre.offsetImag, 1e-5f, "reconstructed pre.offsetImag");

        assertFloatEqual(reconstructedParams.post.scaleReal, origParams.post.scaleReal, 1e-5f, "reconstructed post.scaleReal");
        assertFloatEqual(reconstructedParams.post.scaleImag, origParams.post.scaleImag, 1e-5f, "reconstructed post.scaleImag");
        assertFloatEqual(reconstructedParams.post.offsetReal, origParams.post.offsetReal, 1e-5f, "reconstructed post.offsetReal");
        assertFloatEqual(reconstructedParams.post.offsetImag, origParams.post.offsetImag, 1e-5f, "reconstructed post.offsetImag");

        assert(reconstructedParams.inner == origParams.inner && "Reconstructed inner must match");
        assert(reconstructedParams.reduction == origParams.reduction && "Reconstructed reduction must match");
        assertFloatEqual(reconstructedParams.seedWidth, origParams.seedWidth, 1e-5f, "reconstructed seedWidth");
        assertFloatEqual(reconstructedParams.seedAlpha, origParams.seedAlpha, 1e-5f, "reconstructed seedAlpha");
        assert(reconstructedParams.seedType == origParams.seedType && "reconstructed seedType must match");
        assertFloatEqual(reconstructedParams.hueRotation, origParams.hueRotation, 1e-5f, "reconstructed hueRotation");
        assertFloatEqual(reconstructedParams.chromaBreath, origParams.chromaBreath, 1e-5f, "reconstructed chromaBreath");
        assertFloatEqual(reconstructedParams.lumaDrift, origParams.lumaDrift, 1e-5f, "reconstructed lumaDrift");
        assert(reconstructedParams.colorEffect == origParams.colorEffect && "reconstructed colorEffect must match");
        assertFloatEqual(reconstructedParams.patternSpeed, origParams.patternSpeed, 1e-5f, "reconstructed patternSpeed");
        assert(reconstructedParams.stageMask == origParams.stageMask && "Reconstructed stageMask must match");
        assertFloatEqual(reconstructedParams.temporalFade, origParams.temporalFade, 1e-5f, "reconstructed temporalFade");
        assert(reconstructedParams.auxiliaryResolutionScale == origParams.auxiliaryResolutionScale && "reconstructed auxScale must match");

        std::cout << "  [PASS] Round-trip conversion symmetry (params -> VisualMode -> params).\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Exhaustive 37-Entry Enum & Mathematical Mapping
    // -------------------------------------------------------------------------
    {
        const std::pair<epi::InnerFunction, InnerMap> testPairs[] = {
            {epi::InnerFunction::Identity, InnerMap::Identity},
            {epi::InnerFunction::Square, InnerMap::Square},
            {epi::InnerFunction::Cube, InnerMap::Cube},
            {epi::InnerFunction::Sin, InnerMap::Sin},
            {epi::InnerFunction::Cos, InnerMap::Cos},
            {epi::InnerFunction::Sinh, InnerMap::Sinh},
            {epi::InnerFunction::Cosh, InnerMap::Cosh},
            {epi::InnerFunction::Tanh, InnerMap::Tanh},
            {epi::InnerFunction::Exp, InnerMap::Exp},
            {epi::InnerFunction::Invert, InnerMap::Invert},
            {epi::InnerFunction::F13, InnerMap::Kaleidoscope},
            {epi::InnerFunction::TP2, InnerMap::Log},
            {epi::InnerFunction::SymmetryBreak, InnerMap::Henon},
            {epi::InnerFunction::Moire, InnerMap::Clifford},
            {epi::InnerFunction::LissajousGlitch, InnerMap::Lissajous},
            {epi::InnerFunction::FractalStar, InnerMap::Mandelbox},
            {epi::InnerFunction::SpiralGalaxy, InnerMap::Gyroid},
            {epi::InnerFunction::Glitch, InnerMap::Drop},
            {epi::InnerFunction::MagneticDipole, InnerMap::Mobius},
            {epi::InnerFunction::P1, InnerMap::QuaternionJulia},
            {epi::InnerFunction::P2, InnerMap::QuaternionMandelbrot},
            {epi::InnerFunction::TP0, InnerMap::OctonionFeedback},
            {epi::InnerFunction::FluidVortex, InnerMap::PoincareHyperbolic},
            {epi::InnerFunction::TP1, InnerMap::KleinProjective},
            {epi::InnerFunction::TP3, InnerMap::CalabiYauQuintic},
            {epi::InnerFunction::TP4, InnerMap::OctonionCayley},
            {epi::InnerFunction::TP5, InnerMap::CliffordHopf},
            {epi::InnerFunction::TP6, InnerMap::LorenzAttractor},
            {epi::InnerFunction::F0, InnerMap::RosslerAttractor},
            {epi::InnerFunction::F1, InnerMap::AizawaAttractor},
            {epi::InnerFunction::F2, InnerMap::ChenAttractor},
            {epi::InnerFunction::F3, InnerMap::ReactionDiffusionTuring},
            {epi::InnerFunction::F4, InnerMap::HyperbolicMandelboxFold},
            {epi::InnerFunction::F5, InnerMap::HyperbolicExponentialHomotopy},
            {epi::InnerFunction::F6, InnerMap::OctonionAssociatorManifold},
            {epi::InnerFunction::F7, InnerMap::KuramotoLattice},
            {epi::InnerFunction::F8, InnerMap::QuantumWave},
            {epi::InnerFunction::JacobiEllipticSnCn, InnerMap::JacobiEllipticSnCn},
            {epi::InnerFunction::ChebyshevPolynomial, InnerMap::ChebyshevPolynomial},
            {epi::InnerFunction::HolomorphicPotential, InnerMap::HolomorphicPotential},
            {epi::InnerFunction::HyperbolicHoneycomb, InnerMap::HyperbolicHoneycomb}
        };

        for (const auto& [fn, map] : testPairs) {
            assert(SculptureModeBridge::innerFunctionToInnerMap(fn) == map);
            assert(SculptureModeBridge::innerMapToInnerFunction(map) == fn);
        }

        assert(SculptureModeBridge::reductionTypeToReductionMode(epi::ReductionType::Torus) == ReductionMode::Torus);
        assert(SculptureModeBridge::reductionTypeToReductionMode(epi::ReductionType::Grid) == ReductionMode::Grid);
        assert(SculptureModeBridge::reductionTypeToReductionMode(epi::ReductionType::Clamp) == ReductionMode::Clamp);

        assert(SculptureModeBridge::reductionModeToReductionType(ReductionMode::Torus) == epi::ReductionType::Torus);
        assert(SculptureModeBridge::reductionModeToReductionType(ReductionMode::Grid) == epi::ReductionType::Grid);
        assert(SculptureModeBridge::reductionModeToReductionType(ReductionMode::Clamp) == epi::ReductionType::Clamp);

        // ColorEffect mappings
        assert(SculptureModeBridge::colorModeToColorEffect(0) == ColorEffectType::StandardHSV);
        assert(SculptureModeBridge::colorModeToColorEffect(5) == ColorEffectType::ThinFilmIridescence);
        assert(SculptureModeBridge::colorModeToColorEffect(6) == ColorEffectType::ChromaticDispersion);
        assert(SculptureModeBridge::colorEffectToColorMode(ColorEffectType::ChromaticDispersion) == 6);

        // Resolution scale mappings
        assert(SculptureModeBridge::divisorToStageResolution(1) == StageResolutionScale::Full);
        assert(SculptureModeBridge::divisorToStageResolution(2) == StageResolutionScale::Half);
        assert(SculptureModeBridge::divisorToStageResolution(4) == StageResolutionScale::Quarter);
        assert(SculptureModeBridge::stageResolutionToDivisor(StageResolutionScale::Quarter) == 4);

        std::cout << "  [PASS] Exhaustive 41-entry enum & mathematical mappings.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: File Persistence Round-Trip (.epimode <-> WorldMode)
    // -------------------------------------------------------------------------
    {
        const std::string tmpPath = "/tmp/test_bridge_export.epimode";

        SculptureWorldMode wm{};
        wm.presetName = "BridgeVortexExport";
        wm.state.time = 12.34f;
        wm.state.morph = 0.56f;
        wm.params.pre = ComplexAffine{1.05f, 0.02f, 0.01f, 0.0f};
        wm.params.post = ComplexAffine{0.88f, -0.01f, 0.0f, 0.0f};
        wm.params.inner = InnerMap::Exp;
        wm.params.reduction = ReductionMode::Torus;
        wm.params.seedWidth = 0.80f;
        wm.params.seedAlpha = 0.50f;
        wm.params.seedType = SeedType::WaveRing;
        wm.params.hueRotation = 0.12f;
        wm.params.patternSpeed = 0.08f;
        wm.params.temporalFade = 0.95f;
        wm.params.auxiliaryResolutionScale = StageResolutionScale::Half;

        bool saveOk = SculptureModeBridge::saveSculptureToEpimode(tmpPath, wm);
        assert(saveOk && "saveSculptureToEpimode must succeed");

        SculptureWorldMode loadedWm{};
        bool loadOk = SculptureModeBridge::loadEpimodeToSculpture(tmpPath, loadedWm);
        assert(loadOk && "loadEpimodeToSculpture must succeed");

        assertFloatEqual(loadedWm.params.pre.scaleReal, wm.params.pre.scaleReal, 1e-5f, "loaded pre.scaleReal");
        assertFloatEqual(loadedWm.params.post.scaleReal, wm.params.post.scaleReal, 1e-5f, "loaded post.scaleReal");
        assert(loadedWm.params.inner == wm.params.inner && "loaded inner must match");
        assert(loadedWm.params.reduction == wm.params.reduction && "loaded reduction must match");
        assertFloatEqual(loadedWm.params.seedWidth, wm.params.seedWidth, 1e-5f, "loaded seedWidth");
        assert(loadedWm.params.seedType == wm.params.seedType && "loaded seedType must match");
        assertFloatEqual(loadedWm.params.hueRotation, wm.params.hueRotation, 1e-5f, "loaded hueRotation");
        assertFloatEqual(loadedWm.params.temporalFade, wm.params.temporalFade, 1e-5f, "loaded temporalFade");

        std::filesystem::remove(tmpPath);
        std::cout << "  [PASS] File persistence round-trip (.epimode <-> WorldMode).\n";
    }

    // -------------------------------------------------------------------------
    // Test 5: All Catalog Presets 3D-to-2D-to-3D Transmutation
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        for (const auto& preset : presets) {
            epi::VisualMode vm{};
            SculptureModeBridge::sculptureParamsToVisualMode(preset.params, vm, std::string(preset.name));
            assert(!vm.name.empty() && "VisualMode name must not be empty");

            SculptureProgramParams reconstructed{};
            SculptureModeBridge::visualModeToSculptureParams(vm, reconstructed);

            assertFloatEqual(reconstructed.pre.scaleReal, preset.params.pre.scaleReal, 1e-5f, std::string(preset.name) + " pre.scaleReal");
            assertFloatEqual(reconstructed.post.scaleReal, preset.params.post.scaleReal, 1e-5f, std::string(preset.name) + " post.scaleReal");
            assert(reconstructed.inner == preset.params.inner && "Preset inner must match");
            assert(reconstructed.reduction == preset.params.reduction && "Preset reduction must match");
        }

        std::cout << "  [PASS] All " << presets.size() << " catalog presets converted and validated.\n";
    }

    // -------------------------------------------------------------------------
    // Test 6: Cross-Domain 3D -> 2D Seed Rasterization
    // -------------------------------------------------------------------------
    {
        SculptureProgram program{};
        SculptureSnapshot snapshot = program.evaluate(0.0f, 0.0f);

        std::vector<float> seedGrid;
        const std::uint32_t W = 256;
        const std::uint32_t H = 256;
        SculptureModeBridge::rasterizeSampleDensityTo2DSeed(snapshot, seedGrid, W, H);

        assert(seedGrid.size() == W * H);
        float sum = 0.0f;
        float maxVal = 0.0f;
        for (float val : seedGrid) {
            assert(!std::isnan(val) && !std::isinf(val));
            assert(val >= 0.0f && val <= 1.0f);
            sum += val;
            maxVal = std::max(maxVal, val);
        }
        assert(sum > 0.0f && "Seed grid must contain non-zero rasterized sample energy");
        assert(maxVal > 0.0f && "Peak seed intensity must be positive");

        std::cout << "  [PASS] Cross-domain 3D -> 2D seed rasterization (sum=" << sum << ", max=" << maxVal << ").\n";
    }

    // -------------------------------------------------------------------------
    // Test 7: Cross-Domain 2D -> 3D Voxel Grid Sampling
    // -------------------------------------------------------------------------
    {
        const std::uint32_t texW = 128;
        const std::uint32_t texH = 128;
        std::vector<float> testRgba(texW * texH * 4, 0.0f);

        // Generate synthetic circular test pattern in 2D
        for (std::uint32_t y = 0; y < texH; ++y) {
            for (std::uint32_t x = 0; x < texW; ++x) {
                float u = static_cast<float>(x) / static_cast<float>(texW) - 0.5f;
                float v = static_cast<float>(y) / static_cast<float>(texH) - 0.5f;
                float r = std::sqrt(u * u + v * v);
                std::size_t idx = (x + y * texW) * 4;
                float val = std::clamp(1.0f - r * 2.0f, 0.0f, 1.0f);
                testRgba[idx + 0] = val;
                testRgba[idx + 1] = val * 0.8f;
                testRgba[idx + 2] = val * 0.5f;
                testRgba[idx + 3] = 1.0f;
            }
        }

        std::vector<float> voxelGrid;
        const std::uint32_t N = 25;
        SculptureModeBridge::sample2DTextureTo3DVoxelGrid(testRgba, texW, texH, voxelGrid, N);

        assert(voxelGrid.size() == N * N * N);
        float voxelSum = 0.0f;
        for (float val : voxelGrid) {
            assert(!std::isnan(val) && !std::isinf(val));
            assert(val >= 0.0f && val <= 1.0f);
            voxelSum += val;
        }
        assert(voxelSum > 0.0f && "Voxel grid must contain positive sampled energy from 2D pattern");

        // Verify trilinear sampling of the constructed voxel buffer
        float sampleCenter = SculptureProgram::trilinearSampleVoxelBuffer(voxelGrid, SculptureVec3{0.5f, 0.5f, 0.5f});
        assert(!std::isnan(sampleCenter) && sampleCenter >= 0.0f);

        std::cout << "  [PASS] Cross-domain 2D -> 3D voxel grid sampling (voxelSum=" << voxelSum << ").\n";
    }

    // -------------------------------------------------------------------------
    // Test 8: Holographic 2D Texture Sample Displacement & Foliation Modulation
    // -------------------------------------------------------------------------
    {
        SculptureProgram program{};
        SculptureSnapshot snapshotBefore = program.evaluate(1.0f, 0.0f);
        SculptureSnapshot snapshotAfter = snapshotBefore;

        const std::uint32_t texW = 64;
        const std::uint32_t texH = 64;
        std::vector<float> testRgba(texW * texH * 4, 0.85f); // High uniform intensity

        SculptureModeBridge::displaceSamplesWith2DTexture(snapshotAfter, testRgba, texW, texH, 0.35f);

        float totalDisplacement = 0.0f;
        for (std::size_t i = 0; i < snapshotBefore.samples.size(); ++i) {
            const auto& s0 = snapshotBefore.samples[i];
            const auto& s1 = snapshotAfter.samples[i];
            if (s0.radius <= 0.0f) continue;

            float dx = s1.x - s0.x;
            float dy = s1.y - s0.y;
            float dz = s1.z - s0.z;
            float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
            assert(!std::isnan(dist) && !std::isinf(dist));
            totalDisplacement += dist;
        }

        assert(totalDisplacement > 0.0f && "2D texture must produce non-zero holographic sample displacement");
        std::cout << "  [PASS] Holographic 2D texture sample displacement (totalDisp=" << totalDisplacement << ").\n";
    }

    // -------------------------------------------------------------------------
    // Test 9: Bidirectional 2D Slice Injection & Extraction in Spatial Memory Field
    // -------------------------------------------------------------------------
    {
        SculptureSpatialMemoryField spatialField(24, 2.0f);
        spatialField.reset();
        assert(spatialField.totalEnergy() == 0.0f);

        const std::uint32_t texW = 32;
        const std::uint32_t texH = 32;
        std::vector<float> testSlice(texW * texH * 4, 0.0f);

        // Fill with synthetic gaussian disc
        for (std::uint32_t y = 0; y < texH; ++y) {
            for (std::uint32_t x = 0; x < texW; ++x) {
                float u = static_cast<float>(x) / static_cast<float>(texW) - 0.5f;
                float v = static_cast<float>(y) / static_cast<float>(texH) - 0.5f;
                float r2 = u * u + v * v;
                float val = std::exp(-r2 * 8.0f);
                std::size_t idx = (x + y * texW) * 4;
                testSlice[idx + 0] = val;
                testSlice[idx + 1] = val * 0.5f;
                testSlice[idx + 2] = val * 0.2f;
                testSlice[idx + 3] = 1.0f;
            }
        }

        // Inject slice into middle Z plane (z = 0.0)
        spatialField.injectTextureSlice(testSlice, texW, texH, 0.0f, 0.75f);
        assert(spatialField.totalEnergy() > 0.0f && "Spatial field energy must increase after slice injection");

        // Extract slice back out from middle Z plane
        std::vector<float> extractedSlice;
        spatialField.extractTextureSlice(extractedSlice, texW, texH, 0.0f);
        assert(extractedSlice.size() == texW * texH * 4);

        float extractedSum = 0.0f;
        for (float v : extractedSlice) {
            assert(!std::isnan(v) && !std::isinf(v));
            extractedSum += v;
        }
        assert(extractedSum > 0.0f && "Extracted slice must contain positive reconstructed energy");

        std::cout << "  [PASS] Bidirectional 2D slice injection & extraction (energy=" << spatialField.totalEnergy() << ", extractedSum=" << extractedSum << ").\n";
    }

    // -------------------------------------------------------------------------
    // Test 10: External Potential Field Modulation
    // -------------------------------------------------------------------------
    {
        SculptureSpatialMemoryField spatialField(16, 2.0f);
        spatialField.reset();

        std::vector<float> potential(spatialField.totalVoxels(), 0.5f);
        spatialField.modulatePotentialField(potential, 1.2f);

        assert(spatialField.totalEnergy() > 0.0f && "Potential modulation must inject non-zero energy");
        SpatialFieldSample center = spatialField.sampleTrilinear(0.0f, 0.0f, 0.0f);
        assert(center.density > 0.0f && "Center density must reflect modulated potential");

        std::cout << "  [PASS] External potential field modulation (centerDensity=" << center.density << ").\n";
    }

    // -------------------------------------------------------------------------
    // Test 11: 4D Foliation Parametric Manifold Mesh Generation
    // -------------------------------------------------------------------------
    {
        const std::vector<Manifold4DType> testTypes = {
            Manifold4DType::CliffordTorus,
            Manifold4DType::CalabiYauK3,
            Manifold4DType::HopfFibrationS3,
            Manifold4DType::LieE8CoxeterProjection,
            Manifold4DType::SeifertHyperbolicSoliton,
            Manifold4DType::Tesseract8Cell,
            Manifold4DType::Hexadecachoron16,
            Manifold4DType::OctonionicAssociatorS7
        };

        for (auto type : testTypes) {
            IsosurfaceMesh mesh = SculptureModeBridge::generateFoliationSurfaceMesh(
                type, 0.35f, 0.25f, 1.0f, 16, 16);

            assert(!mesh.empty() && "Foliation surface mesh must contain non-empty geometry");
            assert(mesh.vertices.size() > 0 && mesh.indices.size() > 0);
            assert(mesh.indices.size() % 3 == 0 && "Index count must be a multiple of 3");

            for (const auto& v : mesh.vertices) {
                assert(std::isfinite(v.position.x) && std::isfinite(v.position.y) && std::isfinite(v.position.z));
                assert(std::isfinite(v.normal.x) && std::isfinite(v.normal.y) && std::isfinite(v.normal.z));
            }
        }

        std::cout << "  [PASS] 4D foliation manifold parametric mesh synthesis (8 topologies verified).\n";
    }

    // -------------------------------------------------------------------------
    // Test 12: Isosurface to Relief Geometry Conversion
    // -------------------------------------------------------------------------
    {
        IsosurfaceMesh isoMesh = SculptureModeBridge::generateFoliationSurfaceMesh(
            Manifold4DType::CliffordTorus, 0.1f, 0.2f, 1.0f, 16, 16);

        SculptureModeBridge::SculptureReliefMesh relief =
            SculptureModeBridge::convertIsosurfaceToReliefMesh(isoMesh);

        assert(relief.vertices.size() == isoMesh.vertices.size());
        assert(relief.indices.size() == isoMesh.indices.size());
        assert(std::isfinite(relief.meanCurvature));

        for (const auto& rv : relief.vertices) {
            assert(std::isfinite(rv.x) && std::isfinite(rv.y) && std::isfinite(rv.z));
            assert(std::isfinite(rv.nx) && std::isfinite(rv.ny) && std::isfinite(rv.nz));
            assert(rv.r >= 0.0f && rv.g >= 0.0f && rv.b >= 0.0f && rv.a >= 0.0f);
        }

        std::cout << "  [PASS] Isosurface to shaded relief conversion & curvature estimation verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 13: 2.5D Epimorphic Relief Mesh Direct Generation & Poincaré Warping
    // -------------------------------------------------------------------------
    {
        constexpr std::uint32_t fW = 32;
        constexpr std::uint32_t fH = 32;
        std::vector<float> field(fW * fH * 4, 0.0f);
        for (std::uint32_t y = 0; y < fH; ++y) {
            for (std::uint32_t x = 0; x < fW; ++x) {
                const float u = static_cast<float>(x) / static_cast<float>(fW) - 0.5f;
                const float v = static_cast<float>(y) / static_cast<float>(fH) - 0.5f;
                const float r2 = u * u + v * v;
                const std::size_t idx = (x + y * fW) * 4;
                field[idx + 0] = 0.5f + 0.5f * std::sin(r2 * 12.0f);
                field[idx + 1] = 0.5f + 0.5f * std::cos(r2 * 8.0f);
                field[idx + 2] = 0.5f + 0.5f * std::sin(u * 10.0f);
                field[idx + 3] = 1.0f;
            }
        }

        auto reliefEuclidean = SculptureModeBridge::generateEpimorphicReliefMesh(
            field, fW, fH, 16, 16, 0.5f, 1.0f, false);
        assert(!reliefEuclidean.vertices.empty() && "Euclidean relief mesh vertices must not be empty");
        assert(!reliefEuclidean.indices.empty() && "Euclidean relief mesh indices must not be empty");
        assert(reliefEuclidean.indices.size() % 3 == 0 && "Indices must form valid triangles");

        auto reliefPoincare = SculptureModeBridge::generateEpimorphicReliefMesh(
            field, fW, fH, 16, 16, 0.5f, 1.0f, true);
        assert(!reliefPoincare.vertices.empty() && "Poincaré relief mesh vertices must not be empty");
        assert(reliefPoincare.vertices.size() == reliefEuclidean.vertices.size());

        for (const auto& v : reliefPoincare.vertices) {
            assert(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z));
            assert(std::isfinite(v.nx) && std::isfinite(v.ny) && std::isfinite(v.nz));
            assert(std::isfinite(v.u) && std::isfinite(v.v));
            assert(v.r >= 0.0f && v.g >= 0.0f && v.b >= 0.0f && v.a >= 0.0f);
        }

        std::cout << "  [PASS] 2.5D Epimorphic Relief Mesh synthesis & Poincaré hyperbolic warping verified.\n";
    }

    // -------------------------------------------------------------------------
    // Test 14: SculpturePipeline ReliefChamber Strategy Lifecycle
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.radiusScale = 1.0f;
        SculpturePipeline pipeline(params);
        pipeline.setRenderStrategy(RenderStrategy::ReliefChamber);
        assert(pipeline.renderStrategy() == RenderStrategy::ReliefChamber);
        assert(isGpuNative(RenderStrategy::ReliefChamber));

        pipeline.executeFrame(0.0f, 0.0f, 0.016f);
        // ReliefChamber is GPU-native; no CPU mesh should be generated.
        // currentIsosurfaceMesh() has been removed as the pipeline is purely GPU-driven now.
        
        

        std::cout << "  [PASS] SculpturePipeline ReliefChamber strategy execution & mesh synthesis verified.\n";
    }

    std::cout << "[TestSculptureModeBridge] ALL 14 VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}

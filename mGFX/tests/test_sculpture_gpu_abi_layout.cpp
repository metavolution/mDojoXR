#include "../3dEpiSculpTMorph/SculptureGpuAbi.h"
#include <cassert>
#include <cstddef>
#include <iostream>
#include <cmath>

using namespace epi_sculpt;
using namespace epi_sculpt::gpu_abi;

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
    std::cout << "[TestSculptureGpuAbiLayout] Starting GPU ABI binary layout & alignment verification...\n";

    // -------------------------------------------------------------------------
    // Test 1: Struct Sizes and 16-byte Alignment Invariants
    // -------------------------------------------------------------------------
    {
        static_assert(sizeof(SculptureProgramParamsGpu) == 224U);
        static_assert(offsetof(SculptureProgramParamsGpu, kineticFlow) == 128U);
        static_assert(alignof(SculptureProgramParamsGpu) == 16U);

        static_assert(sizeof(SculptureFrameGpu) == 32U);
        static_assert(sizeof(SculptureFrameGpu) % 16U == 0U);
        static_assert(alignof(SculptureFrameGpu) == 16U);

        static_assert(sizeof(SculptureSampleGpu) == 80U);
        static_assert(sizeof(SculptureSampleGpu) % 16U == 0U);
        static_assert(alignof(SculptureSampleGpu) == 16U);
        static_assert(offsetof(SculptureSampleGpu, positionRadius) == 0U);
        static_assert(offsetof(SculptureSampleGpu, colorTint) == 16U);
        static_assert(offsetof(SculptureSampleGpu, normalVector) == 32U);
        static_assert(offsetof(SculptureSampleGpu, velocity) == 48U);
        static_assert(offsetof(SculptureSampleGpu, materialRole) == 64U);
        static_assert(sizeof(PackedSculptureSnapshot) == 48U + kSampleCount * sizeof(SculptureSampleGpu));
        static_assert(alignof(PackedSculptureSnapshot) == 16U);

        std::cout << "  [PASS] Struct sizes & 16-byte alignment invariants.\n";
    }

    // -------------------------------------------------------------------------
    // Test 2: Member Byte Offset Equality
    // -------------------------------------------------------------------------
    {
        // SculptureProgramParamsGpu
        assert(offsetof(SculptureProgramParamsGpu, abiVersion) == 0U);
        assert(offsetof(SculptureProgramParamsGpu, byteSize) == 4U);
        assert(offsetof(SculptureProgramParamsGpu, innerId) == 8U);
        assert(offsetof(SculptureProgramParamsGpu, innerIdB) == 10U);
        assert(offsetof(SculptureProgramParamsGpu, reductionId) == 12U);
        assert(offsetof(SculptureProgramParamsGpu, outputMode) == 16U);
        assert(offsetof(SculptureProgramParamsGpu, outputModeB) == 18U);
        assert(offsetof(SculptureProgramParamsGpu, seedId) == 20U);
        assert(offsetof(SculptureProgramParamsGpu, seedIdB) == 22U);
        assert(offsetof(SculptureProgramParamsGpu, colorEffectId) == 24U);
        assert(offsetof(SculptureProgramParamsGpu, enable4D) == 26U);
        assert(offsetof(SculptureProgramParamsGpu, stageMask) == 28U);
        assert(offsetof(SculptureProgramParamsGpu, feedbackIterations) == 32U);
        assert(offsetof(SculptureProgramParamsGpu, sampleCount) == 36U);
        assert(offsetof(SculptureProgramParamsGpu, latentW) == 40U);
        assert(offsetof(SculptureProgramParamsGpu, topologyBlend) == 44U);
        assert(offsetof(SculptureProgramParamsGpu, preAffine) == 48U);
        assert(offsetof(SculptureProgramParamsGpu, postAffine) == 64U);
        assert(offsetof(SculptureProgramParamsGpu, dynamicsSeed) == 80U);
        assert(offsetof(SculptureProgramParamsGpu, pulseMaterial) == 96U);
        assert(offsetof(SculptureProgramParamsGpu, kineticFlow) == 128U);
        assert(offsetof(SculptureProgramParamsGpu, audioSpectrum) == 144U);
        assert(offsetof(SculptureProgramParamsGpu, auxiliaryResolutionScale) == 160U);
        assert(offsetof(SculptureProgramParamsGpu, attractorMode) == 164U);
        assert(offsetof(SculptureProgramParamsGpu, attractorStrength) == 168U);
        assert(offsetof(SculptureProgramParamsGpu, chromaBreath) == 172U);
        assert(offsetof(SculptureProgramParamsGpu, lumaDrift) == 176U);
        assert(offsetof(SculptureProgramParamsGpu, rotorAlpha) == 180U);
        assert(offsetof(SculptureProgramParamsGpu, rotorBeta) == 184U);
        assert(offsetof(SculptureProgramParamsGpu, rotorTheta4D) == 188U);

        // SculptureFrameGpu
        assert(offsetof(SculptureFrameGpu, abiVersion) == 0U);
        assert(offsetof(SculptureFrameGpu, byteSize) == 4U);
        assert(offsetof(SculptureFrameGpu, sampleCount) == 8U);
        assert(offsetof(SculptureFrameGpu, generation) == 12U);
        assert(offsetof(SculptureFrameGpu, time) == 16U);
        assert(offsetof(SculptureFrameGpu, morph) == 20U);
        assert(offsetof(SculptureFrameGpu, deltaSeconds) == 24U);
        assert(offsetof(SculptureFrameGpu, reservedF32) == 28U);

        // SculptureSampleGpu
        assert(offsetof(SculptureSampleGpu, positionRadius) == 0U);
        assert(offsetof(SculptureSampleGpu, colorTint) == 16U);
        assert(offsetof(SculptureSampleGpu, normalVector) == 32U);
        assert(offsetof(SculptureSampleGpu, velocity) == 48U);

        // PackedSculptureSnapshot
        assert(offsetof(PackedSculptureSnapshot, frame) == 0U);
        assert(offsetof(PackedSculptureSnapshot, activeInstanceCount) == 32U);
        assert(offsetof(PackedSculptureSnapshot, reserved0) == 36U);
        assert(offsetof(PackedSculptureSnapshot, reserved1) == 40U);
        assert(offsetof(PackedSculptureSnapshot, reserved2) == 44U);
        assert(offsetof(PackedSculptureSnapshot, samples) == 48U);

        std::cout << "  [PASS] Member byte offset verification.\n";
    }

    // -------------------------------------------------------------------------
    // Test 3: Enum Numeric ID Parity
    // -------------------------------------------------------------------------
    {
        assert(innerId(InnerMap::Identity) == kInnerIdentity);
        assert(innerId(InnerMap::Square) == kInnerSquare);
        assert(innerId(InnerMap::Cube) == kInnerCube);
        assert(innerId(InnerMap::Sin) == kInnerSin);
        assert(innerId(InnerMap::Cos) == kInnerCos);
        assert(innerId(InnerMap::Sinh) == kInnerSinh);
        assert(innerId(InnerMap::Cosh) == kInnerCosh);
        assert(innerId(InnerMap::Tanh) == kInnerTanh);
        assert(innerId(InnerMap::Exp) == kInnerExp);
        assert(innerId(InnerMap::Invert) == kInnerInvert);
        assert(innerId(InnerMap::Kaleidoscope) == kInnerKaleidoscope);
        assert(innerId(InnerMap::Log) == kInnerLog);
        assert(innerId(InnerMap::Henon) == kInnerHenon);
        assert(innerId(InnerMap::Clifford) == kInnerClifford);
        assert(innerId(InnerMap::Lissajous) == kInnerLissajous);
        assert(innerId(InnerMap::Mandelbox) == kInnerMandelbox);
        assert(innerId(InnerMap::Gyroid) == kInnerGyroid);
        assert(innerId(InnerMap::Drop) == kInnerDrop);
        assert(innerId(InnerMap::Mobius) == kInnerMobius);
        assert(innerId(InnerMap::QuaternionJulia) == kInnerQuaternionJulia);
        assert(innerId(InnerMap::QuaternionMandelbrot) == kInnerQuaternionMandelbrot);
        assert(innerId(InnerMap::OctonionFeedback) == kInnerOctonionFeedback);
        assert(innerId(InnerMap::PoincareHyperbolic) == kInnerPoincareHyperbolic);
        assert(innerId(InnerMap::KleinProjective) == kInnerKleinProjective);
        assert(innerId(InnerMap::CalabiYauQuintic) == kInnerCalabiYauQuintic);
        assert(innerId(InnerMap::OctonionCayley) == kInnerOctonionCayley);
        assert(innerId(InnerMap::CliffordHopf) == kInnerCliffordHopf);
        assert(innerId(InnerMap::LorenzAttractor) == kInnerLorenzAttractor);
        assert(innerId(InnerMap::RosslerAttractor) == kInnerRosslerAttractor);
        assert(innerId(InnerMap::AizawaAttractor) == kInnerAizawaAttractor);
        assert(innerId(InnerMap::ChenAttractor) == kInnerChenAttractor);
        assert(innerId(InnerMap::ReactionDiffusionTuring) == kInnerReactionDiffusionTuring);
        assert(innerId(InnerMap::HyperbolicMandelboxFold) == kInnerHyperbolicMandelboxFold);
        assert(innerId(InnerMap::HyperbolicExponentialHomotopy) == kInnerHyperbolicExponentialHomotopy);
        assert(innerId(InnerMap::OctonionAssociatorManifold) == kInnerOctonionAssociatorManifold);
        assert(innerId(InnerMap::HolomorphicPotential) == kInnerHolomorphicPotential);
        assert(innerId(InnerMap::HyperbolicHoneycomb) == kInnerHyperbolicHoneycomb);

        assert(reductionId(ReductionMode::Torus) == kReductionTorus);
        assert(reductionId(ReductionMode::Grid) == kReductionGrid);
        assert(reductionId(ReductionMode::Clamp) == kReductionClamp);

        assert(seedId(SeedType::Border) == 0U);
        assert(seedId(SeedType::WaveRing) == 1U);
        assert(seedId(SeedType::Cross) == 2U);
        assert(seedId(SeedType::Dipole) == kSeedDipole);
        assert(seedId(SeedType::Airy) == kSeedAiry);
        assert(seedId(SeedType::Lissajous) == kSeedLissajous);
        assert(seedId(SeedType::Attractor) == kSeedAttractor);
        assert(seedId(SeedType::Hopf) == kSeedHopf);
        assert(seedId(SeedType::HyperSphere4D) == kSeedHyperSphere4D);
        assert(seedId(SeedType::CrossPolytope4D) == kSeedCrossPolytope4D);
        assert(seedId(SeedType::TorusKnotPQ) == kSeedTorusKnotPQ);
        assert(seedId(SeedType::ChladniCymatics) == kSeedChladni);
        assert(seedId(SeedType::TuringPerturbation) == kSeedTuringPerturbation);
        assert(seedId(SeedType::JuliaQuaternionicSlice) == kSeedJuliaQuaternionicSlice);
        assert(seedId(SeedType::OctonionFibrationS7) == kSeedOctonionFibrationS7);
        assert(seedId(SeedType::FibonacciPhyllotaxis) == kSeedFibonacciPhyllotaxis);
        assert(seedId(SeedType::KuramotoSynchronization) == kSeedKuramotoSynchronization);
        assert(seedId(SeedType::NavierStokesVortex) == kSeedNavierStokesVortex);
        assert(seedId(SeedType::HyperbolicTessellation) == kSeedHyperbolicTessellation);
        assert(seedId(SeedType::CalabiYauManifold) == kSeedCalabiYauManifold);
        assert(seedId(SeedType::QuantumProbabilityCloud) == kSeedQuantumProbabilityCloud);

        assert(colorEffectId(ColorEffectType::StandardHSV) == 0U);
        assert(colorEffectId(ColorEffectType::DistanceHSV) == 1U);
        assert(colorEffectId(ColorEffectType::ChannelSwap) == 2U);
        assert(colorEffectId(ColorEffectType::Glitch) == 3U);
        assert(colorEffectId(ColorEffectType::ThermalHologram) == 4U);
        assert(colorEffectId(ColorEffectType::Vaporwave) == 5U);
        assert(colorEffectId(ColorEffectType::GoldenRatio) == 6U);
        assert(colorEffectId(ColorEffectType::HopfFibration) == 7U);
        assert(colorEffectId(ColorEffectType::QuaternionCurvature) == kColorQuaternionCurvature);
        assert(colorEffectId(ColorEffectType::ThinFilmIridescence) == kColorThinFilmIridescence);
        assert(colorEffectId(ColorEffectType::ChromaticDispersion) == kColorChromaticDispersion);

        std::cout << "  [PASS] Enum numeric ID parity.\n";
    }

    // -------------------------------------------------------------------------
    // Test 4: Host-to-GPU Packing Validation
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams params{};
        params.pre = ComplexAffine{1.2f, -0.3f, 0.4f, -0.1f};
        params.post = ComplexAffine{0.9f, 0.2f, -0.05f, 0.08f};
        params.inner = InnerMap::HolomorphicPotential;
        params.innerB = InnerMap::OctonionAssociatorManifold;
        params.reduction = ReductionMode::Grid;
        params.seedType = SeedType::ChladniCymatics;
        params.seedTypeB = SeedType::HyperSphere4D;
        params.colorEffect = ColorEffectType::ChromaticDispersion;
        params.enable4D = 1;
        params.feedbackIterations = 5;
        params.latentW = 0.75f;
        params.topologyBlend = 0.42f;
        params.seedWidth = 0.68f;
        params.seedAlpha = 0.33f;
        params.seedBaseline = 0.06f;
        params.seedPulseFrequency = 0.25f;
        params.seedPulseAmplitude = 0.45f;
        params.hueRotation = 0.15f;
        params.hueSpeed = 0.04f;
        params.worldScale = 1.35f;
        params.radiusScale = 0.85f;
        params.temporalFeedbackBlend = 0.92f;
        params.temporalReset = true;
        params.advectionSpeed = 0.12f;
        params.curlStrength = 0.55f;
        params.trailDecay = 0.94f;
        params.kineticViscosity = 0.08f;
        params.stageMask = 0x003F;

        SculptureProgramParamsGpu gpuParams = packProgramParams(params);

        assert(gpuParams.abiVersion == kVersion);
        assert(gpuParams.byteSize == kProgramParamsBytes);
        assert(gpuParams.innerId == kInnerHolomorphicPotential);
        assert(gpuParams.innerIdB == kInnerOctonionAssociatorManifold);
        assert(gpuParams.reductionId == kReductionGrid);
        assert(gpuParams.seedId == kSeedChladni);
        assert(gpuParams.seedIdB == kSeedHyperSphere4D);
        assert(gpuParams.colorEffectId == kColorChromaticDispersion);
        assert(gpuParams.enable4D == 1U);
        assert(gpuParams.feedbackIterations == 5U);
        assertFloatEqual(gpuParams.latentW, 0.75f, 1e-5f, "gpuParams.latentW");
        assertFloatEqual(gpuParams.topologyBlend, 0.42f, 1e-5f, "gpuParams.topologyBlend");

        assertFloatEqual(gpuParams.preAffine[0], 1.2f, 1e-5f, "gpuParams.preAffine[0]");
        assertFloatEqual(gpuParams.preAffine[1], -0.3f, 1e-5f, "gpuParams.preAffine[1]");
        assertFloatEqual(gpuParams.preAffine[2], 0.4f, 1e-5f, "gpuParams.preAffine[2]");
        assertFloatEqual(gpuParams.preAffine[3], -0.1f, 1e-5f, "gpuParams.preAffine[3]");

        assertFloatEqual(gpuParams.postAffine[0], 0.9f, 1e-5f, "gpuParams.postAffine[0]");
        assertFloatEqual(gpuParams.postAffine[1], 0.2f, 1e-5f, "gpuParams.postAffine[1]");
        assertFloatEqual(gpuParams.postAffine[2], -0.05f, 1e-5f, "gpuParams.postAffine[2]");
        assertFloatEqual(gpuParams.postAffine[3], 0.08f, 1e-5f, "gpuParams.postAffine[3]");

        assertFloatEqual(gpuParams.dynamicsSeed[0], params.patternSpeed, 1e-5f, "gpuParams.dynamicsSeed[0]");
        assertFloatEqual(gpuParams.dynamicsSeed[1], 0.68f, 1e-5f, "gpuParams.dynamicsSeed[1]");
        assertFloatEqual(gpuParams.dynamicsSeed[2], 0.33f, 1e-5f, "gpuParams.dynamicsSeed[2]");
        assertFloatEqual(gpuParams.dynamicsSeed[3], 0.06f, 1e-5f, "gpuParams.dynamicsSeed[3]");

        assertFloatEqual(gpuParams.pulseMaterial[0], 0.25f, 1e-5f, "gpuParams.pulseMaterial[0]");
        assertFloatEqual(gpuParams.pulseMaterial[1], 0.45f, 1e-5f, "gpuParams.pulseMaterial[1]");
        assertFloatEqual(gpuParams.pulseMaterial[2], 0.15f, 1e-5f, "gpuParams.pulseMaterial[2]");
        assertFloatEqual(gpuParams.pulseMaterial[3], 0.04f, 1e-5f, "gpuParams.pulseMaterial[3]");

        assertFloatEqual(gpuParams.outputScale[0], 1.35f, 1e-5f, "gpuParams.outputScale[0]");
        assertFloatEqual(gpuParams.outputScale[1], 0.85f, 1e-5f, "gpuParams.outputScale[1]");
        assertFloatEqual(gpuParams.outputScale[2], 0.92f, 1e-5f, "gpuParams.outputScale[2]");
        assertFloatEqual(gpuParams.outputScale[3], 1.0f, 1e-5f, "gpuParams.outputScale[3]"); // temporalReset

        assertFloatEqual(gpuParams.kineticFlow[0], 0.12f, 1e-5f, "gpuParams.kineticFlow[0]");
        assertFloatEqual(gpuParams.kineticFlow[1], 0.55f, 1e-5f, "gpuParams.kineticFlow[1]");
        assertFloatEqual(gpuParams.kineticFlow[2], 0.94f, 1e-5f, "gpuParams.kineticFlow[2]");
        assertFloatEqual(gpuParams.kineticFlow[3], 0.08f, 1e-5f, "gpuParams.kineticFlow[3]");

        assertFloatEqual(gpuParams.chromaBreath, params.chromaBreath, 1e-5f, "gpuParams.chromaBreath");
        assertFloatEqual(gpuParams.lumaDrift, params.lumaDrift, 1e-5f, "gpuParams.lumaDrift");
        assertFloatEqual(gpuParams.rotorAlpha, params.rotorAlpha, 1e-5f, "gpuParams.rotorAlpha");
        assertFloatEqual(gpuParams.rotorBeta, params.rotorBeta, 1e-5f, "gpuParams.rotorBeta");
        assertFloatEqual(gpuParams.rotorTheta4D, params.rotorTheta4D, 1e-5f, "gpuParams.rotorTheta4D");

        std::cout << "  [PASS] Host-to-GPU packing validation.\n";
    }

    // -------------------------------------------------------------------------
    // Test 5: Snapshot and Sample Packing
    // -------------------------------------------------------------------------
    {
        SculptureSample sample{};
        sample.x = 1.1f;
        sample.y = -2.2f;
        sample.z = 3.3f;
        sample.radius = 0.05f;
        sample.r = 0.8f;
        sample.g = 0.6f;
        sample.b = 0.4f;
        sample.a = 1.0f;
        sample.nx = 0.0f;
        sample.ny = 1.0f;
        sample.nz = 0.0f;
        sample.nw = 0.0f;
        sample.vx = 0.01f;
        sample.vy = -0.02f;
        sample.vz = 0.03f;
        sample.vw = 0.005f;
        sample.materialRole = 3U;

        SculptureSampleGpu gpuSample = packSample(sample);
        assertFloatEqual(gpuSample.positionRadius[0], 1.1f, 1e-5f, "positionRadius.x");
        assertFloatEqual(gpuSample.positionRadius[1], -2.2f, 1e-5f, "positionRadius.y");
        assertFloatEqual(gpuSample.positionRadius[2], 3.3f, 1e-5f, "positionRadius.z");
        assertFloatEqual(gpuSample.positionRadius[3], 0.05f, 1e-5f, "positionRadius.r");

        assertFloatEqual(gpuSample.colorTint[0], 0.8f, 1e-5f, "colorTint.r");
        assertFloatEqual(gpuSample.colorTint[1], 0.6f, 1e-5f, "colorTint.g");
        assertFloatEqual(gpuSample.colorTint[2], 0.4f, 1e-5f, "colorTint.b");
        assertFloatEqual(gpuSample.colorTint[3], 1.0f, 1e-5f, "colorTint.a");

        assertFloatEqual(gpuSample.velocity[0], 0.01f, 1e-5f, "velocity.x");
        assertFloatEqual(gpuSample.velocity[1], -0.02f, 1e-5f, "velocity.y");
        assertFloatEqual(gpuSample.velocity[2], 0.03f, 1e-5f, "velocity.z");
        assertFloatEqual(gpuSample.velocity[3], 0.005f, 1e-5f, "velocity.w");
        assert(gpuSample.materialRole == 3U);

        std::cout << "  [PASS] Sample packing verification.\n";
    }

    std::cout << "[TestSculptureGpuAbiLayout] ALL 5 VERIFICATION SUITES PASSED (100%).\n";
    return 0;
}

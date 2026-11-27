#include <cmath>
#include <iostream>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/EnsoStroke.h"
#include "mgfx/procedural2B/patterns/FlowLines.h"
#include "mgfx/procedural2B/patterns/HarmonicCurves.h"
#include "mgfx/procedural2B/patterns/HoneycombVoronoi.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"
#include "mgfx/procedural2B/patterns/PathGraphBridge.h"
#include "mgfx/procedural2B/patterns/PhyllotaxisLSystem.h"
#include "mgfx/procedural2B/patterns/PolarRosette.h"
#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"
#include "mgfx/procedural2B/patterns/SpaceColonization.h"
#include "mgfx/procedural2B/patterns/StrataContours.h"
#include "mgfx/procedural2B/patterns/WaveInterference.h"
#include "mgfx/procedural2B/patterns/ZenSandField.h"

namespace {

bool require(bool cond, const char* msg) {
    if (!cond) {
        std::cerr << "[FAIL] " << msg << "\n";
        return false;
    }
    return true;
}

bool testSpaceColonizationAndMycelium() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::patterns;
    bool ok = true;

    const SeedTree rootSeed(0x2B0020261030ull);

    // 1. 3D Space Colonization Bonsai/Tree Crown:
    SpaceColonizationParams scLow{};
    scLow.activeFraction = 0.45f;
    const auto gLow = generateSpaceColonization(scLow, rootSeed.child("sc"));

    SpaceColonizationParams scHigh = scLow;
    scHigh.activeFraction = 1.0f;
    const auto gHigh = generateSpaceColonization(scHigh, rootSeed.child("sc"));
    const auto gHighRepeat = generateSpaceColonization(scHigh, rootSeed.child("sc"));

    ok &= require(gLow.nodes.size() > 5u && gHigh.nodes.size() >= gLow.nodes.size(),
                  "SpaceColonization failed to grow or scale monotonically with activeFraction");
    ok &= require(gHigh.nodes.size() == gHighRepeat.nodes.size() &&
                      gHigh.edges.size() == gHighRepeat.edges.size(),
                  "SpaceColonization is non-deterministic");
    ok &= require(gHigh.nodes.front().radius > scHigh.tipRadius,
                  "SpaceColonization root radius did not thicken under Murray's Law");

    // 2. MyceliumNetwork with loop-forming anastomosis bridges:
    MyceliumNetworkParams myc{};
    myc.sporeRootCount = 5u;
    myc.initialTipsPerSpore = 6u;
    myc.maxSteps = 50u;
    myc.anastomosisRadius = 0.085f;
    const auto gMyc = generateMyceliumNetwork(myc, rootSeed.child("mycelium"));

    std::size_t fusionBridges = 0u;
    for (const auto& e : gMyc.edges) {
        if (e.isAnastomosisBridge) ++fusionBridges;
    }
    ok &= require(gMyc.nodes.size() > 25u && fusionBridges >= 1u,
                  "MyceliumNetwork failed to form characteristic anastomosis hyphal loops");
    const auto sdfProbe = gMyc.querySdf2D({0.0f, 0.0f});
    ok &= require(std::isfinite(sdfProbe.signedDistance),
                  "MyceliumNetwork 2D spatial SDF returned non-finite distance");

    return ok;
}

bool testHoneycombVoronoiAndCircuits() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::patterns;
    bool ok = true;

    const SeedTree rootSeed(0x2B9988776655ull);

    // 3. Kumiko Asanoha & Lloyd-relaxed Voronoi:
    HoneycombVoronoiParams kumiko{};
    kumiko.mode = CellularPatternMode::KumikoAsanoha;
    kumiko.hexRadius = 0.25f;
    const auto fKumiko = generateHoneycombVoronoi(kumiko, rootSeed.child("kumiko"));
    ok &= require(!fKumiko.graph.cells.empty() && fKumiko.graph.edges.size() > 30u,
                  "KumikoAsanoha failed to emit cells and star fretwork edges");
    ok &= require(fKumiko.evaluateSdf2D({0.0f, 0.0f}).ribSignedDistance < 0.0f,
                  "KumikoAsanoha center hub should lie inside timber rib (< 0)");

    HoneycombVoronoiParams vor{};
    vor.mode = CellularPatternMode::LloydVoronoi;
    vor.voronoiSiteCount = 24u;
    vor.lloydRelaxationSteps = 3u;
    const auto fVor = generateHoneycombVoronoi(vor, rootSeed.child("voronoi"));
    ok &= require(fVor.graph.cells.size() == fVor.voronoiSites.size(),
                  "LloydVoronoi clipped polygon cell count mismatch");

    // 4. 45-degree Octilinear Mandala Circuit Router:
    CircuitRouterParams circuit{};
    circuit.symmetry = CircuitSymmetryMode::MandalaD4;
    circuit.busBundleCount = 6u;
    circuit.lanesPerBundle = 3u;
    const auto gCircuit = generateCircuitPattern(circuit, rootSeed.child("circuit"));

    std::size_t viaCount = 0u;
    for (const auto& nd : gCircuit.nodes) {
        if (nd.kind == math2B::PatternNodeKind::ViaPad) ++viaCount;
    }
    ok &= require(gCircuit.edges.size() >= 24u && viaCount >= 16u,
                  "CircuitRouter failed to emit multi-lane buses and annular via pads");

    // Verify D4 mandala symmetry on circuit 2D SDF:
    const auto sXY = gCircuit.querySdf2D({0.42f, 0.19f});
    const auto sYX = gCircuit.querySdf2D({0.19f, 0.42f});
    const auto sNeg = gCircuit.querySdf2D({-0.42f, -0.19f});
    ok &= require(std::abs(sXY.signedDistance - sYX.signedDistance) < 1.0e-4f &&
                      std::abs(sXY.signedDistance - sNeg.signedDistance) < 1.0e-4f,
                  "CircuitRouter MandalaD4 violated 8-fold dihedral symmetry");

    return ok;
}

bool testPhyllotaxisLSystemSandAndReactionDiffusion() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::patterns;
    bool ok = true;

    const SeedTree rootSeed(0x2B1122334455ull);

    // 5. Golden-angle Phyllotaxis & 3D L-System:
    PhyllotaxisParams phy{};
    phy.organCount = 55u;
    const auto organs = generatePhyllotaxisSpiral(phy, rootSeed.child("lotus"));
    ok &= require(organs.size() == 55u &&
                      glm::length(organs.back().position) > glm::length(organs.front().position),
                  "PhyllotaxisSpiral organ count or radial ordering invalid");

    BracketedLSystemParams lsys{};
    lsys.iterations = 3u;
    const auto lsysRes = generateBracketedLSystem(lsys, rootSeed.child("lsys"));
    ok &= require(lsysRes.graph.nodes.size() > 10u && !lsysRes.attachments.empty(),
                  "BracketedLSystem failed to expand 3D branches and leaf attachments");

    // 6. Kare-sansui ZenSandField (default finite-difference + Wave-B exact analytical gradient):
    ZenSandFieldParams sandParams{};
    sandParams.stones = {
        {.center = {-0.5f, 0.0f}, .radii = {0.40f, 0.28f}, .rotationRadians = 0.3f},
        {.center = { 0.4f, 0.1f}, .radii = {0.30f, 0.25f}, .rotationRadians = -0.4f},
    };
    const ZenSandField sand(sandParams, rootSeed.child("sand"));
    const auto insideStone = sand.evaluate({-0.5f, 0.0f});
    const auto openGravel = sand.evaluate({2.2f, -1.5f});
    ok &= require(insideStone.stoneSignedDistance < 0.0f &&
                      openGravel.stoneSignedDistance > 1.0f &&
                      std::abs(glm::length(openGravel.normal) - 1.0f) < 1.0e-4f,
                  "ZenSandField SDF or normal evaluation invalid");

    ZenSandFieldParams sandAnalyticalParams = sandParams;
    sandAnalyticalParams.analyticalGradient = true;
    const ZenSandField sandAnalytical(sandAnalyticalParams, rootSeed.child("sand"));
    for (const mgfx::math::vec2 probe : {mgfx::math::vec2{2.2f, -1.5f},
                                         mgfx::math::vec2{-0.08f, 0.22f},
                                         mgfx::math::vec2{0.92f, 0.54f}}) {
        const auto sFd = sand.evaluate(probe);
        const auto sAn = sandAnalytical.evaluate(probe);
        ok &= require(std::abs(sFd.height - sAn.height) < 1.0e-6f &&
                          std::abs(sFd.stoneSignedDistance - sAn.stoneSignedDistance) < 1.0e-6f &&
                          glm::dot(sFd.normal, sAn.normal) > 0.9995f,
                      "ZenSandField analytical C1 gradient disagreed with central finite difference");
    }

    // 7. Toroidal Gray-Scott Reaction-Diffusion (single-thread vs TaskGraph equivalence):
    ReactionDiffusionParams rd{};
    rd.preset = GrayScottPreset::Coral;
    rd.width = 64u;
    rd.height = 64u;
    rd.steps = 120u;

    mgfx::core::TaskGraph pool(4u);
    const auto fieldSerial = solveReactionDiffusion(rd, rootSeed.child("rd"), nullptr);
    const auto fieldParallel = solveReactionDiffusion(rd, rootSeed.child("rd"), &pool);

    float maxDiff = 0.0f;
    for (std::size_t i = 0; i < fieldSerial.v.size(); ++i) {
        maxDiff = std::max(maxDiff, std::abs(fieldSerial.v[i] - fieldParallel.v[i]));
    }
    ok &= require(maxDiff < 1.0e-6f && (fieldSerial.vMax - fieldSerial.vMin) > 0.05f,
                  "ReactionDiffusion serial vs TaskGraph mismatch or flat morphogen contrast");

    // Seamless periodic boundary wrap check:
    const auto sLeft = fieldParallel.samplePeriodic({0.0f, 0.37f});
    const auto sRight = fieldParallel.samplePeriodic({1.0f, 0.37f});
    ok &= require(std::abs(sLeft.vNormalized - sRight.vNormalized) < 1.0e-5f,
                  "ReactionDiffusion periodic UV wrap seam mismatch");

    return ok;
}

bool testContemplativePatternFamiliesAndGraphBridge() {
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::patterns;
    bool ok = true;

    const SeedTree rootSeed(0x2B20261101ull);
    PatternGenerationLimits limits{};
    limits.maxPathSamples = 16'384u;
    limits.maxWorkUnits = 32'000'000ull;
    limits.maxWorkingBytes = 16ull * 1024u * 1024u;

    // 1. EnsoStroke: open calligraphy arc with unbridged gap & monotonic arc-length
    const auto enso = generateEnsoStroke(EnsoStrokeParams{}, rootSeed.child("enso"), limits);
    ok &= require(enso.has_value() && !enso->path.closed && enso->path.samples.size() == 97u &&
                      enso->path.samples.back().arcLength > 3.0f,
                  "EnsoStroke failed to emit open tapered stroke with positive arc length");

    // 2. WaveInterference: periodic boundary wrap & quasicrystal center crest
    WaveInterferenceParams waveP{};
    waveP.preset = WavePreset::NodalPlate;
    const auto nodal = generateWaveInterference(waveP, rootSeed.child("nodal"));
    ok &= require(nodal.has_value() && nodal->boundary == WaveBoundary::Periodic,
                  "WaveInterference NodalPlate failed to construct periodic field");
    if (nodal) {
        const auto wL = nodal->evaluate({-1.0f, 0.25f});
        const auto wR = nodal->evaluate({1.0f, 0.25f});
        ok &= require(std::abs(wL.value - wR.value) < 1.0e-5f &&
                          glm::length(wL.gradient - wR.gradient) < 1.0e-4f,
                      "WaveInterference periodic boundary value or gradient mismatch");
    }
    WaveInterferenceParams quasiP{};
    quasiP.preset = WavePreset::Quasicrystal;
    const auto quasi = generateWaveInterference(quasiP, rootSeed.child("quasi"));
    ok &= require(quasi.has_value() && std::abs(quasi->evaluate({0.0f, 0.0f}).value - 1.0f) < 1.0e-5f,
                  "WaveInterference Quasicrystal failed to crest at panel center");

    // 2b. Wave-B GyroidSlice (6-wave planar Schoen Gyroid slice) + LatticeRipple canonical half-plane:
    WaveInterferenceParams gyroidP{};
    gyroidP.preset = WavePreset::GyroidSlice;
    gyroidP.gyroidNormal = {1.0f, 1.0f, 1.0f};
    gyroidP.gyroidCycles = 3.0f;
    gyroidP.gyroidSliceOffset = 0.25f;
    const auto gyroid = generateWaveInterference(gyroidP, rootSeed.child("gyroid"));
    ok &= require(gyroid.has_value() && gyroid->termCount == 6u,
                  "WaveInterference GyroidSlice failed to construct 6-wave planar field");
    if (gyroid) {
        const mgfx::math::vec2 gProbe{0.23f, -0.37f};
        const float eps = 5.0e-4f;
        const auto g0 = gyroid->evaluate(gProbe);
        const float gdx = (gyroid->evaluate(gProbe + mgfx::math::vec2(eps, 0.0f)).value -
                           gyroid->evaluate(gProbe - mgfx::math::vec2(eps, 0.0f)).value) /
                          (2.0f * eps);
        const float gdy = (gyroid->evaluate(gProbe + mgfx::math::vec2(0.0f, eps)).value -
                           gyroid->evaluate(gProbe - mgfx::math::vec2(0.0f, eps)).value) /
                          (2.0f * eps);
        ok &= require(std::abs(g0.value) <= 1.0001f &&
                          std::abs(g0.gradient.x - gdx) < 2.0e-2f &&
                          std::abs(g0.gradient.y - gdy) < 2.0e-2f,
                      "WaveInterference GyroidSlice value bound or analytical gradient invalid");
    }

    WaveInterferenceParams rippleP{};
    rippleP.preset = WavePreset::LatticeRipple;
    rippleP.maxMode = 3u;
    rippleP.rippleTerms = 6u;
    const auto ripple = generateWaveInterference(rippleP, rootSeed.child("ripple"));
    ok &= require(ripple.has_value() && ripple->termCount == 6u,
                  "WaveInterference LatticeRipple failed to select 6 distinct canonical modes");
    if (ripple) {
        for (std::uint32_t i = 0; i < ripple->termCount; ++i) {
            for (std::uint32_t j = i + 1u; j < ripple->termCount; ++j) {
                const auto& a = ripple->terms[i];
                const auto& b = ripple->terms[j];
                const bool collinear =
                    (a.cyclesU == b.cyclesU && a.cyclesV == b.cyclesV) ||
                    (a.cyclesU == -b.cyclesU && a.cyclesV == -b.cyclesV);
                ok &= require(!collinear, "LatticeRipple emitted duplicate or opposite-sign wavevector pair");
            }
        }
    }

    // 3. PolarRosette: closed rings with D_k petal-divisible sample counts & Wave-B tipHarmonic
    PolarRosetteParams rosP{};
    const auto rosette = generatePolarRosette(rosP, rootSeed.child("rosette"), limits);
    ok &= require(rosette.has_value() && rosette->paths.size() == rosP.ringCount,
                  "PolarRosette failed to generate expected ring count");
    if (rosette) {
        for (std::uint32_t i = 0; i < rosP.ringCount; ++i) {
            const auto& samples = rosette->paths[i].samples;
            const std::uint32_t petals = rosP.rings[i].petals;
            ok &= require(rosette->paths[i].closed && (samples.size() % petals) == 0u,
                          "PolarRosette ring must be closed and divisible by petal count");
            const std::size_t stride = samples.size() / petals;
            for (std::size_t s = 0; s < stride; ++s) {
                const float r0 = glm::length(samples[s].position - rosP.center);
                const float r1 = glm::length(samples[s + stride].position - rosP.center);
                ok &= require(std::abs(r0 - r1) < 1.0e-5f,
                              "PolarRosette violated exact D_k dihedral radial symmetry across petals");
            }
        }
    }

    PolarRosetteParams lotusTipP = rosP;
    lotusTipP.rings[0].tipHarmonic = 0.25f;
    lotusTipP.rings[1].tipHarmonic = -0.20f;
    const auto lotusTip = generatePolarRosette(lotusTipP, rootSeed.child("rosette-tip"), limits);
    ok &= require(lotusTip.has_value() && lotusTip->paths.size() == lotusTipP.ringCount,
                  "PolarRosette Wave-B tipHarmonic failed to generate");

    // 4. HarmonicCurves: open Harmonograph & closed Lissajous echoes
    const auto harm = generateHarmonicCurves(HarmonicCurvesParams{}, rootSeed.child("harm"), limits);
    ok &= require(harm.has_value() && harm->paths.size() == 1u && !harm->paths.front().closed &&
                      harm->paths.front().samples.front().halfWidth == 0.0f,
                  "HarmonicCurves Harmonograph failed to emit open tapered pendulum trace");

    HarmonicCurvesParams lissP{};
    lissP.mode = HarmonicMode::Lissajous;
    lissP.termsPerAxis = 1u;
    lissP.x[0] = {0.40f, 3.0f, 0.0f, 0.0f};
    lissP.y[0] = {0.40f, 2.0f, 1.5707963f, 0.0f};
    lissP.echoes = 4u;
    const auto liss = generateHarmonicCurves(lissP, rootSeed.child("liss"), limits);
    ok &= require(liss.has_value() && liss->paths.size() == 4u && liss->paths.front().closed,
                  "HarmonicCurves Lissajous failed to emit 4 closed nested echo paths");

    // 5. FlowLines: CurlNoise and VortexDipole streamline integration
    FlowLinesParams flowCurl{};
    flowCurl.fieldKind = FlowFieldKind::CurlNoise;
    const auto curlRes = generateFlowLines(flowCurl, rootSeed.child("flow-curl"), limits);
    ok &= require(curlRes.has_value() && !curlRes->paths.empty(),
                  "FlowLines CurlNoise failed to integrate streamlines");

    FlowLinesParams flowVortex{};
    flowVortex.fieldKind = FlowFieldKind::VortexDipole;
    const auto vortexRes = generateFlowLines(flowVortex, rootSeed.child("flow-vortex"), limits);
    ok &= require(vortexRes.has_value() && !vortexRes->paths.empty(),
                  "FlowLines VortexDipole failed to integrate streamlines");

    FlowLinesParams badFlow = flowCurl;
    badFlow.minSamplesPerLine = 2u;
    const auto badFlowRes = generateFlowLines(badFlow, rootSeed.child("flow-bad"), limits);
    ok &= require(!badFlowRes.has_value() &&
                      badFlowRes.error().reason == PatternGenerationFailure::InvalidInput,
                  "FlowLines failed to reject minSamplesPerLine < 3u");

    PatternGenerationLimits tinyWork = limits;
    tinyWork.maxWorkUnits = 4u;
    const auto cappedFlowRes = generateFlowLines(flowCurl, rootSeed.child("flow-cap"), tinyWork);
    ok &= require(!cappedFlowRes.has_value() &&
                      cappedFlowRes.error().reason == PatternGenerationFailure::WorkLimit,
                  "FlowLines failed to enforce maxWorkUnits budget");

    // 6. StrataContours: Jacobian-chained domain-warped gradient & Marching-Squares extraction
    StrataContoursParams strataP{};
    const auto strata = generateStrataContours(strataP, rootSeed.child("strata"), limits);
    ok &= require(strata.has_value() && !strata->paths.empty(),
                  "StrataContours failed to extract Marching-Squares iso-contours");
    if (strata) {
        const mgfx::math::vec2 probe{0.18f, -0.24f};
        const float eps = 1.0e-3f;
        const auto s0 = strata->field.evaluate(probe);
        const float dx = (strata->field.evaluate(probe + mgfx::math::vec2(eps, 0.0f)).value -
                          strata->field.evaluate(probe - mgfx::math::vec2(eps, 0.0f)).value) /
                         (2.0f * eps);
        const float dy = (strata->field.evaluate(probe + mgfx::math::vec2(0.0f, eps)).value -
                          strata->field.evaluate(probe - mgfx::math::vec2(0.0f, eps)).value) /
                         (2.0f * eps);
        ok &= require(std::abs(s0.gradient.x - dx) < 2.5e-2f &&
                          std::abs(s0.gradient.y - dy) < 2.5e-2f,
                      "StrataField Jacobian-chained analytical gradient disagreed with finite difference");
    }

    // 7. PathGraphBridge: lower SampledPath2D into PatternGraph with network contract & SDF index
    if (rosette) {
        const auto lowered = lowerPathsToPatternGraph(rosette->paths, PathGraphLoweringParams{}, limits);
        ok &= require(lowered.has_value() && lowered->validateNetworkContract() &&
                          !lowered->nodes.empty() && !lowered->edges.empty() &&
                          std::isfinite(lowered->querySdf2D({0.0f, 0.0f}).signedDistance),
                      "PathGraphBridge failed to lower SampledPath2D rings into a valid PatternGraph");
    }

    return ok;
}

} // namespace

int main() {
    if (!testSpaceColonizationAndMycelium() ||
        !testHoneycombVoronoiAndCircuits() ||
        !testPhyllotaxisLSystemSandAndReactionDiffusion() ||
        !testContemplativePatternFamiliesAndGraphBridge()) {
        return 1;
    }
    std::cout << "proc2B 13 pattern generators + PathGraphBridge tests: OK\n";
    return 0;
}

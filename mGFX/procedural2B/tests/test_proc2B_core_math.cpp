#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>

#include "mgfx/procedural2B/core/ModuleRegistry.h"
#include "mgfx/procedural2B/core/Proc2BTypes.h"
#include "mgfx/procedural2B/core/QualityBudgetMatrix.h"
#include "mgfx/procedural2B/core/SceneCompiler.h"
#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/procedural2B/math/ParallelTransportSpline.h"
#include "mgfx/procedural2B/math/PatternGraph.h"
#include "mgfx/procedural2B/math/ScalarField2D.h"
#include "mgfx/procedural2B/math/SdfPrimitives.h"

namespace {

bool require(bool cond, const char* msg) {
    if (!cond) std::cerr << "FAIL: " << msg << "\n";
    return cond;
}

bool testSha256AndRegistry() {
    using namespace mgfx::procedural2B;
    bool ok = true;
    ok &= require(
        sha256Hex(std::string_view{}) ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        "FIPS 180-4 empty string SHA-256 mismatch");
    ok &= require(
        sha256Hex(std::string_view{"abc"}) ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
        "FIPS 180-4 'abc' SHA-256 mismatch");
    ok &= require(isModuleCompiled(ModuleId::Core) && isModuleCompiled(ModuleId::Math),
                  "Core and Math Kconfig modules must report compiled-in");
    ok &= require(!kconfigModuleSummary().empty(), "kconfigModuleSummary must be non-empty");
    return ok;
}

bool testSeedTreeAndPrefixDensity() {
    using namespace mgfx::procedural2B;
    const SeedTree rootA(0x123456789ABCDEF0ull);
    const SeedTree rootB(0x123456789ABCDEF0ull);
    const SeedTree rootC(0x123456789ABCDEF1ull);

    bool ok = true;
    // Sibling independence: drawing 1,000 samples from "bay/0" does not affect "bay/1".
    auto s0 = rootA.child("bay/0").stream();
    for (int i = 0; i < 1000; ++i) (void)s0.nextU64();
    const std::uint64_t valAfterSiblingDraws = rootA.child("bay/1").stream().nextU64();
    const std::uint64_t valClean = rootB.child("bay/1").stream().nextU64();
    ok &= require(valAfterSiblingDraws == valClean,
                  "SeedTree sibling stream independence violated");
    ok &= require(valClean != rootC.child("bay/1").stream().nextU64(),
                  "distinct master seeds produced colliding child streams");

    // Prefix-stable van der Corput density sweep (0.4 <= 1.0 <= 1.6):
    const SeedTree bonsai = rootA.child("bonsai");
    std::vector<std::uint32_t> lowSet, medSet, highSet;
    for (std::uint32_t i = 0; i < 128u; ++i) {
        const float rank = bonsai.densityRank(i);
        if (rank < 0.25f) lowSet.push_back(i);
        if (rank < 0.55f) medSet.push_back(i);
        if (rank < 0.85f) highSet.push_back(i);
    }
    ok &= require(!lowSet.empty() && lowSet.size() < medSet.size() &&
                      medSet.size() < highSet.size(),
                  "densityRank must distribute monotonically across thresholds");
    for (std::uint32_t idx : lowSet) {
        ok &= require(std::find(medSet.begin(), medSet.end(), idx) != medSet.end() &&
                          std::find(highSet.begin(), highSet.end(), idx) != highSet.end(),
                      "prefix-stability violated across density sweep");
    }
    return ok;
}

bool testKeepoutAndScalarSdfMath() {
    using namespace mgfx;
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::math2B;

    bool ok = true;
    const BoxDeckKeepoutField keepout({0.0f, 1.2f, 0.0f}, {2.5f, 1.5f, 3.0f}, 0.0f, 0.4f);
    ok &= require(keepout.signedClearance({0.0f, 1.2f, 0.0f}) < -1.4f,
                  "center of keepout box must have negative signed clearance");
    ok &= require(!keepout.admitsObstacle({1.0f, 0.5f, 0.0f}, 0.5f),
                  "keepout box must reject interior obstacle");
    ok &= require(keepout.admitsObstacle({4.0f, 0.5f, 0.0f}, 0.8f),
                  "keepout box must admit exterior courtyard obstacle");
    ok &= require(keepout.isFlatFootingZone({1.5f, -2.0f}) &&
                      !keepout.isFlatFootingZone({5.0f, -2.0f}),
                  "flat footing zone classification mismatch");

    // Analytical noise gradient vs central finite difference:
    const math::vec2 pt{2.37f, -1.61f};
    const auto sample = gradientNoise2D(pt, 0x42u);
    constexpr float eps = 1.0e-3f;
    const float dfdx = (gradientNoise2D({pt.x + eps, pt.y}, 0x42u).value -
                        gradientNoise2D({pt.x - eps, pt.y}, 0x42u).value) / (2.0f * eps);
    const float dfdy = (gradientNoise2D({pt.x, pt.y + eps}, 0x42u).value -
                        gradientNoise2D({pt.x, pt.y - eps}, 0x42u).value) / (2.0f * eps);
    ok &= require(std::abs(sample.gradient.x - dfdx) < 2.0e-3f &&
                      std::abs(sample.gradient.y - dfdy) < 2.0e-3f,
                  "ScalarField2D analytical gradient disagrees with finite differences");

    // Seamless periodic wrap:
    const auto p0 = fbm2D({0.25f, 0.75f}, 3u, 0x99u, 2.0f, 0.5f, 4);
    const auto pWrap = fbm2D({4.25f, 4.75f}, 3u, 0x99u, 2.0f, 0.5f, 4);
    ok &= require(std::abs(p0.value - pWrap.value) < 1.0e-5f,
                  "periodic fbm2D failed seamless tile wrap");

    // Kumiko Asanoha D_6 60-degree rotational invariance:
    const math::vec2 q{0.21f, 0.11f};
    const float c60 = 0.5f;
    const float s60 = 0.8660254037844386f;
    const math::vec2 qRot{q.x * c60 - q.y * s60, q.x * s60 + q.y * c60};
    const float d0 = sdfKumikoAsanoha2D(q, 0.5f, 0.02f);
    const float d60 = sdfKumikoAsanoha2D(qRot, 0.5f, 0.02f);
    ok &= require(std::abs(d0 - d60) < 1.0e-5f,
                  "Kumiko Asanoha SDF violated 6-fold D_6 symmetry");
    return ok;
}

bool testBishopSplineAndPatternGraphAndCompiler() {
    using namespace mgfx;
    using namespace mgfx::procedural2B;
    using namespace mgfx::procedural2B::math2B;

    bool ok = true;
    // 1. S-curve spline with inflection point (where Frenet frames flip, Bishop frames stay smooth!):
    ParallelTransportSpline spline({
        {{0.0f, 0.0f, 0.0f}, 0.18f},
        {{0.5f, 1.0f, 0.2f}, 0.13f},
        {{-0.5f, 2.0f, -0.2f}, 0.08f},
        {{0.0f, 3.0f, 0.0f}, 0.04f},
    }, 8u);
    ok &= require(!spline.empty() && spline.totalLength() > 3.0f,
                  "ParallelTransportSpline failed length check");
    for (std::size_t i = 0; i < spline.samples().size(); ++i) {
        const auto& s = spline.samples()[i];
        ok &= require(std::abs(glm::length(s.tangent) - 1.0f) < 1.0e-4f &&
                          std::abs(glm::length(s.normal) - 1.0f) < 1.0e-4f &&
                          std::abs(glm::length(s.binormal) - 1.0f) < 1.0e-4f &&
                          std::abs(glm::dot(s.tangent, s.normal)) < 1.0e-4f,
                      "Bishop frame lost orthonormality");
        if (i > 0u) {
            // Adjacent normals must not flip 180 degrees across inflection!
            ok &= require(glm::dot(s.normal, spline.samples()[i - 1u].normal) > 0.7f,
                          "Bishop frame suffered sudden twist/flip");
        }
    }

    // 2. PatternGraph Murray's Law & spatial grid SDF equivalence:
    PatternGraph g;
    const auto nRoot = g.addNode({.position = {0, 0, 0}, .kind = PatternNodeKind::Root});
    const auto nMid  = g.addNode({.position = {0, 1, 0}});
    const auto nTipA = g.addNode({.position = {-0.6f, 2.0f, 0}});
    const auto nTipB = g.addNode({.position = {0.6f, 2.0f, 0}});
    (void)g.addEdge(nRoot, nMid);
    (void)g.addEdge(nMid, nTipA);
    (void)g.addEdge(nMid, nTipB);

    constexpr float kTipR = 0.03f;
    constexpr float kAlpha = 2.5f;
    g.solveTopologyAndMurrayRadii(kTipR, kAlpha, 1.0f);
    const float expectedJunctionR = std::pow(2.0f * std::pow(kTipR, kAlpha), 1.0f / kAlpha);
    ok &= require(g.nodes[nMid].strahlerOrder == 2u &&
                      std::abs(g.nodes[nMid].radius - expectedJunctionR) < 1.0e-5f,
                  "PatternGraph Strahler order or Murray's Law radius solver mismatch");
    ok &= require(g.extractSweptChains().size() == 2u,
                  "extractSweptChains should produce 1 primary trunk-to-tip chain + 1 secondary branch");

    const math::vec2 probe{0.25f, 1.4f};
    const auto brute = g.querySdf2D(probe);
    g.buildSpatialIndex2D({-1.5f, -0.5f}, {1.5f, 2.5f}, 16u, false);
    const auto indexed = g.querySdf2D(probe);
    ok &= require(std::abs(brute.signedDistance - indexed.signedDistance) < 1.0e-5f,
                  "PatternGraph 2D spatial grid disagreed with brute-force SDF");

    // 3. SceneCompiler 3-class tiering & validateScene:
    for (PerformanceTier tier : {PerformanceTier::Med, PerformanceTier::High}) {
        const auto budget = resolveQualityBudget(tier, 1.0f);
        SceneCompiler compiler("unit_test_world", 42ull, budget);

        SemanticMaterialSpec wall{};
        wall.name = "wall_backdrop";
        wall.role = SemanticMaterialRole::ArchitecturalBackdrop;
        wall.baseColorFactor = {0.3f, 0.32f, 0.35f, 1.0f};
        const auto wallMat = compiler.addSemanticMaterial(wall);

        SemanticMaterialSpec lotus{};
        lotus.name = "lotus_iridescent";
        lotus.role = SemanticMaterialRole::HeroIridescent;
        lotus.baseColorFactor = {0.9f, 0.7f, 0.8f, 1.0f};
        lotus.iridescenceFactor = 0.85f;
        const auto lotusMat = compiler.addSemanticMaterial(lotus);

        scene::MeshData quad{};
        quad.name = "test_quad";
        quad.vertices = {
            {{-1, 0, -1}, {0, 1, 0}, {0, 0}},
            {{ 1, 0, -1}, {0, 1, 0}, {1, 0}},
            {{ 1, 0,  1}, {0, 1, 0}, {1, 1}},
            {{-1, 0,  1}, {0, 1, 0}, {0, 1}},
        };
        quad.indices = {0, 2, 1, 0, 3, 2};
        const auto meshIdx = compiler.addMesh(std::move(quad));
        compiler.addObject("floor", meshIdx, wallMat);
        compiler.addObject("blossom", meshIdx, lotusMat);

        const auto compiled = compiler.finalize();
        ok &= require(compiled.receipt.sceneValidationPassed &&
                          compiled.receipt.validationErrorCount == 0u &&
                          compiled.receipt.contentSha256.size() == 64u,
                      "SceneCompiler output failed mgfx::scene::validateScene");
        if (tier == PerformanceTier::Med) {
            ok &= require(compiled.receipt.texturedUnlitMaterials == 1u &&
                              compiled.receipt.extendedPbrMaterials == 1u,
                          "Med tier must compile ArchitecturalBackdrop as TexturedUnlit and HeroIridescent as ExtendedPbr");
        } else {
            ok &= require(compiled.receipt.texturedUnlitMaterials == 0u &&
                              compiled.receipt.corePbrMaterials == 1u &&
                              compiled.receipt.extendedPbrMaterials == 1u,
                          "High tier must compile 100% CorePbr + ExtendedPbr");
        }
    }
    return ok;
}

} // namespace

int main() {
    if (!testSha256AndRegistry() ||
        !testSeedTreeAndPrefixDensity() ||
        !testKeepoutAndScalarSdfMath() ||
        !testBishopSplineAndPatternGraphAndCompiler()) {
        return 1;
    }
    std::cout << "proc2B core + math tests: OK ("
              << mgfx::procedural2B::kconfigModuleSummary() << ")\n";
    return 0;
}

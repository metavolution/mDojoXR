#include "mgfx/procedural2B/worlds/WorldAestheticScorer.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <string_view>
#include <vector>

namespace {
using namespace mgfx;
using namespace mgfx::procedural2B;
using namespace mgfx::procedural2B::worlds;
int checks = 0;
int failures = 0;

void require(bool condition, std::string_view message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}
bool near(float a, float b) { return std::abs(a - b) < 1.0e-5f; }
bool samePoint(const math::vec3& a, const math::vec3& b) {
    return near(a.x, b.x) && near(a.y, b.y) && near(a.z, b.z);
}
math::mat4 translated(float x, float y, float z) {
    math::mat4 m(1.0f);
    m[3] = math::vec4(x, y, z, 1.0f);
    return m;
}
CompiledWorld world() {
    CompiledWorld w;
    w.scene.meshes.emplace_back();
    w.scene.meshes[0].indices = {0, 1, 2};
    w.scene.objects.emplace_back();
    w.receipt.sceneValidationPassed = true;
    w.receipt.totalTriangles = 3;
    w.receipt.minKeepoutClearanceMeters = std::numeric_limits<float>::infinity();
    return w;
}
void rich(CompiledWorld& w, const std::vector<math::mat4>& models) {
    auto& instances = w.scene.objects[0].instanceAttributes;
    instances.resize(models.size());
    for (std::size_t i = 0; i < models.size(); ++i) instances[i].model = models[i];
}
struct Field final : ISpatialKeepoutField {
    mutable std::vector<math::vec3> samples;
    float value = -0.5f;
    float signedClearance(const math::vec3& p) const noexcept override {
        samples.push_back(p);
        return value;
    }
    bool isFlatFootingZone(const math::vec2&) const noexcept override { return false; }
};
bool equalScore(const WorldAestheticScore& a, const WorldAestheticScore& b) {
    return a.valid == b.valid && a.passesQualityGate == b.passesQualityGate &&
        a.summary == b.summary && near(a.budgetScore, b.budgetScore) &&
        near(a.executionClassScore, b.executionClassScore) &&
        near(a.luminanceContrastScore, b.luminanceContrastScore) &&
        near(a.keepoutClearanceScore, b.keepoutClearanceScore) &&
        near(a.spatialRhythmScore, b.spatialRhythmScore) &&
        near(a.overallScore, b.overallScore) &&
        near(a.triangleBudgetUtilization, b.triangleBudgetUtilization) &&
        near(a.vramBudgetUtilization, b.vramBudgetUtilization) &&
        near(a.luminanceContrastRatio, b.luminanceContrastRatio) &&
        near(a.instancingAmplification, b.instancingAmplification);
}
void quadrant() {
    auto w = world();
    rich(w, {translated(1, 0, 1), translated(-1, 0, 1),
             translated(-1, 0, -1), translated(1, 0, -1)});
    const auto result = scoreCompiledWorld(w, {}, nullptr);
    require(result.valid && near(result.spatialRhythmScore, 1.0f),
            "all rich instances populate four quadrants");
}
void authority() {
    auto w = world();
    rich(w, {translated(1, 0, 1), translated(-1, 0, -1)});
    auto& obj = w.scene.objects[0];
    obj.instanceTransforms = {translated(1, 0, 1), translated(1, 0, 1)};
    Field f;
    const auto result = scoreCompiledWorld(w, {}, &f);
    require(result.valid && near(result.spatialRhythmScore, 0.7f),
            "rich models override equal-length legacy models");
}
void composition() {
    auto w = world();
    auto& obj = w.scene.objects[0];
    obj.transform = math::mat4(1.0f);
    obj.transform[0] = math::vec4(0, 0, -1, 0);
    obj.transform[2] = math::vec4(1, 0, 0, 0);
    obj.transform[3] = math::vec4(3, 2, -1, 1);
    rich(w, {translated(2, 4, 5), translated(-2, 0, -5)});
    Field f;
    const auto result = scoreCompiledWorld(w, {}, &f);
    require(result.valid && f.samples.size() == 2 &&
            samePoint(f.samples[0], {8, 6, -3}) && samePoint(f.samples[1], {-2, 2, 1}),
            "sampled origins use group times model");
    require(near(result.spatialRhythmScore, 0.7f) && near(result.keepoutClearanceScore, 0.625f) &&
            !result.passesQualityGate, "composed quadrants and clearance have known scores");
    require(samePoint(math::vec3(obj.transform[3]), {3, 2, -1}) &&
            samePoint(math::vec3(obj.instanceAttributes[0].model[3]), {2, 4, 5}) &&
            w.receipt.totalTriangles == 3 && std::isinf(w.receipt.minKeepoutClearanceMeters),
            "scoring preserves input transforms and receipt");
}
void invalidField() {
    auto w = world();
    rich(w, {translated(1, 0, 1)});
    Field f;
    f.value = std::numeric_limits<float>::quiet_NaN();
    const auto result = scoreCompiledWorld(w, {}, &f);
    require(!result.valid && !result.passesQualityGate &&
            result.summary == "FAILED: non-finite instance position or keepout clearance" &&
            f.samples.size() == 1, "nonfinite sampled clearance is invalid");
}
void remaining() {
    const std::vector models{translated(1, 0, 1), translated(-1, 0, -1)};
    auto a = world();
    auto b = world();
    rich(a, models);
    b.scene.objects[0].instanceTransforms = models;
    Field af, bf;
    const auto baseline = scoreCompiledWorld(a, {}, &af);
    const auto legacy = scoreCompiledWorld(b, {}, &bf);
    require(baseline.valid && equalScore(baseline, legacy) && af.samples.size() == 2 &&
            bf.samples.size() == 2 && samePoint(af.samples[0], bf.samples[0]) &&
            samePoint(af.samples[1], bf.samples[1]), "equivalent legacy and rich scores and samples match");
    auto& obj = a.scene.objects[0];
    auto malformed = translated(0, 0, 0);
    malformed[3][0] = std::numeric_limits<float>::quiet_NaN();
    for (const std::vector<math::mat4>& shadow : std::vector<std::vector<math::mat4>>{
             {malformed}, {malformed, malformed, malformed}}) {
        obj.instanceTransforms = shadow;
        Field f;
        const auto score = scoreCompiledWorld(a, {}, &f);
        require(equalScore(score, baseline) && f.samples.size() == 2 &&
                samePoint(f.samples[0], af.samples[0]) && samePoint(f.samples[1], af.samples[1]),
                "shadowed legacy lengths and malformed models do not affect rich scores");
    }
    obj.instanceAttributes[1].model = malformed;
    Field invalid;
    const auto bad = scoreCompiledWorld(a, {}, &invalid);
    require(!bad.valid && !bad.passesQualityGate &&
            bad.summary == "FAILED: non-finite instance position or keepout clearance" &&
            invalid.samples.size() == 1, "nonfinite nonfirst rich origin is invalid");
    auto empty = world();
    empty.scene.objects[0].transform = translated(-2, 3, 4);
    Field ef;
    const auto implicit = scoreCompiledWorld(empty, {}, &ef);
    require(implicit.valid && ef.samples.size() == 1 && samePoint(ef.samples[0], {-2, 3, 4}) &&
            near(implicit.spatialRhythmScore, 0.55f), "empty streams sample group origin");
    empty.receipt.minKeepoutClearanceMeters = -0.4f;
    Field receiptField;
    const auto receipt = scoreCompiledWorld(empty, {}, &receiptField);
    require(receipt.valid && receiptField.samples.empty() && near(receipt.keepoutClearanceScore, 0.7f),
            "finite receipt clearance avoids field sampling");
    empty.receipt.minKeepoutClearanceMeters = std::numeric_limits<float>::infinity();
    Field disabledField;
    const CompositionScoreDomain domain{&empty, false};
    const auto disabled = scoreComposition(std::span<const CompositionScoreDomain>(&domain, 1), {}, &disabledField);
    require(disabled.valid && disabledField.samples.empty() && near(disabled.keepoutClearanceScore, 1.0f) &&
            near(disabled.spatialRhythmScore, implicit.spatialRhythmScore),
            "keepout opt-out avoids field sampling while retaining rhythm");
}
} // namespace
int main(int argc, char** argv) {
    const std::string_view selected = argc == 2 ? argv[1] : "all";
    if (selected == "all" || selected == "quadrant") quadrant();
    if (selected == "all" || selected == "authority") authority();
    if (selected == "all" || selected == "composition") composition();
    if (selected == "all" || selected == "invalid-field") invalidField();
    if (selected == "all") remaining();
    if (checks == 0) return 2;
    std::cout << "Spatial scoring: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

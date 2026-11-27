#include "mgfx/procedural2B/core/PlacementValidation.h"

#include <array>
#include <cstddef>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <string_view>

namespace {
using namespace mgfx;
using namespace mgfx::procedural2B;

int checks = 0;
int failures = 0;

void require(bool condition, std::string_view message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << '\n';
    }
}

math::mat4 translated(float x) {
    math::mat4 result(1.0f);
    result[3][0] = x;
    return result;
}

scene::Scene triangleScene() {
    scene::Scene scene;
    scene.meshes.emplace_back();
    auto& mesh = scene.meshes.back();
    mesh.vertices.resize(3);
    mesh.vertices[0].position = {0.0f, 0.0f, 0.0f};
    mesh.vertices[1].position = {0.1f, 0.0f, 0.0f};
    mesh.vertices[2].position = {0.0f, 0.0f, 0.1f};
    mesh.indices = {0, 1, 2};
    scene.objects.emplace_back();
    scene.objects.back().mesh = 0;
    return scene;
}

PlacementValidationPolicy policy() {
    PlacementValidationPolicy result;
    result.fieldLipschitz = 1.0f;
    result.maxDisplacementByObject = {0.0f};
    result.solidKindByObject = {PlacementSolidKind::OpenSurface};
    return result;
}

void richModels(scene::Scene& scene, std::initializer_list<math::mat4> models) {
    auto& records = scene.objects[0].instanceAttributes;
    records.resize(models.size());
    std::size_t index = 0;
    for (const auto& model : models) records[index++].model = model;
}

bool is(const PlacementValidationResult& result, PlacementStatus status, PlacementReason reason) {
    return result.status == status && result.reason == reason;
}

bool clearWithBound(const PlacementValidationResult& result) {
    return is(result, PlacementStatus::Clear, PlacementReason::None) &&
           result.clearanceLowerBound.has_value() && *result.clearanceLowerBound >= 0.0;
}

bool failedWithoutBound(const PlacementValidationResult& result, PlacementStatus status,
                        PlacementReason reason) {
    return is(result, status, reason) && !result.clearanceLowerBound.has_value();
}

void authorityAndBaselines() {
    const BoxDeckKeepoutField box({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    auto p = policy();
    p.protectedPoint = box.center();
    auto scene = triangleScene();
    scene.objects[0].transform = translated(2.0f);
    richModels(scene, {translated(2.0f), translated(-2.0f)});
    auto result = validatePlacement(scene, box, p);
    require(failedWithoutBound(result, PlacementStatus::Violation, PlacementReason::ClearanceViolation),
            "second rich instance must violate keepout");

    // A shorter legacy population cannot hide the second rich model.
    scene.objects[0].instanceTransforms = {translated(2.0f)};
    result = validatePlacement(scene, box, p);
    require(failedWithoutBound(result, PlacementStatus::Violation, PlacementReason::ClearanceViolation),
            "short legacy stream must not hide second rich instance");

    // With equal counts, distinct models still select rich values, not just the
    // correct count. The longer case also shadows a malformed legacy matrix.
    scene.objects[0].instanceTransforms = {translated(2.0f), translated(2.0f)};
    result = validatePlacement(scene, box, p);
    require(failedWithoutBound(result, PlacementStatus::Violation, PlacementReason::ClearanceViolation),
            "rich models must override shadowed legacy models");
    richModels(scene, {translated(2.0f)});
    auto invalidLegacy = math::mat4(1.0f);
    invalidLegacy[0][0] = std::numeric_limits<float>::quiet_NaN();
    scene.objects[0].instanceTransforms = {translated(-2.0f), invalidLegacy};
    scene.objects[0].instanceTints.assign(3, math::vec4(1.0f));
    scene.objects[0].instancePbrOverrides.assign(4, math::vec4(0.0f));
    result = validatePlacement(scene, box, p);
    require(clearWithBound(result), "short rich stream must override longer malformed legacy streams");

    scene.objects[0].instanceAttributes.clear();
    scene.objects[0].instanceTransforms.clear();
    scene.objects[0].transform = translated(4.0f);
    require(clearWithBound(validatePlacement(scene, box, p)), "implicit identity instance must remain clear");
    scene.objects[0].transform = translated(2.0f);
    scene.objects[0].instanceTransforms = {translated(2.0f), translated(-2.0f)};
    require(failedWithoutBound(validatePlacement(scene, box, p), PlacementStatus::Violation,
                               PlacementReason::ClearanceViolation),
            "second legacy instance must retain placement semantics");
}

void invalidAndBudget() {
    const EmptyKeepoutField empty;
    auto scene = triangleScene();
    auto p = policy();
    auto nonAffine = math::mat4(1.0f);
    nonAffine[0][3] = 0.5f;
    auto notFinite = math::mat4(1.0f);
    notFinite[0][0] = std::numeric_limits<float>::quiet_NaN();
    auto infinite = math::mat4(1.0f);
    infinite[3][0] = std::numeric_limits<float>::infinity();
    for (const auto& invalid : std::array{nonAffine, notFinite, infinite}) {
        richModels(scene, {math::mat4(1.0f), invalid});
        require(failedWithoutBound(validatePlacement(scene, empty, p), PlacementStatus::Unknown,
                                   PlacementReason::InvalidGeometry),
                "rich model must be affine and finite");
    }

    scene.objects[0].transform = math::mat4(1.0f);
    scene.objects[0].transform[0][0] = std::numeric_limits<float>::max();
    auto zeroScale = math::mat4(1.0f);
    zeroScale[0][0] = 0.0f;
    auto doubleScale = math::mat4(1.0f);
    doubleScale[0][0] = 2.0f;
    richModels(scene, {zeroScale, doubleScale});
    require(failedWithoutBound(validatePlacement(scene, empty, p), PlacementStatus::Unknown,
                               PlacementReason::InvalidGeometry),
            "composed rich model must stay finite");

    scene.objects[0].transform = math::mat4(1.0f);
    richModels(scene, {math::mat4(1.0f), math::mat4(1.0f)});
    p.maxWorkItems = 4; // Object, first instance, triangle, and field sample.
    const auto result = validatePlacement(scene, empty, p);
    require(failedWithoutBound(result, PlacementStatus::Unknown, PlacementReason::WorkLimit) &&
                result.workItems == 4,
            "work exhaustion after first rich instance must fail closed");
    p.maxWorkItems = 7;
    const auto exact = validatePlacement(scene, empty, p);
    require(clearWithBound(exact) && exact.workItems == 7,
            "two rich instances must clear at the exact work allowance");
}

void floorAndContainment() {
    const EmptyKeepoutField empty;
    auto scene = triangleScene();
    scene.objects[0].transform = translated(2.0f);
    richModels(scene, {translated(-2.0f), translated(1.0f)});
    scene.objects[0].instanceTransforms = {translated(-2.0f), translated(-2.0f)};
    auto p = policy();
    WalkableFloorExemption floor;
    floor.objectIndices = {0};
    floor.minWorld = {-1.0f, -0.1f, -1.0f};
    floor.maxWorld = {1.0f, 0.0f, 1.0f};
    p.walkableFloor = floor;
    const auto floorResult = validatePlacement(scene, empty, p);
    require(failedWithoutBound(floorResult, PlacementStatus::Unknown, PlacementReason::ExemptionOutsideDomain) &&
                floorResult.exemptTriangles == 1,
            "second rich floor instance must stay in exemption");

    const BoxDeckKeepoutField box({0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f});
    p = policy();
    p.protectedPoint = box.center();
    p.solidKindByObject[0] = PlacementSolidKind::ConservativeBounds;
    richModels(scene, {translated(2.0f), translated(-2.0f)});
    scene.objects[0].instanceTransforms = {translated(2.0f), translated(2.0f)};
    require(failedWithoutBound(validatePlacement(scene, box, p), PlacementStatus::Unknown,
                               PlacementReason::PossibleSolidContainment),
            "second rich conservative bounds must detect containment");
}
} // namespace

int main() {
    authorityAndBaselines();
    invalidAndBudget();
    floorAndContainment();
    std::cout << "Placement instances: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

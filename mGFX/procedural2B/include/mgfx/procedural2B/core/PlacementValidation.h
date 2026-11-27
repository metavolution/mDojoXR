#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "mgfx/procedural2B/core/SpatialKeepoutField.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::procedural2B {

enum class PlacementStatus { Clear, Violation, Unknown };
enum class PlacementReason {
    None, InvalidPolicy, InvalidGeometry, UnsupportedAnimation, InvalidField,
    ExemptionOutsideDomain, ClearanceViolation, WorkLimit, SubdivisionLimit,
    NoGeometry, UnknownSolidTopology, PossibleSolidContainment
};

// Explicit producer contract. Unknown never proves absence of solid occupancy.
// BoxGroups describes independent closed 24-vertex/36-index box components;
// ConservativeBounds accepts any mesh but may reject a harmless broad AABB.
enum class PlacementSolidKind { Unknown, OpenSurface, ConservativeBounds, BoxGroups };

// Only explicitly named objects may use this exemption. Every referenced
// triangle of such an object must lie entirely in this world-space box, whose
// top cannot exceed the deck elevation plus deckTolerance, and its bottom may
// extend at most 0.5 m below the deck. Do not include
// decorative objects, animated geometry, or a whole architectural domain.
struct WalkableFloorExemption {
    std::vector<std::size_t> objectIndices;
    math::vec3 minWorld{0.0f};
    math::vec3 maxWorld{0.0f};
    float deckTolerance = 0.001f;
};

struct PlacementValidationPolicy {
    // Caller attests that |f(a)-f(b)| <= fieldLipschitz * |a-b| in the
    // region being checked. ISpatialKeepoutField does not establish this.
    // nullopt means unknown and cannot certify clearance.
    std::optional<float> fieldLipschitz;
    // Caller-declared absolute error of signedClearance evaluations in meters.
    float fieldErrorBound = 0.0f;
    float requiredClearance = 0.0f;
    // One explicit world-space maximum displacement per scene object. The
    // caller owns the proof that it bounds every admitted wind deformation.
    std::vector<float> maxDisplacementByObject;
    std::optional<WalkableFloorExemption> walkableFloor;
    // One classification per object. A point supplied for a protected volume
    // must be strictly inside that connected volume. EmptyKeepoutField has none.
    std::vector<PlacementSolidKind> solidKindByObject;
    std::optional<math::vec3> protectedPoint;
    std::size_t maxWorkItems = 1000000u;
    std::uint32_t maxSubdivisionDepth = 16u;
};

struct PlacementValidationResult {
    PlacementStatus status = PlacementStatus::Unknown;
    PlacementReason reason = PlacementReason::InvalidPolicy;
    std::size_t objectIndex = 0u;
    std::size_t triangleIndex = 0u;
    std::size_t workItems = 0u;
    std::size_t exemptTriangles = 0u;
    // Conservative lower bound after displacement, present only for Clear and
    // at least one non-exempt triangle. It is not a measured exact distance.
    std::optional<double> clearanceLowerBound;
};

// Tests indexed triangle surfaces after object.transform * instance model.
// Nonempty rich instance models take precedence over legacy transforms; without
// an explicit stream the instance model is identity. Each authoritative model
// and its composition must be finite affine matrices.
// The field and displacement attestations must hold throughout the candidate's
// lifetime. Explicit solid kinds and an interior point additionally rule out
// complete containment of the connected protected volume by a solid component.
// Violation means the declared inflated clearance policy failed; maximum wind
// inflation is conservative and does not assert an actual collision occurred.
[[nodiscard]] PlacementValidationResult validatePlacement(
    const scene::Scene& scene, const ISpatialKeepoutField& field,
    const PlacementValidationPolicy& policy);

} // namespace mgfx::procedural2B

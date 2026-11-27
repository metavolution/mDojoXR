#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>

namespace mgfx::procedural2B {

enum class AdmissionFailure { InvalidInput, GeometryBudget, InstanceBudget,
    TextureBudget, MaterialBudget, ObjectBudget, Placement, Identity, ScratchBudget };

class GenerationAdmissionError : public std::runtime_error {
public:
    GenerationAdmissionError(AdmissionFailure reason, const std::string& message)
        : std::runtime_error(message), reason(reason) {}
    AdmissionFailure reason;
};

// Opt-in successor contract. Legacy callers retain their existing recipe policy.
// These are domain allowances; composition admission must also check their sum.
struct CompilerAdmissionPolicy {
    bool strict = false;
    std::size_t maxUniqueTriangles = 70'000;
    std::size_t maxVertices = 280'000;
    std::size_t maxGeometryBytes = 32 * 1024 * 1024;
    std::size_t maxInstances = 16'384;
    std::size_t maxObjects = 512;
    std::size_t maxMaterials = 128;
    std::string generatorVersion = "proc2b-successor-v1";
    std::string buildFingerprint = "source-unqualified";
    std::string numericPolicy = "ieee754-binary32-native-transcendentals";
};

struct ConstructionCost {
    std::size_t uniqueTriangles = 0;
    std::size_t vertices = 0;
    std::size_t geometryBytes = 0;
    std::size_t expandedTriangles = 0;
    std::size_t instances = 0;
};

} // namespace mgfx::procedural2B

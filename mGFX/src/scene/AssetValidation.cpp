// mgfx/src/scene/AssetValidation.cpp — see header for design.
//
// Cheap correctness sweep over a finished Scene. The render pipeline
// checks shader-facing vertex data and mesh/material references before native
// adoption. Degenerate but finite normals and tangents remain warnings.

#include "mgfx/scene/AssetValidation.h"

#include <cmath>
#include <cctype>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string_view>
#include <vector>

#include <glm/geometric.hpp>

#include "mgfx/core/Log.h"
#include "mgfx/MeshDataLimits.h"
#include "mgfx/scene/Scene.h"
#include "mgfx/scene/ObjectPoseBinding.h"
#include "mgfx/scene/SkinningTransform.h"
#include "mgfx/scene/TexturePayload.h"

namespace mgfx::scene {

namespace {

struct TextureSlotExpectation {
    const char*             slotName;
    TextureIndex MaterialDef::*slot;
    TextureSource::Role     expectedRole;
    bool                    expectedSrgb;
    bool                    allowLinearColor = false;
};

constexpr TextureSlotExpectation kTextureSlotExpectations[] = {
    {"baseColor",              &MaterialDef::baseColor,              TextureSource::Role::Color,      true,  true },
    {"metallicRoughness",      &MaterialDef::metallicRoughness,      TextureSource::Role::ScalarData, false},
    {"normal",                 &MaterialDef::normal,                 TextureSource::Role::Normal,     false},
    {"occlusion",              &MaterialDef::occlusion,              TextureSource::Role::ScalarData, false},
    {"emissive",               &MaterialDef::emissive,               TextureSource::Role::Color,      true,  true },
    {"transmissionTex",        &MaterialDef::transmissionTex,        TextureSource::Role::ScalarData, false},
    {"specularTex",            &MaterialDef::specularTex,            TextureSource::Role::ScalarData, false},
    {"specularColorTex",       &MaterialDef::specularColorTex,       TextureSource::Role::Color,      true,  true },
    {"thicknessTex",           &MaterialDef::thicknessTex,           TextureSource::Role::ScalarData, false},
    {"iridescenceTex",         &MaterialDef::iridescenceTex,         TextureSource::Role::ScalarData, false},
    {"iridescenceThicknessTex",&MaterialDef::iridescenceThicknessTex,TextureSource::Role::ScalarData, false},
    {"sheenColorTex",          &MaterialDef::sheenColorTex,          TextureSource::Role::Color,      true,  true },
    {"sheenRoughnessTex",      &MaterialDef::sheenRoughnessTex,      TextureSource::Role::ScalarData, false},
    {"clearcoatTex",           &MaterialDef::clearcoatTex,           TextureSource::Role::ScalarData, false},
    {"clearcoatRoughnessTex",  &MaterialDef::clearcoatRoughnessTex,  TextureSource::Role::ScalarData, false},
    {"clearcoatNormalTex",     &MaterialDef::clearcoatNormalTex,     TextureSource::Role::Normal,     false},
    {"anisotropyTex",          &MaterialDef::anisotropyTex,          TextureSource::Role::Anisotropy, false},
};

bool canonicalSha256(std::string_view value) noexcept {
    if (value.size() != 64u) return false;
    for (const char c : value) {
        const bool digit = c >= '0' && c <= '9';
        const bool lowerHex = c >= 'a' && c <= 'f';
        if (!digit && !lowerHex) return false;
    }
    return true;
}

const char* roleName(TextureSource::Role role) noexcept {
    switch (role) {
        case TextureSource::Role::Color:       return "Color";
        case TextureSource::Role::LinearColor: return "LinearColor";
        case TextureSource::Role::ScalarData:  return "ScalarData";
        case TextureSource::Role::Normal:      return "Normal";
        case TextureSource::Role::Anisotropy:  return "Anisotropy";
    }
    return "?";
}

bool isFiniteVec3(const math::vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
bool isFiniteVec4(const math::vec4& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w);
}
bool isFiniteVec2(const math::vec2& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y);
}

// Length-squared without sqrt. Cheap; we only need to compare against a
// minimum threshold (1e-12 catches zero-length without false-positiving
// on tiny-but-valid vectors).
float lengthSquared(const math::vec3& v) noexcept {
    return v.x*v.x + v.y*v.y + v.z*v.z;
}

void emit(ValidationReport& r, IssueSeverity sev, std::string where, std::string msg) {
    log::Level lvl = log::Level::Info;
    switch (sev) {
        case IssueSeverity::Warning: lvl = log::Level::Warn;  break;
        case IssueSeverity::Error:   lvl = log::Level::Error; break;
        default: break;
    }
    // Write to logger; also accumulate in the report.
    if (lvl == log::Level::Info)  log::info ("VALIDATE", "%s : %s", where.c_str(), msg.c_str());
    if (lvl == log::Level::Warn)  log::warn ("VALIDATE", "%s : %s", where.c_str(), msg.c_str());
    if (lvl == log::Level::Error) log::error("VALIDATE", "%s : %s", where.c_str(), msg.c_str());
    r.issues.push_back({sev, std::move(where), std::move(msg)});
}

void validateMesh(const Scene& scene, std::size_t meshIdx, ValidationReport& r) {
    const auto& m = scene.meshes[meshIdx];
    // Texture coordinates are passed to shader samplers without a finite-value
    // repair. A mesh shared by any textured object therefore needs finite UVs,
    // even if another object uses it without textures. Unused/untextured UVs
    // retain the existing warning-only policy.
    const auto hasTexturedUser = [&] {
        return std::any_of(scene.objects.begin(), scene.objects.end(), [&](const SceneObject& object) {
            if (object.mesh < 0 || static_cast<std::size_t>(object.mesh) != meshIdx ||
                object.material < 0 || static_cast<std::size_t>(object.material) >= scene.materials.size()) {
                return false; // Other validation reports invalid references.
            }
            const auto& material = scene.materials[static_cast<std::size_t>(object.material)];
            return std::any_of(std::begin(kTextureSlotExpectations), std::end(kTextureSlotExpectations),
                [&](const TextureSlotExpectation& slot) { return material.*(slot.slot) != kNoTexture; });
        });
    };
    if (m.vertices.empty()) {
        emit(r, IssueSeverity::Error,
              "meshes[" + std::to_string(meshIdx) + "].vertices",
              "empty vertex buffer — mesh would render nothing");
        return;
    }
    // Counts remain host-sized until both the draw ABI and byte products fit.
    // The shared native Mesh gate enforces the same limits before allocation.
    if (!meshElementCountFits(m.vertices.size(), sizeof(Vertex)) ||
        !meshElementCountFits(m.indices.size(), sizeof(std::uint32_t))) {
        emit(r, IssueSeverity::Error,
              "meshes[" + std::to_string(meshIdx) + "]",
              "vertex/index counts must be nonzero and fit uint32 and host byte limits");
        return;
    }
    if (m.indices.size() < 3 || m.indices.size() % 3 != 0) {
        emit(r, IssueSeverity::Error,
              "meshes[" + std::to_string(meshIdx) + "].indices",
              "index count " + std::to_string(m.indices.size()) +
              " is not a positive multiple of 3");
    }

    // Bound diagnostics, not admission coverage. Warnings must never consume
    // the error budget and hide a later non-finite position/normal/color/weight.
    constexpr std::size_t kMaxPerMesh = 4;
    std::size_t attributeErrors = 0;
    std::size_t attributeWarnings = 0;
    bool uvUsageChecked = false;
    bool needsFiniteUv = false;
    auto addIfRoom = [&](IssueSeverity sev, std::size_t v, const char* attr, const char* what) {
        auto& count = sev == IssueSeverity::Error ? attributeErrors : attributeWarnings;
        if (count >= kMaxPerMesh) return;
        emit(r, sev,
              "meshes[" + std::to_string(meshIdx) + "].vertices[" + std::to_string(v) + "]." + attr,
              what);
        ++count;
    };
    for (std::size_t i = 0; i < m.vertices.size(); ++i) {
        const auto& v = m.vertices[i];
        if (!isFiniteVec3(v.position))   addIfRoom(IssueSeverity::Error,   i, "position", "non-finite (NaN/Inf)");
        if (!isFiniteVec3(v.normal))     addIfRoom(IssueSeverity::Error,   i, "normal",   "non-finite (NaN/Inf)");
        if (!isFiniteVec2(v.uv)) {
            // Resolve consumers only for malformed UVs, once per mesh.
            if (!uvUsageChecked) {
                needsFiniteUv = hasTexturedUser();
                uvUsageChecked = true;
            }
            addIfRoom(needsFiniteUv ? IssueSeverity::Error : IssueSeverity::Warning,
                      i, "uv", "non-finite (NaN/Inf)");
        }
        if (!isFiniteVec4(v.color))      addIfRoom(IssueSeverity::Error,   i, "color",    "non-finite (NaN/Inf)");
        if (!isFiniteVec4(v.tangent))    addIfRoom(IssueSeverity::Warning, i, "tangent",  "non-finite (NaN/Inf)");
        if (!isFiniteVec4(v.weights))    addIfRoom(IssueSeverity::Error,   i, "weights",  "non-finite (NaN/Inf)");

        if (lengthSquared(v.normal) < 1e-12f) {
            addIfRoom(IssueSeverity::Warning, i, "normal", "zero-length normal — would NaN the BRDF; loader should drop or fix");
        }
        const math::vec3 tangent(v.tangent);
        if (lengthSquared(tangent) < 1e-12f) {
            addIfRoom(IssueSeverity::Warning, i, "tangent", "zero-length tangent — normal mapping will fall back to a synthetic frame");
        } else if (lengthSquared(v.normal) >= 1e-12f) {
            const float dotNT = std::abs(glm::dot(glm::normalize(v.normal), glm::normalize(tangent)));
            if (dotNT > 0.999f) {
                addIfRoom(IssueSeverity::Warning, i, "tangent", "tangent nearly parallel to normal — TBN frame is degenerate");
            }
        }
    }

    // Keep the original host count and scan all triangles even after warning
    // saturation. A late out-of-range index must still make hasErrors() true.
    const std::size_t maxValid = m.vertices.size();
    std::size_t rangeErrors = 0;
    std::size_t triWarnings = 0;
    for (std::size_t i = 0; m.indices.size() - i >= 3; i += 3) {
        const auto a = m.indices[i], b = m.indices[i+1], c = m.indices[i+2];
        if (a >= maxValid || b >= maxValid || c >= maxValid) {
            if (rangeErrors >= kMaxPerMesh) continue;
            emit(r, IssueSeverity::Error,
                  "meshes[" + std::to_string(meshIdx) + "].indices[" + std::to_string(i) + "]",
                  "index out of range (max valid = " + std::to_string(maxValid - 1) + ")");
            ++rangeErrors;
        } else if (a == b || b == c || a == c) {
            if (triWarnings >= kMaxPerMesh) continue;
            emit(r, IssueSeverity::Warning,
                  "meshes[" + std::to_string(meshIdx) + "].indices[" + std::to_string(i) + "]",
                  "degenerate triangle (two indices equal)");
            ++triWarnings;
        }
    }

    std::size_t chunkErrors = 0;
    for (std::size_t i = 0; i < m.chunks.size(); ++i) {
        const auto& chunk = m.chunks[i];
        if (!meshIndexRangeFits(m.indices.size(), chunk.firstIndex, chunk.indexCount) &&
            chunkErrors < kMaxPerMesh) {
            emit(r, IssueSeverity::Error,
                  "meshes[" + std::to_string(meshIdx) + "].chunks[" + std::to_string(i) + "]",
                  "chunk index span exceeds mesh index buffer");
            ++chunkErrors;
        }
    }
}

void validateObject(const Scene& scene, std::size_t objIdx, ValidationReport& r) {
    const auto& o = scene.objects[objIdx];
    const auto where = "objects[" + std::to_string(objIdx) + "]";
    if (!isValidVisibilityPolicy(o.visibility)) {
        emit(r, IssueSeverity::Error, where + ".visibility", "unknown visibility policy");
    }

    const bool meshValid =
        o.mesh >= 0 && static_cast<std::size_t>(o.mesh) < scene.meshes.size();
    if (!meshValid) {
        emit(r, IssueSeverity::Error, where + ".mesh",
              "mesh index " + std::to_string(o.mesh) + " out of range (have " +
              std::to_string(scene.meshes.size()) + " meshes)");
    }
    // Negative material means unassigned; validation permits it, although
    // Engine::adopt only publishes objects with an assigned material.
    if (o.material >= 0 && static_cast<std::size_t>(o.material) >= scene.materials.size()) {
        emit(r, IssueSeverity::Error, where + ".material",
              "material index " + std::to_string(o.material) + " out of range");
    }

    // Static adoption bakes object × instance tint into resident GPU data;
    // the per-draw tint guard cannot inspect that buffer afterward.
    const bool baseTintFinite = isFiniteVec4(o.baseColorTint);
    if (!baseTintFinite) {
        emit(r, IssueSeverity::Error, where + ".baseColorTint",
             "contains non-finite element (NaN/Inf)");
    }
    if (o.instanceAttributes.empty()) {
        for (std::size_t i = 0; i < o.instanceTints.size(); ++i) {
            const auto& tint = o.instanceTints[i];
            if (!isFiniteVec4(tint) ||
                (baseTintFinite && !isFiniteVec4(o.baseColorTint * tint))) {
                emit(r, IssueSeverity::Error,
                     where + ".instanceTints[" + std::to_string(i) + "]",
                     "tint or composed object tint is non-finite");
                break;
            }
        }
        for (std::size_t i = 0; i < o.instancePbrOverrides.size(); ++i) {
            const auto& pbr = o.instancePbrOverrides[i];
            // z is reserved for a bit-cast skinning offset, not a visual scalar.
            if (!std::isfinite(pbr.x) || !std::isfinite(pbr.y) || !std::isfinite(pbr.w)) {
                emit(r, IssueSeverity::Error,
                     where + ".instancePbrOverrides[" + std::to_string(i) + "]",
                     "metallic, roughness or emission is non-finite");
                break;
            }
        }
    }

    // The guide vertex shader uses COLOR_0 as one flat parameter block, not
    // interpolated color. Reject conflicting provoking vertices before any
    // GPU resources are allocated; generic color validation only warns.
    if (meshValid && o.material >= 0 &&
        static_cast<std::size_t>(o.material) < scene.materials.size() &&
        scene.materials[static_cast<std::size_t>(o.material)].analyticUnlitGuides) {
        const auto& vertices = scene.meshes[static_cast<std::size_t>(o.mesh)].vertices;
        if (o.hasSkinning) {
            emit(r, IssueSeverity::Error, where + ".hasSkinning",
                 "analytic guide surfaces do not support skinning");
        }
        if (!vertices.empty()) {
            const auto& params = vertices.front().color;
            const bool valid = isFiniteVec4(params) && params.x > 0.0f &&
                params.y > 0.0f && params.z >= 0.0f &&
                (params.w == 0.0f || params.w == 1.0f) &&
                (params.w == 0.0f ||
                 (params.z > 0.0f && params.z < params.x && params.z < params.y));
            if (!valid) {
                emit(r, IssueSeverity::Error, where + ".mesh",
                     "analytic guide parameters must be finite, positive and representable");
            } else {
                for (const auto& vertex : vertices) {
                    const auto& p = vertex.color;
                    if (p.x != params.x || p.y != params.y ||
                        p.z != params.z || p.w != params.w) {
                        emit(r, IssueSeverity::Error, where + ".mesh",
                             "analytic guide parameters must match across all vertices");
                        break;
                    }
                }
            }
        }
    }

    auto matrixFinite = [](const math::mat4& matrix) noexcept {
        const float* values = &matrix[0][0];
        for (int i = 0; i < 16; ++i) {
            if (!std::isfinite(values[i])) return false;
        }
        return true;
    };

    // A single NaN transform propagates into clip space and can make geometry
    // disappear non-locally, so reject the group transform and selected
    // instance transforms before the scene reaches GPU publication.
    const bool objectTransformFinite = matrixFinite(o.transform);
    if (!objectTransformFinite) {
        emit(r, IssueSeverity::Error, where + ".transform", "contains non-finite element (NaN/Inf)");
    }
    const auto poseNode = o.nodePose.nodeIndex;
    if (poseNode < -1 || (poseNode >= 0 &&
            static_cast<std::size_t>(poseNode) >= scene.nodes.size())) {
        emit(r, IssueSeverity::Error, where + ".nodePose.nodeIndex",
             "explicit pose node index is out of range");
    } else if (poseNode >= 0) {
        math::mat4 expected;
        if (!tryComposeObjectPoseTransform(o.nodePose,
                scene.nodes[static_cast<std::size_t>(poseNode)].globalTransform, expected)) {
            emit(r, IssueSeverity::Error, where + ".nodePose",
                 "bound model is not finite and float-representable");
        } else {
            // Both import/evaluation and validation resolve this same declared
            // mapping. A separately changed model must not silently rebind pose.
            bool matches = true;
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    matches &= o.transform[column][row] == expected[column][row];
            if (!matches)
                emit(r, IssueSeverity::Error, where + ".transform",
                     "model disagrees with explicit node pose and placement");
        }
    }
    if (o.instanceAttributes.empty()) {
        for (std::size_t i = 0; i < o.instanceTransforms.size(); ++i) {
            if (!matrixFinite(o.instanceTransforms[i])) {
                emit(r, IssueSeverity::Error,
                     where + ".instanceTransforms[" + std::to_string(i) + "]",
                     "contains non-finite element (NaN/Inf)");
                break;
            }
        }
    }
    for (std::size_t i = 0; i < o.instanceAttributes.size(); ++i) {
        const auto& instance = o.instanceAttributes[i];
        const bool modelFinite = matrixFinite(instance.model);
        const bool badModel = !modelFinite || (objectTransformFinite &&
                                               !matrixFinite(o.transform * instance.model));
        const bool badTint = !isFiniteVec4(instance.baseColorTint) ||
            (baseTintFinite && !isFiniteVec4(o.baseColorTint * instance.baseColorTint));
        // z can contain any bit pattern: skinned instances use it as a uint offset.
        const auto& pbr = instance.pbrOverride;
        const bool badPbr = !std::isfinite(pbr.x) || !std::isfinite(pbr.y) || !std::isfinite(pbr.w);
        const bool badVelocity = !isFiniteVec4(instance.velocity);
        if (!(badModel || badTint || badPbr || badVelocity)) continue;
        const auto instanceWhere = where + ".instanceAttributes[" + std::to_string(i) + "]";
        if (badModel) {
            emit(r, IssueSeverity::Error, instanceWhere + ".model",
                 "model or composed object model is non-finite");
        }
        if (badTint) {
            emit(r, IssueSeverity::Error, instanceWhere + ".baseColorTint",
                 "tint or composed object tint is non-finite");
        }
        if (badPbr) {
            emit(r, IssueSeverity::Error, instanceWhere + ".pbrOverride",
                 "metallic, roughness or emission is non-finite");
        }
        if (badVelocity) {
            emit(r, IssueSeverity::Error, instanceWhere + ".velocity",
                 "contains non-finite element (NaN/Inf)");
        }
        break;
    }

    if (!o.hasSkinning) return;

    glm::dmat4 inverseWorld;
    if (!tryInvertSkinningTransform(o.transform, inverseWorld)) {
        emit(r, IssueSeverity::Error, where + ".transform",
             "skinned mesh transform has no finite float-representable inverse");
    }

    if (o.numJoints == 0) {
        emit(r, IssueSeverity::Error, where + ".numJoints",
             "skinned object declares an empty joint palette");
        return;
    }
    if (o.skinIndex >= 0 && static_cast<std::size_t>(o.skinIndex) >= scene.skins.size()) {
        emit(r, IssueSeverity::Error, where + ".skinIndex",
             "skin index " + std::to_string(o.skinIndex) + " out of range");
    }

    // SceneObject owns one evaluated palette. EXT_mesh_gpu_instancing reuses
    // that palette for every transform; the current loader/Animator do not
    // manufacture independent animation state per instance. Distinct poses are
    // an explicit lower-level draw contract, not implicit asset duplication.
    const std::size_t begin = static_cast<std::size_t>(o.jointOffset);
    const std::size_t jointsPerPalette = static_cast<std::size_t>(o.numJoints);
    const bool paletteFits =
        begin <= scene.jointMatrices.size() &&
        jointsPerPalette <= scene.jointMatrices.size() - begin;
    if (!paletteFits) {
        emit(r, IssueSeverity::Error, where + ".jointOffset",
             "joint palette range exceeds Scene::jointMatrices");
        return;
    }

    // Vertex joint indices are palette-relative. An index outside numJoints
    // would become an out-of-range SSBO read after Engine::adopt rebases the
    // palette. Shaders fetch all four lanes before multiplying by weights;
    // zero/tiny-weight lanes need the same addressing guarantee.
    if (meshValid) {
        const auto& vertices = scene.meshes[static_cast<std::size_t>(o.mesh)].vertices;
        for (std::size_t v = 0; v < vertices.size(); ++v) {
            const auto& vertex = vertices[v];
            bool invalid = false;
            for (int lane = 0; lane < 4; ++lane) {
                if (vertex.joints[lane] >= o.numJoints) {
                    invalid = true;
                    break;
                }
            }
            if (invalid) {
                emit(r, IssueSeverity::Error,
                     where + ".mesh.vertices[" + std::to_string(v) + "].joints",
                     "joint index exceeds the object's palette size");
                break;
            }
        }
    }
}

void validateJointMatrices(const Scene& scene, ValidationReport& r) {
    constexpr std::size_t kMaxIssues = 4;
    std::size_t issues = 0;
    for (std::size_t matrixIndex = 0;
         matrixIndex < scene.jointMatrices.size() && issues < kMaxIssues;
         ++matrixIndex) {
        const float* values = &scene.jointMatrices[matrixIndex][0][0];
        for (int element = 0; element < 16; ++element) {
            if (!std::isfinite(values[element])) {
                emit(r, IssueSeverity::Error,
                     "jointMatrices[" + std::to_string(matrixIndex) + "]",
                     "contains non-finite element at index " + std::to_string(element));
                ++issues;
                break;
            }
        }
    }
}

void validateSkinPaletteSharing(const Scene& scene, ValidationReport& r) {
    // Manual GPU palettes have no source skin to derive. Preserve that existing
    // lower-level contract; inspect ownership only where a source rig exists.
    const bool sourceBacked = std::any_of(scene.objects.begin(), scene.objects.end(),
        [&](const SceneObject& object) {
            return object.hasSkinning && object.skinIndex >= 0 &&
                static_cast<std::size_t>(object.skinIndex) < scene.skins.size();
        });
    if (!sourceBacked || scene.jointMatrices.empty()) return;

    std::vector<math::mat4> expected(scene.jointMatrices.size());
    std::vector<std::uint8_t> claimed(expected.size(), 0);
    constexpr std::size_t kMaxIssues = 4;
    std::size_t issues = 0;
    const auto report = [&](std::size_t object, const char* field, const std::string& message) {
        emit(r, IssueSeverity::Error,
             "objects[" + std::to_string(object) + "]." + field, message);
        return ++issues >= kMaxIssues;
    };

    for (std::size_t i = 0; i < scene.objects.size(); ++i) {
        const auto& object = scene.objects[i];
        if (!object.hasSkinning || object.skinIndex < 0 ||
            static_cast<std::size_t>(object.skinIndex) >= scene.skins.size()) continue;
        const auto& skin = scene.skins[static_cast<std::size_t>(object.skinIndex)];
        const std::size_t begin = object.jointOffset;
        // Object validation already reports empty/out-of-range declared spans.
        if (object.numJoints == 0 || begin > expected.size() ||
            object.numJoints > expected.size() - begin) continue;
        if (skin.joints.size() != object.numJoints) {
            if (report(i, "numJoints", "source skin count disagrees with the declared palette")) return;
            continue;
        }
        const auto poseNode = object.nodePose.nodeIndex;
        if (poseNode < -1 || (poseNode >= 0 &&
                static_cast<std::size_t>(poseNode) >= scene.nodes.size())) continue;

        glm::dmat4 meshFromPose;
        if (!tryPrepareObjectSkinningSpace(object, object.transform, meshFromPose)) {
            if (report(i, "transform", "source skin has no admitted mesh-from-pose mapping")) return;
            continue;
        }
        for (std::size_t jointIndex = 0; jointIndex < skin.joints.size(); ++jointIndex) {
            const auto node = skin.joints[jointIndex];
            if (node < 0 || static_cast<std::size_t>(node) >= scene.nodes.size()) {
                if (report(i, "skinIndex", "source skin joint node is out of range")) return;
                break;
            }
            const math::mat4 bind = jointIndex < skin.inverseBindMatrices.size()
                ? skin.inverseBindMatrices[jointIndex] : math::mat4(1.0f);
            math::mat4 candidate;
            if (!tryComposeSkinningMatrix(meshFromPose,
                    scene.nodes[static_cast<std::size_t>(node)].globalTransform, bind, candidate)) {
                if (report(i, "skinIndex", "source skin matrix is not finite and float-representable")) return;
                break;
            }
            const std::size_t offset = begin + jointIndex;
            if (!tryAdmitSkinningMatrixWrite(expected, claimed, offset, candidate)) {
                if (report(i, "jointOffset", "conflicting source-backed palette value at jointMatrices[" +
                           std::to_string(offset) + "]")) return;
                break;
            }
        }
    }

    // Source ownership alone does not prove the stored upload palette is that
    // pose. Compare only derived claims; manual/unclaimed entries keep their
    // existing finite/range contract. Match the producer's float values exactly
    // (+0 and -0 compare equal), without repairing the caller's scene.
    for (std::size_t offset = 0; offset < expected.size() && issues < kMaxIssues; ++offset) {
        if (!claimed[offset] || scene.jointMatrices[offset] == expected[offset]) continue;
        emit(r, IssueSeverity::Error, "jointMatrices[" + std::to_string(offset) + "]",
             "stored palette disagrees with source skin pose");
        ++issues;
    }
}

void validateTextureSource(const Scene& scene, std::size_t textureIdx, ValidationReport& r) {
    const auto& texture = scene.textures[textureIdx];
    const auto where = "textures[" + std::to_string(textureIdx) + "]";
    if (texture.uri.empty() && !texture.preparedPayload) {
        emit(r, IssueSeverity::Error, where,
             "texture has neither encoded source URI nor prepared payload");
        return;
    }
    if (!texture.verifiedContentSha256.empty()) {
        if (!texture.preparedPayload) {
            emit(r, IssueSeverity::Error, where + ".verifiedContentSha256",
                 "verified content identity requires an immutable prepared payload");
        } else if (!canonicalSha256(texture.verifiedContentSha256)) {
            emit(r, IssueSeverity::Error, where + ".verifiedContentSha256",
                 "must be canonical lowercase 64-hex SHA-256");
        }
    }
    if (!texture.preparedPayload) return;

    const auto validation = validateTexturePayload(*texture.preparedPayload);
    if (!validation.ok) {
        emit(r, IssueSeverity::Error, where + ".preparedPayload", validation.diagnostic);
        return;
    }
    if (!texturePayloadSupportsMipFilter(*texture.preparedPayload, texture.mip)) {
        emit(r, IssueSeverity::Error, where + ".preparedPayload",
             "mip-filtered sampling requires a complete payload mip chain");
    }
    if (texture.preparedPayload->role() != texture.role) {
        emit(r, IssueSeverity::Error, where + ".preparedPayload",
             "payload role disagrees with TextureSource role");
    }
    if (texturePayloadIsSrgb(texture.preparedPayload->format()) != texture.sRGB) {
        emit(r, IssueSeverity::Error, where + ".preparedPayload",
             "payload colour encoding disagrees with TextureSource sRGB flag");
    }
}

void validateMaterial(const Scene& scene, std::size_t matIdx, ValidationReport& r) {
    const auto& m = scene.materials[matIdx];
    const auto where = "materials[" + std::to_string(matIdx) + "]";
    const std::int32_t numTex = static_cast<std::int32_t>(scene.textures.size());

    auto checkSlot = [&](const TextureSlotExpectation& expectation) {
        const TextureIndex idx = m.*(expectation.slot);
        if (idx == kNoTexture) return;            // identity, OK
        if (idx < 0 || idx >= numTex) {
            emit(r, IssueSeverity::Error, where + "." + expectation.slotName,
                  "texture index " + std::to_string(idx) + " out of range (have " +
                  std::to_string(numTex) + " textures)");
            return;
        }

        const auto& texture = scene.textures[static_cast<std::size_t>(idx)];
        const bool roleMatches =
            texture.role == expectation.expectedRole ||
            (expectation.allowLinearColor &&
             texture.role == TextureSource::Role::LinearColor);
        if (!roleMatches) {
            emit(r, IssueSeverity::Warning, where + "." + expectation.slotName,
                 "texture role is " + std::string(roleName(texture.role)) +
                 " but slot expects " + roleName(expectation.expectedRole));
        }
        bool srgbMatches = texture.sRGB == expectation.expectedSrgb;
        if (expectation.allowLinearColor &&
            texture.role == TextureSource::Role::LinearColor) {
            srgbMatches = !texture.sRGB;
        }
        if (!srgbMatches) {
            emit(r, IssueSeverity::Warning, where + "." + expectation.slotName,
                 std::string("texture sRGB flag is ") +
                 (texture.sRGB ? "true" : "false") +
                 " but slot expects " +
                 (expectation.expectedSrgb ? "true" : "false"));
        }
    };
    for (const auto& expectation : kTextureSlotExpectations) {
        checkSlot(expectation);
    }

    // Engine::adopt copies these fields into the GPU material block. Reject
    // non-finite input at the scene boundary instead of relying on individual
    // shader families to repair it. Finite HDR and other existing values keep
    // their current policy; this check does not clamp artistic parameters.
    const auto checkFiniteScalar = [&](const char* name, float value) {
        if (!std::isfinite(value)) {
            emit(r, IssueSeverity::Error, where + "." + name, "must be finite");
        }
    };
    const auto checkFiniteColor3 = [&](const char* name, const math::vec3& value) {
        if (!isFiniteVec3(value)) {
            emit(r, IssueSeverity::Error, where + "." + name, "must be finite");
        }
    };
    if (!isFiniteVec4(m.baseColorFactor)) {
        emit(r, IssueSeverity::Error, where + ".baseColorFactor", "must be finite");
    }
    checkFiniteColor3("emissiveFactor", m.emissiveFactor);
    checkFiniteColor3("specularColorFactor", m.specularColorFactor);
    checkFiniteColor3("sheenColorFactor", m.sheenColorFactor);
    checkFiniteScalar("metallicFactor", m.metallicFactor);
    checkFiniteScalar("roughnessFactor", m.roughnessFactor);
    checkFiniteScalar("emissiveStrength", m.emissiveStrength);
    checkFiniteScalar("normalScale", m.normalScale);
    checkFiniteScalar("occlusionStrength", m.occlusionStrength);
    // Other alpha modes pack the renderer's disabled-cutoff sentinel instead.
    if (m.alphaMode == AlphaMode::Mask) checkFiniteScalar("alphaCutoff", m.alphaCutoff);
    checkFiniteScalar("ior", m.ior);
    checkFiniteScalar("clearcoat", m.clearcoat);
    checkFiniteScalar("clearcoatRoughness", m.clearcoatRoughness);
    checkFiniteScalar("iridescenceFactor", m.iridescenceFactor);
    checkFiniteScalar("iridescenceIor", m.iridescenceIor);
    checkFiniteScalar("iridescenceThicknessMin", m.iridescenceThicknessMin);
    checkFiniteScalar("iridescenceThicknessMax", m.iridescenceThicknessMax);
    checkFiniteScalar("specularWeight", m.specularWeight);
    checkFiniteScalar("sheenRoughnessFactor", m.sheenRoughnessFactor);
    checkFiniteScalar("anisotropyStrength", m.anisotropyStrength);
    checkFiniteScalar("anisotropyRotation", m.anisotropyRotation);

    // MaterialLibrary requires this dedicated family to be texture-free,
    // opaque and unlit with unit guide strength. Reject the scene-known
    // violations before Engine::adopt schedules uploads or allocates meshes.
    // Pipeline availability remains a renderer-generation decision.
    if (m.analyticUnlitGuides) {
        bool hasTexture = false;
        for (const auto& expectation : kTextureSlotExpectations) {
            hasTexture |= m.*(expectation.slot) != kNoTexture;
        }
        if (!m.unlit || m.alphaMode != AlphaMode::Opaque ||
            m.emissiveStrength != 1.0f || hasTexture ||
            !isFiniteVec4(m.baseColorFactor) || !isFiniteVec3(m.emissiveFactor)) {
            emit(r, IssueSeverity::Error, where,
                 "analytic guides require finite colors and a texture-free opaque unlit material with unit guide strength");
        }
    }

    const auto finiteScalar = [](float value) noexcept { return std::isfinite(value); };
    if (!finiteScalar(m.transmission) || m.transmission < 0.0f || m.transmission > 1.0f) {
        emit(r, IssueSeverity::Error, where + ".transmission",
             "transmission factor must be finite and within [0,1]");
    }
    if (!finiteScalar(m.thickness) || m.thickness < 0.0f) {
        emit(r, IssueSeverity::Error, where + ".thickness",
             "volume thickness must be finite and non-negative");
    }
    if (!finiteScalar(m.attenuationDistance) || m.attenuationDistance <= 0.0f) {
        emit(r, IssueSeverity::Error, where + ".attenuationDistance",
             "attenuation distance must be finite and positive");
    }
    if (!isFiniteVec3(m.attenuationColor) ||
        m.attenuationColor.x <= 0.0f || m.attenuationColor.x > 1.0f ||
        m.attenuationColor.y <= 0.0f || m.attenuationColor.y > 1.0f ||
        m.attenuationColor.z <= 0.0f || m.attenuationColor.z > 1.0f) {
        emit(r, IssueSeverity::Error, where + ".attenuationColor",
             "attenuation color must be finite and within (0,1]");
    }
}

}  // anonymous namespace

ValidationReport validateScene(const Scene& scene) {
    ValidationReport r;
    for (std::size_t i = 0; i < scene.meshes.size();    ++i) validateMesh        (scene, i, r);
    for (std::size_t i = 0; i < scene.textures.size();  ++i) validateTextureSource(scene, i, r);
    for (std::size_t i = 0; i < scene.materials.size(); ++i) validateMaterial    (scene, i, r);
    for (std::size_t i = 0; i < scene.objects.size();   ++i) validateObject  (scene, i, r);
    validateJointMatrices(scene, r);
    validateSkinPaletteSharing(scene, r);

    log::info("VALIDATE",
              "scene %s: %zu meshes / %zu materials / %zu textures / %zu objects / %zu lights / %zu tris — %zu errors, %zu warnings",
              scene.sourcePath.empty() ? "(in-memory)" : scene.sourcePath.c_str(),
              scene.meshes.size(), scene.materials.size(), scene.textures.size(),
              scene.objects.size(), scene.lights.size(), scene.triangleCount(),
              r.errorCount(), r.warningCount());
    return r;
}

bool validateLoadDirectoryPath(std::string_view path, ValidationReport* report) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (!std::filesystem::exists(p, ec) || !std::filesystem::is_directory(p, ec)) {
        if (report) {
            emit(*report, IssueSeverity::Error, "directory",
                 "Directory path does not exist or is not a directory: " + std::string(path));
        }
        return false;
    }
    return true;
}

bool readRegularFilePrefix(std::string_view path, std::size_t maxBytes, std::vector<std::uint8_t>& out, ValidationReport* report) {
    out.clear();
    std::error_code ec;
    std::filesystem::path p(path);
    if (!std::filesystem::exists(p, ec) || !std::filesystem::is_regular_file(p, ec)) {
        if (report) {
            emit(*report, IssueSeverity::Error, "file",
                 "File does not exist or is not a regular file: " + std::string(path));
        }
        return false;
    }
    std::ifstream file(p, std::ios::binary);
    if (!file.is_open()) {
        if (report) {
            emit(*report, IssueSeverity::Error, "file",
                 "Failed to open file: " + std::string(path));
        }
        return false;
    }
    out.resize(maxBytes);
    file.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(maxBytes));
    out.resize(static_cast<std::size_t>(file.gcount()));
    return true;
}

bool validateBinarySidecarFile(std::string_view path, ValidationReport* report) {
    std::error_code ec;
    std::filesystem::path p(path);
    if (!std::filesystem::exists(p, ec) || !std::filesystem::is_regular_file(p, ec)) {
        if (report) {
            emit(*report, IssueSeverity::Error, "sidecar",
                 "Sidecar file does not exist or is not a regular file: " + std::string(path));
        }
        return false;
    }
    return true;
}

bool validateGltfAssetStructure(std::string_view path, ValidationReport* report) {
    std::vector<std::uint8_t> header;
    if (!readRegularFilePrefix(path, 16, header, report)) return false;
    if (header.size() >= 4) {
        if (header[0] == 0x67 && header[1] == 0x6C && header[2] == 0x54 && header[3] == 0x46) {
            return true;
        }
    }
    for (std::uint8_t b : header) {
        if (b == '{') return true;
        if (!std::isspace(static_cast<unsigned char>(b))) break;
    }
    if (report) {
        emit(*report, IssueSeverity::Error, "gltf",
             "Asset is neither valid GLB magic nor JSON glTF: " + std::string(path));
    }
    return false;
}

bool validateUsdAssetStructure(std::string_view path, ValidationReport* report) {
    std::vector<std::uint8_t> header;
    if (!readRegularFilePrefix(path, 16, header, report)) return false;
    if (header.size() >= 8) {
        std::string_view magic(reinterpret_cast<const char*>(header.data()), 8);
        if (magic == "PXR-USDC") return true;
    }
    if (header.size() >= 5) {
        std::string_view magic(reinterpret_cast<const char*>(header.data()), 5);
        if (magic == "#usda") return true;
    }
    if (report) {
        emit(*report, IssueSeverity::Error, "usd",
             "Asset lacks recognized USD magic prefix: " + std::string(path));
    }
    return false;
}

}  // namespace mgfx::scene

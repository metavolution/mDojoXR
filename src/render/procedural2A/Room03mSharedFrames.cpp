#include "render/procedural2A/Room03mSharedFrames.h"

#include <cmath>
#include <stdexcept>
#include <utility>

#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TexturePayload.h"

namespace mdojo {
namespace {

[[noreturn]] void rejectSharedFrames() {
    throw std::invalid_argument("Room03m shared frames require compatible opaque panel scenes");
}

bool sameFinite(float a, float b) noexcept {
    return std::isfinite(a) && std::isfinite(b) && a == b;
}

bool sameVertex(const mgfx::scene::Vertex& a, const mgfx::scene::Vertex& b) noexcept {
    // Compare meaningful components, never padding in the CPU/GPU ABI record.
    for (unsigned i = 0; i < 3; ++i)
        if (!sameFinite(a.position[i], b.position[i]) ||
            !sameFinite(a.normal[i], b.normal[i])) return false;
    for (unsigned i = 0; i < 2; ++i)
        if (!sameFinite(a.uv[i], b.uv[i])) return false;
    for (unsigned i = 0; i < 4; ++i)
        if (!sameFinite(a.color[i], b.color[i]) ||
            !sameFinite(a.tangent[i], b.tangent[i]) ||
            !sameFinite(a.weights[i], b.weights[i]) || a.joints[i] != b.joints[i]) return false;
    return true;
}

bool samePanelMesh(const mgfx::scene::MeshData& a, const mgfx::scene::MeshData& b) {
    if (a.name != b.name || a.vertices.size() != b.vertices.size() || a.indices != b.indices ||
        a.sourceHasNormals != b.sourceHasNormals || a.sourceHasUv0 != b.sourceHasUv0 ||
        a.sourceHasTangents != b.sourceHasTangents || a.sourceHasColors != b.sourceHasColors ||
        a.sourceTangentsRepaired != b.sourceTangentsRepaired ||
        a.preparedHasUv0 != b.preparedHasUv0 ||
        a.preparedHasMikkTangents != b.preparedHasMikkTangents) return false;
    for (std::size_t i = 0; i < a.vertices.size(); ++i)
        if (!sameVertex(a.vertices[i], b.vertices[i])) return false;
    return true;
}

void admitPanelFrame(const mgfx::scene::Scene& frame) {
    using namespace mgfx::scene;
    // This derivative has one concrete producer, not a general scene merger.
    // Reject scene-wide features whose per-frame meaning cannot be retained.
    if (frame.sourceFormat != "PROCEDURAL" || !frame.sourcePath.empty() ||
        frame.meshes.size() != 1 || frame.materials.size() != 1 ||
        frame.textures.size() != 1 || frame.objects.size() != 1 ||
        !frame.lights.empty() || !frame.animations.empty() || !frame.nodes.empty() ||
        !frame.rootNodes.empty() || !frame.skins.empty() || !frame.jointMatrices.empty() ||
        frame.atmosphereAuthored || frame.preferStaticChunkReplay || !frame.metadata.empty())
        rejectSharedFrames();
    const auto& mesh = frame.meshes.front();
    if (mesh.vertices.size() != 16 || mesh.indices.size() != 24 ||
        !mesh.chunks.empty() || !mesh.preparedTriangleSourceOrdinals.empty()) rejectSharedFrames();
    const auto& object = frame.objects.front();
    if (object.mesh != 0 || object.material != 0 || object.windSway || object.castShadows ||
        object.hasSkinning || object.skinIndex != -1 || object.jointOffset != 0 ||
        object.numJoints != 0 || object.nodePose.nodeIndex != -1 ||
        object.sourceNodeIndex != -1 || object.sourceMeshIndex != -1 ||
        object.sourcePrimitiveIndex != -1 || object.sourceMaterialIndex != -1 ||
        !object.metadata.empty() || !object.instanceTransforms.empty() ||
        !object.instanceAttributes.empty() || !object.instanceTints.empty() ||
        !object.instancePbrOverrides.empty()) rejectSharedFrames();
    const auto& material = frame.materials.front();
    if (!material.unlit || material.alphaMode != AlphaMode::Opaque || material.baseColor != 0 ||
        material.analyticUnlitGuides) rejectSharedFrames();
    for (const auto slot : {material.metallicRoughness, material.normal, material.occlusion,
                           material.emissive, material.transmissionTex, material.specularTex,
                           material.specularColorTex, material.thicknessTex, material.iridescenceTex,
                           material.iridescenceThicknessTex, material.sheenColorTex,
                           material.sheenRoughnessTex, material.clearcoatTex,
                           material.clearcoatRoughnessTex, material.clearcoatNormalTex,
                           material.anisotropyTex})
        if (slot != kNoTexture) rejectSharedFrames();
    const auto& texture = frame.textures.front();
    if (!texture.preparedPayload || !texture.uri.empty() || !texture.sRGB ||
        texture.role != TextureSource::Role::Color ||
        texture.preparedPayload->width() > 512 || texture.preparedPayload->height() > 512 ||
        !validateTexturePayload(*texture.preparedPayload).ok ||
        texture.verifiedContentSha256 != texture.preparedPayload->contentSha256() ||
        validateScene(frame).hasErrors()) rejectSharedFrames();
}

} // namespace

mgfx::scene::Scene prepareRoom03mSharedFrames(
    std::span<const mgfx::scene::Scene> frames, std::size_t expectedFrames) {
    if (expectedFrames < 2 || expectedFrames > 64 || frames.size() != expectedFrames)
        rejectSharedFrames();
    // Admit every source before allocating the combined candidate. Exact mesh
    // equality is what authorizes resource sharing; matching counts are not.
    for (const auto& frame : frames) {
        admitPanelFrame(frame);
        if (!samePanelMesh(frames.front().meshes.front(), frame.meshes.front())) rejectSharedFrames();
    }

    mgfx::scene::Scene result;
    result.sourceFormat = frames.front().sourceFormat;
    result.meshes.push_back(frames.front().meshes.front());
    result.textures.reserve(expectedFrames);
    result.materials.reserve(expectedFrames);
    result.objects.reserve(expectedFrames);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        const auto& frame = frames[i];
        // Whole values preserve sampler/material/object facts. Only references
        // change; immutable payloads share CPU ownership without copying pixels.
        result.textures.push_back(frame.textures.front());
        auto material = frame.materials.front();
        material.baseColor = static_cast<mgfx::scene::TextureIndex>(i);
        result.materials.push_back(std::move(material));
        auto object = frame.objects.front();
        object.mesh = 0;
        object.material = static_cast<mgfx::scene::MaterialIndex>(i);
        object.preserveIndividualReplay = true;
        result.objects.push_back(std::move(object));
    }
    if (mgfx::scene::validateScene(result).hasErrors()) rejectSharedFrames();
    return result;
}

} // namespace mdojo

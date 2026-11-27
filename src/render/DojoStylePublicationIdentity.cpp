#include "render/DojoStylePublicationIdentity.h"

#include <algorithm>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "assets/AssetContentDigest.h"

namespace mdojo {
namespace {

void appendField(std::string& out, std::string_view key, std::string_view value) {
    // Length-prefix values so future ids may contain whitespace/newlines without
    // making the canonical byte stream ambiguous.
    out.append(key);
    out.push_back(':');
    out.append(std::to_string(value.size()));
    out.push_back(':');
    out.append(value);
    out.push_back('\n');
}

void appendField(std::string& out, std::string_view key, std::uint64_t value) {
    appendField(out, key, std::to_string(value));
}

std::string canonicalStyleFact(const style::SceneStyleReport& report) {
    std::string out;
    out.reserve(1024);
    appendField(out, "styleId", report.styleId);
    appendField(out, "styleVersion", report.styleVersion);
    appendField(out, "themeId", report.themeId);
    appendField(out, "themeVersion", report.themeVersion);
    appendField(out, "themeSha256", report.themeSha256);
    appendField(out, "surfaceTarget", report.surfaceTarget);
    appendField(out, "surfaceResolutionSha256", report.surfaceResolutionSha256);
    const auto& implicit = report.implicitResolution;
    appendField(out, "assignmentSurfaces", implicit.assignmentSurfaces);
    appendField(out, "metadataSurfaces", implicit.metadataSurfaces);
    appendField(out, "heuristicSurfaces", implicit.heuristicSurfaces);
    appendField(out, "preservedSurfaces", implicit.preservedSurfaces);
    appendField(out, "unknownMetadataSurfaces", implicit.unknownMetadataSurfaces);
    appendField(out, "unlitSurfaces", implicit.unlitSurfaces);
    appendField(out, "assignmentSha256", report.assignmentSha256);
    appendField(out, "sourceAssetSha256", report.sourceAssetSha256);
    appendField(out, "sourceGeneratorId", report.sourceGeneratorId);
    appendField(out, "sourceGeneratorVersion", report.sourceGeneratorVersion);
    appendField(out, "sourceGeneratorConfigSha256", report.sourceGeneratorConfigSha256);
    appendField(out, "texturePackageId", report.texturePackageId);
    appendField(out, "texturePackageVersion", report.texturePackageVersion);
    appendField(out, "textureManifestSha256", report.textureManifestSha256);
    appendField(out, "textureSelectionSha256", report.textureSelectionSha256);
    appendField(out, "textureGeneratorId", report.textureGeneratorId);
    appendField(out, "textureGeneratorVersion", report.textureGeneratorVersion);
    appendField(out, "textureGeneratorSourceSha256", report.textureGeneratorSourceSha256);
    appendField(out, "derivedMaterials", report.derivedMaterials);
    appendField(out, "derivedTextures", report.derivedTextures);
    appendField(out, "selectedSurfaces", report.selectedSurfaces);
    appendField(out, "generatedTangentMeshes", report.generatedTangentMeshes);
    appendField(out, "tangentSplitVertices", report.tangentSplitVertices);
    if (!report.mappingSelectionSha256.empty()) {
        appendField(out, "mappingSelectionSha256", report.mappingSelectionSha256);
        appendField(out, "mappedMeshes", report.mappedMeshes);
        appendField(out, "instancedMappedObjects", report.instancedMappedObjects);
        appendField(out, "mappedInstances", report.mappedInstances);
        appendField(out, "mappingAdditionalMeshes", report.mappingAdditionalMeshes);
        appendField(out, "mappingAdditionalVertices", report.mappingAdditionalVertices);
    }
    appendField(out, "uvDegenerateSelectedTriangles", report.uvDegenerateSelectedTriangles);
    if (!report.partitionSelectionSha256.empty()) {
        appendField(out, "partitionSelectionSha256", report.partitionSelectionSha256);
        appendField(out, "partitionSelectedTriangles", report.partitionSelectedTriangles);
    }
    if (!report.sourceAnchorSelectionSha256.empty()) {
        appendField(out, "sourceAnchorSelectionSha256", report.sourceAnchorSelectionSha256);
        appendField(out, "resolvedSourceAnchors", report.resolvedSourceAnchors);
    }
    return out;
}

}  // namespace

DojoStylePublicationIdentity makeDojoStylePublicationIdentity(
    std::span<const style::SceneStyleReport> publishedStyles,
    std::size_t verifiedTextureCacheBytes) {
    if (publishedStyles.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw std::overflow_error("published SceneStyle count exceeds provenance format");
    }

    std::vector<std::string> facts;
    facts.reserve(publishedStyles.size());
    for (const style::SceneStyleReport& report : publishedStyles) {
        if (report.status != style::SceneStyleStatus::Applied) continue;
        facts.push_back(canonicalStyleFact(report));
    }
    std::sort(facts.begin(), facts.end());

    std::string canonical = "mdojoxr.dojoStylePublication.v7\n";
    appendField(canonical, "appliedStyleCount",
                static_cast<std::uint64_t>(facts.size()));
    for (const std::string& fact : facts) {
        appendField(canonical, "style", fact);
    }

    const auto* bytes = reinterpret_cast<const std::uint8_t*>(canonical.data());
    DojoStylePublicationIdentity out;
    out.sha256 = contentSha256Hex(
        std::span<const std::uint8_t>(bytes, canonical.size()));
    out.appliedStyleCount = static_cast<std::uint32_t>(facts.size());
    out.verifiedTextureCacheBytes = static_cast<std::uint64_t>(verifiedTextureCacheBytes);
    return out;
}

}  // namespace mdojo

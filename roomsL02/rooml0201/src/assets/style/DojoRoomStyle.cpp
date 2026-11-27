// Independent L01 room: rooml0201. Original room: room02s1.
#include "assets/style/DojoRoomStyle.h"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

#include "assets/AssetContentDigest.h"
#include "assets/DojoAssetIdentity.h"
#include "assets/style/SceneStyleAssets.h"

namespace mdojo::style {
namespace {

constexpr const char* kRoomStylePath = "room01.style.json";
constexpr const char* kRoom01sStylePath = "room01s.style.json";
constexpr const char* kImportedStylePath = "imported-surfaces.style.json";
constexpr const char* kProceduralRoomStylePath = "procedural-room.style.json";
constexpr const char* kDecorationStylePath = "decorations.style.json";
constexpr const char* kDecorationTransmissionStylePath =
    "decorations-transmission.style.json";
constexpr const char* kDeckStylePath = "dojo-deck.style.json";
constexpr const char* kLightGuideStylePath = "light-guide.style.json";

SceneStyleAssetPaths styleAssetPaths(const SceneStyleAssetLoadPolicy& policy,
                                    const char* assignmentFile) {
    // Theme selection identifies one style package root. Do not mix its
    // palette/manifest with an assignment from the process working directory.
    return {.theme = policy.themePath,
            .assignment = policy.themePath.parent_path() / assignmentFile};
}

constexpr std::string_view kProceduralRoomIdentity = "procedural://rooml0201";
constexpr std::string_view kDecorationIdentity = "procedural://dojo-decorations";
constexpr std::string_view kDeckIdentity = "procedural://dojo-hex-deck";
constexpr std::string_view kLightGuideIdentity = "procedural://dojo-light-guide";

SceneStyleCompileResult unstyledSource(const mgfx::scene::Scene& source) {
    SceneStyleCompileResult result;
    result.report.sourceMaterials = result.report.derivedMaterials = source.materials.size();
    result.report.sourceTextures = result.report.derivedTextures = source.textures.size();
    result.report.diagnostic = "themes off; authored appearance preserved";
    return result; // NotApplicable; no file IO, copy, remapping or texture selection.
}

SceneStyleCompileResult rejectedExternalStyle(const mgfx::scene::Scene& source,
                                              std::string_view styleId,
                                              std::string diagnostic) {
    SceneStyleCompileResult result;
    result.report.status = SceneStyleStatus::Rejected;
    result.report.styleId = std::string(styleId);
    result.report.styleVersion = 1;
    result.report.sourceMaterials = source.materials.size();
    result.report.derivedMaterials = source.materials.size();
    result.report.sourceTextures = source.textures.size();
    result.report.derivedTextures = source.textures.size();
    result.report.diagnostic = std::move(diagnostic);
    return result;
}

void attachAnchorReport(SceneStyleCompileResult& result,
                        const SourceAnchorResolution& anchors) {
    result.report.sourceAnchorRules = anchors.report.rules;
    result.report.resolvedSourceAnchors = anchors.report.resolvedAnchors;
    result.report.sourceAnchorSelectionSha256 = anchors.report.selectionSha256;
    if (anchors.report.applied &&
        result.report.status == SceneStyleStatus::Applied) {
        result.sourceAnchors = anchors.set;
    }
}

void attachPartitionReport(SceneStyleReport& styleReport,
                           const SurfacePartitionReport& partitionReport) {
    styleReport.partitionRules = partitionReport.rules.size();
    styleReport.partitionedObjects = partitionReport.partitionedObjects;
    styleReport.partitionSelectedTriangles = partitionReport.selectedTriangles;
    styleReport.partitionAdditionalMeshes = partitionReport.additionalMeshes;
    styleReport.partitionAdditionalObjects = partitionReport.additionalObjects;
    styleReport.partitionAdditionalVertices = partitionReport.additionalVertices;
    styleReport.partitionSelectionSha256 = partitionReport.selectionSha256;
    styleReport.partitionRuleReports.clear();
    styleReport.partitionRuleReports.reserve(partitionReport.rules.size());
    for (const auto& rule : partitionReport.rules) {
        styleReport.partitionRuleReports.push_back({
            .id = rule.id,
            .matchedObjects = rule.matchedObjects,
            .candidateTriangles = rule.candidateTriangles,
            .selectedTriangles = rule.selectedTriangles,
        });
    }
}

SceneStyleCompileResult compileProceduralStyle(
    const mgfx::scene::Scene& source,
    const char* assignmentPath,
    std::string_view expectedIdentity,
    std::string_view fallbackStyleId,
    const SceneStyleCompilePolicy& policy,
    SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    if (loadPolicy.themePath.empty()) return unstyledSource(source);
    try {
        SceneStyleAssetLoadPolicy boundedLoadPolicy = loadPolicy;
        boundedLoadPolicy.maxReferencedTextureBytes = std::min(
            boundedLoadPolicy.maxReferencedTextureBytes,
            policy.maxStyleTextureBytes);
        SceneStyleAssetPackage package = loadSceneStyleAssetPackage(
            styleAssetPaths(boundedLoadPolicy, assignmentPath),
            boundedLoadPolicy,
            assetCache);
        if (package.assetPath != expectedIdentity) {
            return rejectedExternalStyle(
                source, fallbackStyleId,
                "procedural style identity does not match the prepared source kind");
        }
        return compileSceneStyle(source, package.definition, package.textures, policy);
    } catch (const std::bad_alloc&) {
        // Resource exhaustion rejects the enclosing generation; it must not
        // masquerade as an optional authoring/content rejection.
        throw;
    } catch (const std::exception& e) {
        return rejectedExternalStyle(
            source, fallbackStyleId,
            std::string("external procedural style could not be prepared: ") + e.what());
    } catch (...) {
        return rejectedExternalStyle(
            source, fallbackStyleId,
            "external procedural style could not be prepared: unknown error");
    }
}

SceneStyleCompileResult compileImplicitImportedStyle(
    const mgfx::scene::Scene& source, std::string_view sourcePath,
    const SceneStyleCompilePolicy& policy, SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    constexpr std::string_view fallbackId = "imported-surfaces.external-style";
    try {
        auto boundedLoadPolicy = loadPolicy;
        boundedLoadPolicy.maxReferencedTextureBytes = std::min(
            boundedLoadPolicy.maxReferencedTextureBytes, policy.maxStyleTextureBytes);
        auto package = loadSceneStyleAssetPackageForScene(
            source, styleAssetPaths(boundedLoadPolicy, kImportedStylePath),
            boundedLoadPolicy, assetCache);
        if (package.assetPath != "imported://dojo-surfaces" ||
            !package.assetSha256.empty() || !package.anchors.rules.empty() ||
            !package.partitions.rules.empty()) {
            throw std::invalid_argument("generic imported styling cannot borrow source-bound topology or anchors");
        }
        for (const auto& rule : package.definition.rules) {
            if (rule.origin != SurfaceRuleOrigin::Assignment) continue;
            if (rule.select.sourceNode || rule.select.sourceMesh ||
                rule.select.sourcePrimitive || rule.select.sourceMaterial ||
                (rule.select.metadataKey.empty() && rule.select.materialName.empty())) {
                throw std::invalid_argument("generic imported assignments require metadata/name selectors, not topology indices");
            }
        }
        if (package.definition.rules.empty()) {
            SceneStyleCompileResult result;
            auto& report = result.report;
            report.styleId = package.definition.id;
            report.styleVersion = package.definition.version;
            report.themeId = package.definition.themeId;
            report.themeVersion = package.definition.themeVersion;
            report.themeSha256 = package.definition.themeSha256;
            report.assignmentSha256 = package.definition.assignmentSha256;
            report.surfaceTarget = package.definition.surfaceTarget;
            report.surfaceResolutionSha256 = package.definition.surfaceResolutionSha256;
            report.implicitResolution = package.definition.implicitResolution;
            report.sourceMaterials = report.derivedMaterials = source.materials.size();
            report.sourceTextures = report.derivedTextures = source.textures.size();
            report.diagnostic = "no admitted implicit surface labels; authored appearance preserved";
            return result; // NotApplicable, no Scene copy or cooked texture IO
        }
        package.definition.sourceAssetSha256 = assetSha256Hex(std::filesystem::path(sourcePath));
        return compileSceneStyle(source, package.definition, package.textures, policy);
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& e) {
        return rejectedExternalStyle(source, fallbackId,
            std::string("implicit imported surfaces could not be prepared: ") + e.what());
    } catch (...) {
        return rejectedExternalStyle(source, fallbackId,
            "implicit imported surfaces could not be prepared: unknown error");
    }
}

}  // namespace

SceneStyleCompileResult compileDojoRoomStyle(
    const mgfx::scene::Scene& source,
    std::string_view sourcePath,
    const SceneStyleCompilePolicy& policy,
    SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    if (loadPolicy.themePath.empty()) return unstyledSource(source);
    const bool room01s = dojoRoomIsRoom01s(sourcePath);
    if (!dojoRoomIsDefaultRoom01(sourcePath) && !room01s) {
        return compileImplicitImportedStyle(source, sourcePath, policy, assetCache, loadPolicy);
    }
    const std::string_view externalStyleId = room01s
        ? "room01s.external-style" : "room01.external-style";

    try {
        SceneStyleAssetLoadPolicy boundedLoadPolicy = loadPolicy;
        boundedLoadPolicy.maxReferencedTextureBytes = std::min(
            boundedLoadPolicy.maxReferencedTextureBytes,
            policy.maxStyleTextureBytes);
        SceneStyleAssetPackage package = loadSceneStyleAssetPackage(
            styleAssetPaths(boundedLoadPolicy, room01s ? kRoom01sStylePath : kRoomStylePath),
            boundedLoadPolicy,
            assetCache);
        if (!dojoAssetPathMatches(sourcePath, package.assetPath)) {
            return rejectedExternalStyle(
                source, externalStyleId,
                "room style asset path does not match the selected room source");
        }
        if (package.assetSha256.empty()) {
            return rejectedExternalStyle(
                source, externalStyleId,
                "room style uses topology-bound selectors without a source SHA-256 identity");
        }
        const std::string actualDigest = assetSha256Hex(std::filesystem::path(sourcePath));
        if (actualDigest != package.assetSha256) {
            return rejectedExternalStyle(
                source, externalStyleId,
                "room style source SHA-256 does not match the reviewed asset bytes");
        }

        SourceAnchorResolution anchors;
        if (!package.anchors.rules.empty()) {
            anchors = resolveSourceAnchors(source, package.anchors);
            if (!anchors.report.applied) {
                SceneStyleCompileResult rejected = rejectedExternalStyle(
                    source, externalStyleId,
                    "reviewed room anchors rejected: " + anchors.report.diagnostic);
                attachAnchorReport(rejected, anchors);
                return rejected;
            }
        }

        if (package.partitions.rules.empty()) {
            SceneStyleCompileResult styled =
                compileSceneStyle(source, package.definition, package.textures, policy);
            attachAnchorReport(styled, anchors);
            return styled;
        }

        SurfacePartitionResult partitioned = partitionSceneSurfaces(
            source, package.partitions,
            {
                .maxAdditionalMeshes = policy.maxPartitionAdditionalMeshes,
                .maxAdditionalObjects = policy.maxPartitionAdditionalObjects,
                .maxAdditionalVertices = policy.maxPartitionAdditionalVertices,
            });
        if (!partitioned.report.applied || !partitioned.derived) {
            SceneStyleCompileResult rejected = rejectedExternalStyle(
                source, externalStyleId,
                "reviewed room partition rejected: " + partitioned.report.diagnostic);
            attachPartitionReport(rejected.report, partitioned.report);
            return rejected;
        }

        // The partition result is already a private CPU candidate. Consume it
        // directly so the material/tangent compiler does not deep-copy the
        // complete room a second time before GPU adoption.
        SceneStyleCompilePolicy remainingPolicy = policy;
        remainingPolicy.maxPartitionAdditionalMeshes -= partitioned.report.additionalMeshes;
        remainingPolicy.maxPartitionAdditionalVertices -= partitioned.report.additionalVertices;
        SceneStyleCompileResult styled = compileSceneStyle(
            std::move(*partitioned.derived), package.definition, package.textures, remainingPolicy);
        attachAnchorReport(styled, anchors);
        attachPartitionReport(styled.report, partitioned.report);
        return styled;
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& e) {
        return rejectedExternalStyle(
            source, externalStyleId,
            std::string("external room style could not be prepared: ") + e.what());
    } catch (...) {
        return rejectedExternalStyle(
            source, externalStyleId,
            "external room style could not be prepared: unknown error");
    }
}

SceneStyleCompileResult compileDojoProceduralRoomStyle(
    const mgfx::scene::Scene& source,
    const SceneStyleCompilePolicy& policy,
    SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    return compileProceduralStyle(
        source, kProceduralRoomStylePath, kProceduralRoomIdentity,
        "procedural-room.external-style", policy, assetCache, loadPolicy);
}

SceneStyleCompileResult compileDojoDecorationStyle(
    const mgfx::scene::Scene& source,
    DecorationOptics optics,
    const SceneStyleCompilePolicy& policy,
    SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    const bool transmission = optics == DecorationOptics::SelectedTransmission;
    return compileProceduralStyle(
        source, transmission ? kDecorationTransmissionStylePath : kDecorationStylePath,
        kDecorationIdentity,
        transmission ? "dojo-decorations.transmission-style"
                     : "dojo-decorations.external-style",
        policy, assetCache, loadPolicy);
}

SceneStyleCompileResult compileDojoDeckStyle(
    const mgfx::scene::Scene& source,
    const SceneStyleCompilePolicy& policy,
    SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    return compileProceduralStyle(
        source, kDeckStylePath, kDeckIdentity,
        "dojo-deck.external-style", policy, assetCache, loadPolicy);
}

SceneStyleCompileResult compileDojoLightGuideStyle(
    const mgfx::scene::Scene& source,
    const SceneStyleCompilePolicy& policy,
    SceneStyleAssetCache* assetCache,
    const SceneStyleAssetLoadPolicy& loadPolicy) {
    return compileProceduralStyle(
        source, kLightGuideStylePath, kLightGuideIdentity,
        "dojo-light-guide.external-style", policy, assetCache, loadPolicy);
}

}  // namespace mdojo::style

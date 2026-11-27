// Independent L01 room: rooml0202. Original room: room03s2.
#include "app/AssetPreflightCommand.h"

#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <new>
#include <string>
#include <utility>

#include "app/DesktopQualityPolicy.h"
#include "app/Room03aSelection.h"
#include "app/RoomL0202Selection.h"
#include "app/RoomL0202FactsJson.h"
#include "app/Room03bSelection.h"
#include "app/Room03bFactsJson.h"
#include "app/Room03b2FactsJson.h"
#include <nlohmann/json.hpp>
#ifdef MDOJO_HAS_PROC2A_CONTEMPLATIVE
#include "render/procedural2A/Room04a1Recipes.h"
#endif
#ifdef MDOJO_HAS_PROC2A
#include "render/procedural2A/Room03aRecipes.h"
#include "render/procedural2A/RoomL0202Composition.h"
#include "render/procedural2A/Room03mRecipes.h"
#include "render/procedural2A/Room03xRecipes.h"
#include "render/procedural2A/Room03x2Recipes.h"
#include "render/procedural2A/Room04x1Recipes.h"
#include "mgfx/procedural2A/Config.h"
#include "mgfx/procedural2A/SceneCompiler.h"
#endif
#ifdef MDOJO_HAS_PROC2B
#include "app/DojoPresentationGenerationConfigResolver.h"
#include "render/WorldRenderContract.h"
#include "render/procedural2B/Room03BComposition.h"
#include "render/procedural2B/Room03B2Composition.h"
#include "render/procedural2B/Room03BRecipe.h"
#endif
#include "app/SceneAssetSelection.h"
#include "assets/DojoAssetPlacement.h"
#include "assets/DojoAssetPreflight.h"
#include "assets/DojoDecorationPreparation.h"
#include "persistence/JsonEscape.h"
#include "render/DojoStylePreparationPolicy.h"

namespace mdojo {

namespace {

void writeJsonVisualCapabilities(std::ostream& out,
                                 const AssetVisualCapabilities& capabilities) {
    out << "{\"hasVertexUVs\":" << (capabilities.hasVertexUVs ? "true" : "false")
        << ",\"hasVertexColors\":" << (capabilities.hasVertexColors ? "true" : "false")
        << ",\"hasPBRMetallicRoughness\":"
        << (capabilities.hasPBRMetallicRoughness ? "true" : "false")
        << ",\"hasBaseColorTexture\":"
        << (capabilities.hasBaseColorTexture ? "true" : "false")
        << ",\"hasMetallicRoughnessTexture\":"
        << (capabilities.hasMetallicRoughnessTexture ? "true" : "false")
        << ",\"hasNormalTexture\":" << (capabilities.hasNormalTexture ? "true" : "false")
        << ",\"hasEmissiveTexture\":" << (capabilities.hasEmissiveTexture ? "true" : "false")
        << ",\"hasUnlit\":" << (capabilities.hasUnlit ? "true" : "false") << '}';
}

const char* preflightSurfaceDetailName(const AssetPreflightResult& result,
                                       bool selected) noexcept {
    if (!selected || !assetReadinessRenderable(result.readiness)) {
        return "not-available";
    }
    return assetSurfaceDetailName(classifyAssetSurfaceDetail(result.visualCapabilities));
}

void writeJsonStylePreparation(std::ostream& out, const style::SceneStyleReport* report) {
    if (!report) {
        out << "null"; // No preparation evidence, not a successful no-op.
        return;
    }
    out << "{\"status\":\"" << style::sceneStyleStatusName(report->status) << '"';
    const auto text = [&](const char* key, const std::string& value) {
        out << ",\"" << key << "\":\"" << jsonEscapeString(value) << '"';
    };
    text("styleId", report->styleId);
    out << ",\"styleVersion\":" << report->styleVersion;
    text("themeId", report->themeId);
    out << ",\"themeVersion\":" << report->themeVersion;
    text("themeSha256", report->themeSha256);
    text("assignmentSha256", report->assignmentSha256);
    text("surfaceTarget", report->surfaceTarget);
    text("surfaceResolutionSha256", report->surfaceResolutionSha256);
    text("sourceAssetSha256", report->sourceAssetSha256);
    text("textureSelectionSha256", report->textureSelectionSha256);
    text("diagnostic", report->diagnostic);
    out << ",\"selectedSurfaces\":" << report->selectedSurfaces
        << ",\"uvReadySelectedSurfaces\":" << report->uvReadySelectedSurfaces
        << ",\"tangentReadySelectedSurfaces\":" << report->tangentReadySelectedSurfaces
        << ",\"styleTextureBytes\":" << report->styleTextureBytes
        << ",\"generatedTangentMeshes\":" << report->generatedTangentMeshes
        << ",\"tangentSplitVertices\":" << report->tangentSplitVertices;
    const auto& implicit = report->implicitResolution;
    out << ",\"implicitResolution\":{\"assignmentSurfaces\":" << implicit.assignmentSurfaces
        << ",\"metadataSurfaces\":" << implicit.metadataSurfaces
        << ",\"heuristicSurfaces\":" << implicit.heuristicSurfaces
        << ",\"preservedSurfaces\":" << implicit.preservedSurfaces
        << ",\"unknownMetadataSurfaces\":" << implicit.unknownMetadataSurfaces
        << ",\"unlitSurfaces\":" << implicit.unlitSurfaces << "}}";
}

void writeJsonAsset(std::ostream& out, const char* role,
                    const AssetPreflightResult& result, bool selected, bool ok,
                    const style::SceneStyleReport* preparation) {
    const AssetCpuSummary& s = result.summary;
    char sourcePathFingerprint[17] = {};
    if (selected) {
        std::snprintf(sourcePathFingerprint, sizeof(sourcePathFingerprint), "%016llx",
                      static_cast<unsigned long long>(assetSourcePathFingerprint(s.sourcePath)));
    } else {
        std::snprintf(sourcePathFingerprint, sizeof(sourcePathFingerprint), "not-selected");
    }
    out << "{\"role\":\"" << role << "\",\"selected\":"
        << (selected ? "true" : "false")
        << ",\"ok\":" << (ok ? "true" : "false")
        << ",\"readiness\":\""
        << (selected ? assetReadinessName(result.readiness) : "not-selected") << "\""
        << ",\"failureCode\":\""
        << (selected ? assetFailureCodeName(assetFailureCodeForCpuReadiness(result.readiness))
                     : "none") << "\""
        << ",\"path\":\"" << jsonEscapeString(s.sourcePath) << "\""
        << ",\"sourcePathFingerprint\":\"" << sourcePathFingerprint << "\""
        << ",\"objects\":" << s.objectCount
        << ",\"meshes\":" << s.meshCount
        << ",\"materials\":" << s.materialCount
        << ",\"textures\":" << s.textureCount
        << ",\"triangles\":" << s.triangleCount
        << ",\"hasBounds\":" << (s.hasBounds ? "true" : "false")
        << ",\"visualCapabilities\":";
    writeJsonVisualCapabilities(out, result.visualCapabilities);
    out << ",\"surfaceDetail\":\""
        << preflightSurfaceDetailName(result, selected) << "\",\"diagnostics\":[";
    for (size_t i = 0; i < result.diagnostics.size(); ++i) {
        if (i) out << ',';
        out << '"' << jsonEscapeString(result.diagnostics[i]) << '"';
    }
    out << "],\"stylePreparation\":";
    writeJsonStylePreparation(out, preparation);
    out << '}';
}

void writeJsonDecorationPreparation(std::ostream& out,
                                    const DecorationPreparationEvidence& evidence,
                                    const char* roomBasis) {
    out << "{\"scope\":\"cpu-only\",\"nativePublished\":false,\"status\":\""
        << decorationPreparationStatusName(evidence.status) << '"'
        << ",\"sceneSealed\":"
        << (evidence.status == DecorationPreparationStatus::Ready ? "true" : "false")
        << ",\"roomBasis\":\"" << roomBasis << '"'
        << ",\"allowProceduralAnchors\":" << (evidence.allowProceduralAnchors ? "true" : "false")
        << ",\"sourceAnchorInputs\":" << evidence.sourceAnchorInputs
        << ",\"sourceAnchorInputSha256\":\"" << jsonEscapeString(evidence.sourceAnchorInputSha256) << '"'
        << ",\"themeAvailable\":" << (evidence.themeAvailable ? "true" : "false")
        << ",\"themePath\":\"" << jsonEscapeString(evidence.themePath) << '"'
        << ",\"themeId\":\"" << jsonEscapeString(evidence.themeId) << '"'
        << ",\"themeVersion\":" << evidence.themeVersion
        << ",\"themeSha256\":\"" << jsonEscapeString(evidence.themeSha256) << '"'
        << ",\"request\":";
    if (evidence.request) {
        const auto& request = *evidence.request;
        const auto previousPrecision = out.precision();
        out << std::setprecision(std::numeric_limits<float>::max_digits10);
        out << "{\"generator\":\"crystal_cluster\",\"anchors\":\"crystal.mount\""
            << ",\"seed\":" << request.seed << ",\"minCount\":" << request.minCount
            << ",\"maxCount\":" << request.maxCount << ",\"minScale\":" << request.minScale
            << ",\"maxScale\":" << request.maxScale << '}';
        out.precision(previousPrecision);
    } else out << "null";
    out << ",\"budgets\":{\"instances\":" << evidence.maxInstances
        << ",\"triangles\":" << evidence.maxTriangles
        << ",\"batches\":" << evidence.maxBatches << "},\"geometry\":";
    if (evidence.geometry) {
        const auto& geometry = *evidence.geometry;
        out << "{\"generatorId\":\"" << jsonEscapeString(geometry.generatorId) << '"'
            << ",\"generatorVersion\":" << geometry.generatorVersion
            << ",\"generatorConfigSha256\":\"" << jsonEscapeString(geometry.generatorConfigSha256) << '"'
            << ",\"sourceAnchorSelectionSha256\":\""
            << jsonEscapeString(geometry.sourceAnchorSelectionSha256) << '"';
        const auto count = [&](const char* key, std::size_t value) {
            out << ",\"" << key << "\":" << value;
        };
        count("candidateInstances", geometry.candidateInstances);
        count("admittedInstances", geometry.admittedInstances);
        count("crystalInstances", geometry.crystalInstances);
        count("structuralRibInstances", geometry.structuralRibInstances);
        count("structuralBracketInstances", geometry.structuralBracketInstances);
        count("crystalTrianglesPerInstance", geometry.crystalTrianglesPerInstance);
        count("structuralTrianglesPerInstance", geometry.structuralTrianglesPerInstance);
        count("structuralStations", geometry.structuralStations);
        count("crystalAnchors", geometry.crystalAnchors);
        count("crystalRadialSides", geometry.crystalRadialSides);
        count("submittedTriangles", geometry.submittedTriangles);
        count("addedBatches", geometry.addedBatches);
        count("transmissiveInstances", geometry.transmissiveInstances);
        const auto flag = [&](const char* key, bool value) {
            out << ",\"" << key << "\":" << (value ? "true" : "false");
        };
        flag("chamferedStructuralGeometry", geometry.chamferedStructuralGeometry);
        flag("usedSourceCrystalAnchors", geometry.usedSourceCrystalAnchors);
        flag("truncatedByInstanceBudget", geometry.truncatedByInstanceBudget);
        flag("truncatedByTriangleBudget", geometry.truncatedByTriangleBudget);
        flag("truncatedByBatchBudget", geometry.truncatedByBatchBudget);
        flag("rejectedByBatchBudget", geometry.rejectedByBatchBudget);
        out << '}';
    } else out << "null";
    out << ",\"stylePreparation\":";
    writeJsonStylePreparation(out, evidence.style ? &*evidence.style : nullptr);
    out << ",\"diagnostics\":[";
    for (std::size_t i = 0; i < evidence.diagnostics.size(); ++i) {
        if (i) out << ',';
        out << '"' << jsonEscapeString(evidence.diagnostics[i]) << '"';
    }
    out << "]}";
}

bool writePreflightReport(const std::string& path, bool proceduralRoom,
                          const AssetStylePreflightResult* room,
                          const AssetStylePreflightResult& saber,
                          bool roomOk, bool saberOk, SceneTheme theme,
                          const style::SceneStyleAssetLoadPolicy& loadPolicy,
                          const DecorationPreparationEvidence& decorations,
                          const char* roomBasis, const nlohmann::json& proc2aPreflight,
                          const nlohmann::json& proc2bPreflight = nullptr) {
    namespace fs = std::filesystem;
    const fs::path reportPath(path);
    std::error_code ec;
    if (!reportPath.parent_path().empty()) {
        fs::create_directories(reportPath.parent_path(), ec);
        if (ec) {
            std::fprintf(stderr, "[mdojoxr::preflight] FAILED: cannot create report directory for %s: %s\n",
                         path.c_str(), ec.message().c_str());
            return false;
        }
    }
    std::ofstream out(reportPath, std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "[mdojoxr::preflight] FAILED: cannot write report %s\n", path.c_str());
        return false;
    }
    out << "{\"schema\":\"mdojoxr.assetPreflight.v7\""
        << ",\"ok\":" << (roomOk && saberOk ? "true" : "false")
        << ",\"proceduralRoom\":" << (proceduralRoom ? "true" : "false")
        << ",\"stylePreparation\":{\"scope\":\"cpu-only\",\"deviceCapabilitiesResolved\":false"
        << ",\"theme\":\"" << sceneThemeName(theme) << '"'
        << ",\"themePath\":\"" << jsonEscapeString(loadPolicy.themePath.string()) << '"'
        << ",\"surfaceTarget\":\"" << style::surfaceTargetName(loadPolicy.target) << "\"}"
        << ",\"assets\":[";
    if (room) {
        writeJsonAsset(out, "room", room->asset, true, roomOk,
                       room->hasSceneStyleReport ? &room->sceneStyle : nullptr);
    } else {
        // Keep every role structurally identical for external tools. A skipped
        // room is a successful selected-scene decision, not a failed asset;
        // its empty summary deliberately makes all asset metrics zero.
        AssetPreflightResult skippedRoom;
        skippedRoom.diagnostics.push_back("procedural room selected");
        writeJsonAsset(out, "room", skippedRoom, false, true, nullptr);
    }
    out << ',';
    writeJsonAsset(out, "saber", saber.asset, true, saberOk,
                   saber.hasSceneStyleReport ? &saber.sceneStyle : nullptr);
    out << "],\"decorationPreparation\":";
    writeJsonDecorationPreparation(out, decorations, roomBasis);
    if (!proc2aPreflight.is_null()) out << ",\"procedural2a\":" << proc2aPreflight.dump();
    if (!proc2bPreflight.is_null()) out << ",\"procedural2b\":" << proc2bPreflight.dump();
    
    out << "}\n";
    if (!out) {
        std::fprintf(stderr, "[mdojoxr::preflight] FAILED: incomplete report %s\n", path.c_str());
        return false;
    }
    std::printf("[mdojoxr::preflight] wrote JSON report: %s\n", path.c_str());
    return true;
}

void printSceneStyleReport(const char* label,
                           const style::SceneStyleReport& report) {
    std::printf(
        "[mdojoxr::preflight] %s style: %s %s v%u, theme=%s v%u, "
        "%zu selected / %zu UV-ready / %zu tangent-ready, "
        "%zu Mikk mesh(es) / %zu split vertex(es), %.2f MiB cooked payload, "
        "%zu partition rule(s) / %zu object(s) / %zu selected tris\n",
        label, style::sceneStyleStatusName(report.status),
        report.styleId.empty() ? "<unnamed>" : report.styleId.c_str(),
        report.styleVersion,
        report.themeId.empty() ? "<none>" : report.themeId.c_str(),
        report.themeVersion, report.selectedSurfaces,
        report.uvReadySelectedSurfaces, report.tangentReadySelectedSurfaces,
        report.generatedTangentMeshes, report.tangentSplitVertices,
        static_cast<double>(report.styleTextureBytes) / (1024.0 * 1024.0),
        report.partitionRules, report.partitionedObjects,
        report.partitionSelectedTriangles);
    if (!report.surfaceTarget.empty()) {
        std::printf("[mdojoxr::preflight]   surface target=%s resolution=%s\n",
                    report.surfaceTarget.c_str(), report.surfaceResolutionSha256.c_str());
        for (const auto& rule : report.rules) {
            if (rule.surfaceLabel.empty()) continue;
            const auto origin = style::surfaceRuleOriginName(rule.origin);
            std::printf("[mdojoxr::preflight]   rule %s: %s -> %s (%.*s), matched=%zu selected=%zu\n",
                        rule.id.c_str(), rule.surfaceLabel.c_str(), rule.surfaceFamily.c_str(),
                        static_cast<int>(origin.size()), origin.data(),
                        rule.matched, rule.selected);
        }
        const auto& implicit = report.implicitResolution;
        if (implicit.assignmentSurfaces || implicit.metadataSurfaces ||
            implicit.heuristicSurfaces || implicit.preservedSurfaces) {
            std::printf("[mdojoxr::preflight]   source resolution: %zu assignment / %zu metadata / "
                        "%zu heuristic / %zu preserved; %zu unknown metadata / %zu unlit\n",
                        implicit.assignmentSurfaces, implicit.metadataSurfaces,
                        implicit.heuristicSurfaces, implicit.preservedSurfaces,
                        implicit.unknownMetadataSurfaces, implicit.unlitSurfaces);
        }
    }
    if (report.mappedMeshes != 0u) {
        std::printf("[mdojoxr::preflight]   mapping: %zu mesh(es), +%zu meshes / +%zu vertices, "
                    "%zu instanced object(s) / %zu instance(s), selection=%s\n",
                    report.mappedMeshes, report.mappingAdditionalMeshes,
                    report.mappingAdditionalVertices, report.instancedMappedObjects,
                    report.mappedInstances, report.mappingSelectionSha256.c_str());
    }
    std::printf("[mdojoxr::preflight]   selected geometric triangles with collapsed UV0: %zu\n",
                report.uvDegenerateSelectedTriangles);
    if (report.partitionRules != 0u) {
        std::printf(
            "[mdojoxr::preflight]   partition growth: +%zu mesh(es) / +%zu object(s) / +%zu vertex/vertices, selection=%s\n",
            report.partitionAdditionalMeshes, report.partitionAdditionalObjects,
            report.partitionAdditionalVertices,
            report.partitionSelectionSha256.empty() ? "<none>" :
                report.partitionSelectionSha256.c_str());
    }
    if (report.sourceAnchorRules != 0u) {
        std::printf(
            "[mdojoxr::preflight]   source anchors: %zu/%zu resolved, selection=%s\n",
            report.resolvedSourceAnchors, report.sourceAnchorRules,
            report.sourceAnchorSelectionSha256.empty() ? "<none>" :
                report.sourceAnchorSelectionSha256.c_str());
    }
    if (!report.texturePackageId.empty()) {
        std::printf(
            "[mdojoxr::preflight]   textures=%s v%u generator=%s v%u manifest=%s selection=%s\n",
            report.texturePackageId.c_str(), report.texturePackageVersion,
            report.textureGeneratorId.empty() ? "<unknown>" : report.textureGeneratorId.c_str(),
            report.textureGeneratorVersion,
            report.textureManifestSha256.empty() ? "<none>" :
                report.textureManifestSha256.c_str(),
            report.textureSelectionSha256.empty() ? "<none>" :
                report.textureSelectionSha256.c_str());
    }
    if (!report.sourceGeneratorId.empty()) {
        std::printf(
            "[mdojoxr::preflight]   source-generator=%s v%u config=%s\n",
            report.sourceGeneratorId.c_str(), report.sourceGeneratorVersion,
            report.sourceGeneratorConfigSha256.empty() ? "<none>" :
                report.sourceGeneratorConfigSha256.c_str());
    }
    for (const auto& partition : report.partitionRuleReports) {
        std::printf(
            "[mdojoxr::preflight]   partition=\"%s\" objects=%zu candidates=%zu selected=%zu tris\n",
            partition.id.c_str(), partition.matchedObjects,
            partition.candidateTriangles, partition.selectedTriangles);
    }
    for (const auto& rule : report.rules) {
        std::printf(
            "[mdojoxr::preflight]   rule=\"%s\" matched=%zu selected=%zu\n",
            rule.id.c_str(), rule.matched, rule.selected);
    }
    if (!report.diagnostic.empty()) {
        std::printf("[mdojoxr::preflight]   style diagnostic: %s\n",
                    report.diagnostic.c_str());
    }
}

void printSurfaceCatalog(const char* label,
                         const style::SurfaceCatalogReport& catalog) {
    std::printf("[mdojoxr::preflight] %s surfaces: %zu total / %zu UV-ready / %zu tangent-ready\n",
                label, catalog.surfaces.size(), catalog.uvReadySurfaces,
                catalog.tangentReadySurfaces);
    for (const auto& surface : catalog.surfaces) {
        std::printf(
            "[mdojoxr::preflight]   object=%zu src(node=%d mesh=%d prim=%d mat=%d) "
            "material=\"%s\" tris=%zu uv=%s tangent=%s\n",
            surface.objectIndex, surface.sourceNode, surface.sourceMesh,
            surface.sourcePrimitive, surface.sourceMaterial,
            surface.materialName.c_str(), surface.geometricTriangles,
            style::surfaceUvReadinessName(surface.uvReadiness),
            surface.tangentTextureReady() ?
                (surface.preparedTangentsUsable ? "mikk" : "authored") :
                (surface.sourceTangentsRepaired ? "render-fallback" :
                    (surface.sourceHasTangents ? "invalid" : "missing")));
    }
}

bool printPreflightResult(const char* label,
                          const AssetPreflightResult& result,
                          float previewHalfExtent) {
    const auto& s = result.summary;
    if (!assetReadinessHasCpuScene(result.readiness)) {
        std::fprintf(stderr, "[mdojoxr::preflight] %s FAILED: %s\n",
                     label, s.sourcePath.c_str());
        for (const auto& diagnostic : result.diagnostics) {
            std::fprintf(stderr, "[mdojoxr::preflight]   %s\n", diagnostic.c_str());
        }
        return false;
    }

    std::printf("[mdojoxr::preflight] %s OK: %s\n", label, s.sourcePath.c_str());
    std::printf("[mdojoxr::preflight]   %zu objects / %zu meshes / %zu materials / %zu textures / %zu tris\n",
                s.objectCount, s.meshCount, s.materialCount, s.textureCount, s.triangleCount);
    if (s.hasBounds) {
        const mgfx::math::vec3 centre = (s.aabbMin + s.aabbMax) * 0.5f;
        const mgfx::math::vec3 ext = (s.aabbMax - s.aabbMin) * 0.5f;
        std::printf("[mdojoxr::preflight]   bounds centre=(%.3f, %.3f, %.3f) "
                    "halfExtent=(%.3f, %.3f, %.3f)\n",
                    centre.x, centre.y, centre.z, ext.x, ext.y, ext.z);
        const AssetFloorPlacementPlan placement =
            planAssetOnFloor(s, mgfx::math::vec3(0.0f), previewHalfExtent);
        std::printf("[mdojoxr::preflight]   preview fit scale=%.5f targetHalfExtent=%.3f\n",
                    placement.uniformScale, previewHalfExtent);
    } else {
        std::fprintf(stderr, "[mdojoxr::preflight]   no mesh bounds\n");
        return false;
    }

    if (!assetReadinessRenderable(result.readiness)) {
        std::fprintf(stderr,
                     "[mdojoxr::preflight]   asset is not renderable "
                     "(need bounds, mesh, triangles)\n");
        return false;
    }
    if (!hasTextureSources(s)) {
        std::printf("[mdojoxr::preflight]   asset has no texture sources\n");
    }
    std::fflush(stdout);
    return true;
}

}  // namespace

int runAssetPreflightCommand(const AppOptions& options) {
    const SceneAssetSelection sceneAssets = selectSceneAssets(options);
    const DesktopQualityResolution quality = resolveDesktopQuality(options);
    const style::SceneStyleCompilePolicy& stylePolicy =
        quality.graphics.scene.stylePolicy;
    const auto styleLoadPolicy = resolveDojoStyleTextureIntent(
        quality.graphics.scene, resolveSceneThemePath(options.assetDir, options.sceneTheme));
    std::printf("[mdojoxr::preflight] scene theme: %s\n", styleLoadPolicy.themePath.string().c_str());
    std::printf("[mdojoxr::preflight] texture selection uses portable RGBA references; "
                "native device capability admission is unresolved\n");
    std::printf(
        "[mdojoxr::preflight] graphics policy: %.*s/%.*s (renderer=%.*s), "
        "style budget=%.2f MiB / %zu materials / %zu tangent split vertices / "
        "%zu partition meshes / %zu partition objects / %zu partition vertices\n",
        static_cast<int>(quality.graphics.profileName().size()),
        quality.graphics.profileName().data(),
        static_cast<int>(quality.graphics.detailName().size()),
        quality.graphics.detailName().data(),
        static_cast<int>(quality.effective.size()), quality.effective.data(),
        static_cast<double>(stylePolicy.maxStyleTextureBytes) / (1024.0 * 1024.0),
        stylePolicy.maxResolvedMaterials, stylePolicy.maxAdditionalTangentVertices,
        stylePolicy.maxPartitionAdditionalMeshes,
        stylePolicy.maxPartitionAdditionalObjects,
        stylePolicy.maxPartitionAdditionalVertices);
    // Match the runtime ownership exactly: --procedural-room passes no room
    // asset to DojoScene, whose procedural shell is then the selected scene
    // path. Preflight must validate only assets the selected path can adopt;
    // otherwise an intentionally unused/missing room blocks a valid
    // zero-asset-room preview before the renderer starts.
    bool roomOk = true;
    style::SceneStyleAssetCache preparationCache;
    AssetStylePreflightResult roomDetailed;
    const AssetStylePreflightResult* roomResult = nullptr;
    nlohmann::json proc2aPreflight = nullptr;
    nlohmann::json proc2bPreflight = nullptr;
    
    if (isRoomL0202(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"schema", "mdojoxr.rooml0202.preflight.v1"}, {"scope", "cpu-only"},
            {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#if defined(MDOJO_HAS_PROC2A) && MGFX_PROC2A_BRANCH && MGFX_PROC2A_BOTANY
        try {
            (void)resolveRoomL0202(sceneAssets.roomAssetPath);
            const auto composition = buildRoomL0202Composition();
            auto generation = rooml0202FactsJson(composition.facts);
            // This is a CPU inventory, not a native generation receipt. Do not
            // publish the native schema or invented zero-valued adoption counts.
            generation["native"] = nullptr;
            proc2aPreflight["generation"] = std::move(generation);
            proc2aPreflight["gardenSlots"] = composition.gardenSlots.size();
            proc2aPreflight["architectureRecipe"] = composition.architectureRecipe;
            proc2aPreflight["ok"] = true;
            std::printf("[rooml0202::preflight] CPU prepared outputSha256=%s; native admission unresolved\n",
                        composition.facts.outputSha256.c_str());
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            roomOk = false;
            proc2aPreflight["error"] = error.what();
        }
#else
        roomOk = false;
        proc2aPreflight["error"] = "RoomL0202 requires MGFX_ENABLE_PROC2A with BRANCH and BOTANY";
#endif
        if (!roomOk) std::fprintf(stderr, "[rooml0202::preflight] %s\n", proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isRoom04x1(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"schema", "mdojoxr.room04x1.preflight.v1"}, {"scope", "cpu-only"},
                   {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#if defined(MDOJO_HAS_PROC2A) && MGFX_PROC2A_ANIMATION
        const auto recipe = room04x1Recipe(sceneAssets.roomAssetPath);
        auto compiled = mgfx::proc2a::compileStarfield01(recipe, room04x1Limits(recipe));
        roomOk = bool(compiled);
        proc2aPreflight["ok"] = roomOk;
        if (compiled) {
            const auto& r = compiled->hull.report;
            proc2aPreflight["recipeSha256"] = r.recipeSha256;
            proc2aPreflight["modulesSha256"] = r.modulesSha256;
            proc2aPreflight["budgetSha256"] = r.budgetSha256;
            proc2aPreflight["layoutSha256"] = r.layoutSha256;
            proc2aPreflight["outputSha256"] = r.outputSha256;
            proc2aPreflight["animationSha256"] = r.animationSha256;
            proc2aPreflight["starLayers"] = compiled->starLayers.size();
            proc2aPreflight["textureSha256"] = r.textureSha256;
            proc2aPreflight["uniqueTriangles"] = r.uniqueTriangles;
            proc2aPreflight["expandedTriangles"] = r.expandedTriangles;
            proc2aPreflight["instances"] = r.instances;
            proc2aPreflight["materials"] = r.materials;
            proc2aPreflight["textureBytes"] = r.textureBytes;
            proc2aPreflight["compileMs"] = r.compileMs;
            std::printf("[room04x1::preflight] CPU compiled outputSha256=%s; native admission unresolved\n", r.outputSha256.c_str());
        } else proc2aPreflight["error"] = compiled.error().message;
#else
        roomOk = false;
        proc2aPreflight["error"] = "Room04x1 requires MGFX_ENABLE_PROC2A and MGFX_PROC2A_ANIMATION";
#endif
        if (!roomOk) std::fprintf(stderr, "[room04x1::preflight] %s\n", proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isRoom04a1(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"schema", "mdojoxr.room04a1.preflight.v1"}, {"scope", "cpu-only"},
                   {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#ifdef MDOJO_HAS_PROC2A_CONTEMPLATIVE
        const auto recipe = room04a1Recipe(sceneAssets.roomAssetPath);
        auto compiled = mgfx::proc2a::compileContemplativeRoom(recipe, room04a1Limits(recipe));
        roomOk = bool(compiled);
        proc2aPreflight["ok"] = roomOk;
        if (compiled) {
            const auto& r = compiled->report;
            proc2aPreflight["recipeSha256"] = r.recipeSha256;
            proc2aPreflight["modulesSha256"] = r.modulesSha256;
            proc2aPreflight["budgetSha256"] = r.budgetSha256;
            proc2aPreflight["layoutSha256"] = r.layoutSha256;
            proc2aPreflight["outputSha256"] = r.outputSha256;
            proc2aPreflight["textureSha256"] = r.textureSha256;
            proc2aPreflight["uniqueTriangles"] = r.uniqueTriangles;
            proc2aPreflight["expandedTriangles"] = r.expandedTriangles;
            proc2aPreflight["instances"] = r.instances;
            proc2aPreflight["materials"] = r.materials;
            proc2aPreflight["textureBytes"] = r.textureBytes;
            proc2aPreflight["compileMs"] = r.compileMs;
            std::printf("[room04a1::preflight] CPU compiled outputSha256=%s; native admission unresolved\n", r.outputSha256.c_str());
        } else proc2aPreflight["error"] = compiled.error().message;
#else
        roomOk = false;
        proc2aPreflight["error"] = "Room04a1 requires the 2A contemplative adapter and 2B patterns";
#endif
        if (!roomOk) std::fprintf(stderr, "[room04a1::preflight] %s\n", proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isRoom03x2(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"schema", "mdojoxr.room03x2.preflight.v1"}, {"scope", "cpu-only"},
                   {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#ifdef MDOJO_HAS_PROC2A
        const auto recipe = room03x2Recipe(sceneAssets.roomAssetPath);
        auto compiled = mgfx::proc2a::compileTidalArchive(recipe, room03x2Limits(recipe));
        roomOk = bool(compiled);
        proc2aPreflight["ok"] = roomOk;
        if (compiled) {
            const auto& r = compiled->report;
            proc2aPreflight["recipeSha256"] = r.recipeSha256;
            proc2aPreflight["modulesSha256"] = r.modulesSha256;
            proc2aPreflight["budgetSha256"] = r.budgetSha256;
            proc2aPreflight["layoutSha256"] = r.layoutSha256;
            proc2aPreflight["outputSha256"] = r.outputSha256;
            proc2aPreflight["textureSha256"] = r.textureSha256;
            proc2aPreflight["uniqueTriangles"] = r.uniqueTriangles;
            proc2aPreflight["expandedTriangles"] = r.expandedTriangles;
            proc2aPreflight["instances"] = r.instances;
            proc2aPreflight["materials"] = r.materials;
            proc2aPreflight["textureBytes"] = r.textureBytes;
            proc2aPreflight["compileMs"] = r.compileMs;
            std::printf("[room03x2::preflight] CPU compiled outputSha256=%s; native admission unresolved\n", r.outputSha256.c_str());
        } else proc2aPreflight["error"] = compiled.error().message;
#else
        roomOk = false;
        proc2aPreflight["error"] = "Room03x2 requires MGFX_ENABLE_PROC2A=ON";
#endif
        if (!roomOk) std::fprintf(stderr, "[room03x2::preflight] %s\n", proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isRoom03x(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"schema", "mdojoxr.room03x.preflight.v1"}, {"scope", "cpu-only"},
                   {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#ifdef MDOJO_HAS_PROC2A
        const auto recipe = room03xRecipe(sceneAssets.roomAssetPath);
        auto compiled = mgfx::proc2a::compileEclipseSanctuary(recipe, room03xLimits(recipe));
        roomOk = bool(compiled);
        proc2aPreflight["ok"] = roomOk;
        if (compiled) {
            const auto& r = compiled->report;
            proc2aPreflight["recipeSha256"] = r.recipeSha256;
            proc2aPreflight["modulesSha256"] = r.modulesSha256;
            proc2aPreflight["budgetSha256"] = r.budgetSha256;
            proc2aPreflight["layoutSha256"] = r.layoutSha256;
            proc2aPreflight["outputSha256"] = r.outputSha256;
            proc2aPreflight["textureSha256"] = r.textureSha256;
            proc2aPreflight["uniqueTriangles"] = r.uniqueTriangles;
            proc2aPreflight["expandedTriangles"] = r.expandedTriangles;
            proc2aPreflight["instances"] = r.instances;
            proc2aPreflight["materials"] = r.materials;
            proc2aPreflight["textureBytes"] = r.textureBytes;
            proc2aPreflight["compileMs"] = r.compileMs;
            std::printf("[room03x::preflight] CPU compiled outputSha256=%s; native admission unresolved\n", r.outputSha256.c_str());
        } else proc2aPreflight["error"] = compiled.error().message;
#else
        roomOk = false;
        proc2aPreflight["error"] = "Room03x requires MGFX_ENABLE_PROC2A=ON";
#endif
        if (!roomOk) std::fprintf(stderr, "[room03x::preflight] %s\n", proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isRoom03m(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"schema", "mdojoxr.room03m.preflight.v1"}, {"scope", "cpu-only"},
                   {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#ifdef MDOJO_HAS_PROC2A
        const auto recipe = room03mRecipe(sceneAssets.roomAssetPath);
        auto compiled = mgfx::proc2a::compileDigitalDojo(recipe, room03mLimits(recipe));
        roomOk = bool(compiled);
        proc2aPreflight["ok"] = roomOk;
        if (compiled) {
            const auto& r = compiled->report;
            proc2aPreflight["recipeSha256"] = r.recipeSha256;
            proc2aPreflight["modulesSha256"] = r.modulesSha256;
            proc2aPreflight["outputSha256"] = r.outputSha256;
            proc2aPreflight["budgetSha256"] = r.budgetSha256;
            proc2aPreflight["layoutSha256"] = r.layoutSha256;
            proc2aPreflight["animationSha256"] = r.animationSha256;
            proc2aPreflight["textureSha256"] = r.textureSha256;
            proc2aPreflight["residentUniqueTriangles"] = r.uniqueTriangles;
            proc2aPreflight["activeExpandedTriangles"] = r.expandedTriangles;
            proc2aPreflight["residentInstances"] = r.instances;
            proc2aPreflight["residentMaterials"] = r.materials;
            proc2aPreflight["residentTextureBytes"] = r.textureBytes;
            proc2aPreflight["residentCodeFrames"] = compiled->codeFrames.size();
            proc2aPreflight["framesPerSecond"] = compiled->framesPerSecond;
            proc2aPreflight["compilerMs"] = r.compileMs;
            std::printf("[room03m::preflight] CPU compiled outputSha256=%s; native admission unresolved\n", r.outputSha256.c_str());
        } else proc2aPreflight["error"] = compiled.error().message;
#else
        roomOk = false;
        proc2aPreflight["error"] = "Room03m requires MGFX_ENABLE_PROC2A=ON";
#endif
        if (!roomOk) std::fprintf(stderr, "[room03m::preflight] %s\n", proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isRoom03a(sceneAssets.roomAssetPath)) {
        proc2aPreflight = {{"scope","cpu-only"},{"nativePublished",false},
                   {"uri",sceneAssets.roomAssetPath},{"ok",false}};
#ifdef MDOJO_HAS_PROC2A
        auto recipe=room03aRecipe(sceneAssets.roomAssetPath);
        auto compiled=mgfx::proc2a::compile(recipe,mgfx::proc2a::limitsFor(recipe.quality));
        roomOk=bool(compiled);proc2aPreflight["ok"]=roomOk;
        if(compiled) {
            const auto&r=compiled->report;
            proc2aPreflight["recipeSha256"]=r.recipeSha256;proc2aPreflight["outputSha256"]=r.outputSha256;
            proc2aPreflight["modulesSha256"]=r.modulesSha256;proc2aPreflight["budgetSha256"]=r.budgetSha256;
            proc2aPreflight["layoutSha256"]=r.layoutSha256;proc2aPreflight["animationSha256"]=r.animationSha256;
            proc2aPreflight["textureSha256"]=r.textureSha256;
            proc2aPreflight["timingsMs"]={{"generationTotal",r.generationMs},{"compilerTotal",r.compileMs},{"layout",r.phaseMs[0]},{"pattern",r.phaseMs[1]},{"geometry",r.phaseMs[2]},{"surface",r.phaseMs[3]},{"compile",r.phaseMs[4]}};
            proc2aPreflight["uniqueTriangles"]=r.uniqueTriangles;proc2aPreflight["instances"]=r.instances;
            proc2aPreflight["textureBytes"]=r.textureBytes;
            std::printf("[room03a::preflight] CPU compiled outputSha256=%s; native admission unresolved\n",r.outputSha256.c_str());
        } else proc2aPreflight["error"]=compiled.error().message;
#else
        roomOk=false;proc2aPreflight["error"]="Room03a requires MGFX_ENABLE_PROC2A=ON";
#endif
        if(!roomOk)std::fprintf(stderr,"[room03a::preflight] %s\n",proc2aPreflight["error"].get<std::string>().c_str());
    } else if (isProcedural2B2RoomUri(sceneAssets.roomAssetPath) ||
               isProcedural2B4RoomUri(sceneAssets.roomAssetPath) ||
               isProcedural2B4B2RoomUri(sceneAssets.roomAssetPath) ||
               isProcedural2B4B3RoomUri(sceneAssets.roomAssetPath)) {
        const char* schema = isProcedural2B4B3RoomUri(sceneAssets.roomAssetPath)
            ? "mdojoxr.room04b3.preflight.v1" : isProcedural2B4B2RoomUri(sceneAssets.roomAssetPath)
            ? "mdojoxr.room04b2.preflight.v1" : isProcedural2B4RoomUri(sceneAssets.roomAssetPath)
            ? "mdojoxr.room04b1.preflight.v1" : "mdojoxr.room03b2.preflight.v1";
        proc2bPreflight = {{"schema", schema}, {"scope", "cpu-only"},
            {"nativePublished", false}, {"uri", sceneAssets.roomAssetPath}, {"ok", false}};
#ifdef MDOJO_HAS_PROC2B
        try {
            const auto contract = resolveWorldRenderContract(
                resolveDojoPresentationGenerationConfig(options, {.graphics = quality.graphics}));
            const bool unlit = contract.engineConfig.texturedUnlitMaterials && contract.engineConfig.inlineUnlitMaterials;
            const auto compiled = procedural2B::compileRoom03B2Composition(sceneAssets.roomAssetPath, contract.sceneProfile, unlit);
            roomOk = room03b2FactsValid(compiled.facts, false);
            proc2bPreflight["generation"] = room03b2FactsJson(compiled.facts, false);
            proc2bPreflight["effectiveUri"] = compiled.facts.uri;
            proc2bPreflight["ok"] = roomOk;
            if (!roomOk) proc2bPreflight["error"] = "invalid Room03B2 CPU facts";
        } catch (const std::bad_alloc&) { throw; }
        catch (const std::exception& error) { roomOk = false; proc2bPreflight["error"] = error.what(); }
#else
        roomOk = false;
        proc2bPreflight["error"] = "Room03B2 requires MGFX_ENABLE_PROC2B=ON";
#endif
    } else if (isProcedural2BRoomUri(sceneAssets.roomAssetPath)) {
        proc2bPreflight = {
            {"schema", "mdojoxr.room03b.preflight.v2"},
            {"scope", "cpu-only"},
            {"nativePublished", false},
            {"uri", sceneAssets.roomAssetPath},
            {"ok", false}};
#ifdef MDOJO_HAS_PROC2B
        try {
            const auto contract = resolveWorldRenderContract(
                resolveDojoPresentationGenerationConfig(options, {.graphics = quality.graphics}));
            const bool allowSelectiveUnlit = contract.engineConfig.texturedUnlitMaterials &&
                contract.engineConfig.inlineUnlitMaterials;
            const auto composition = procedural2B::compileRoom03BComposition(
                sceneAssets.roomAssetPath, contract.sceneProfile, allowSelectiveUnlit,
                procedural2B::Room03BCompileMode::OfflineSearch);
            roomOk =
                composition.aestheticScore.valid &&
                composition.architecture.receipt.sceneValidationPassed &&
                composition.garden.receipt.sceneValidationPassed &&
                composition.floor.receipt.sceneValidationPassed;
            auto generation = room03bFactsJson(composition.facts);
            // CPU preflight inventory only; native GPU replay counts are resolved at adoption.
            generation["native"] = nullptr;
            proc2bPreflight["generation"] = std::move(generation);
            proc2bPreflight["winningUri"] = composition.facts.uri;
            proc2bPreflight["renderPolicy"] = {
                {"profile", quality.graphics.profileName()},
                {"detail", quality.graphics.detailName()},
                {"selectiveUnlitAllowed", allowSelectiveUnlit}};
            proc2bPreflight["winningSeed"] = composition.facts.winningSeed;
            proc2bPreflight["candidatesEvaluated"] = composition.facts.candidatesEvaluated;
            proc2bPreflight["aestheticSummary"] = composition.aestheticScore.summary;
            proc2bPreflight["passesQualityGate"] = composition.aestheticScore.passesQualityGate;
            proc2bPreflight["ok"] = roomOk;
            std::printf(
                "[room03b::preflight] CPU prepared 3-domain uri=%s world=%s tier=%s "
                "outputSha256=%s uniqueTris=%zu expandedTris=%zu instances=%zu texBytes=%zu "
                "aesthetic=%.2f valid=%s\n",
                composition.facts.uri.c_str(),
                composition.facts.worldVariant.c_str(),
                composition.facts.tierName.c_str(),
                composition.facts.outputSha256.c_str(),
                composition.facts.uniqueTriangles,
                composition.facts.expandedTriangles,
                composition.facts.instances,
                composition.facts.textureBytes,
                static_cast<double>(composition.facts.aestheticScore),
                roomOk ? "true" : "false");
            std::printf("[room03b::preflight] pinned winner --room='%s' (evaluated=%u)\n",
                composition.facts.uri.c_str(), composition.facts.candidatesEvaluated);
            if (!roomOk) {
                proc2bPreflight["error"] = "One or more Room03B 2B domains failed CPU scene validation";
            }
        } catch (const std::bad_alloc&) {
            throw;
        } catch (const std::exception& error) {
            roomOk = false;
            proc2bPreflight["error"] = error.what();
        }
#else
        roomOk = false;
        proc2bPreflight["error"] = "Room03B requires MGFX_ENABLE_PROC2B=ON";
#endif
        if (!roomOk && proc2bPreflight.contains("error")) {
            std::fprintf(stderr, "[room03b::preflight] %s\n",
                         proc2bPreflight["error"].get<std::string>().c_str());
        }
    } else if (sceneAssets.usesProceduralRoom) {
        std::printf("[mdojoxr::preflight] room SKIPPED: procedural room selected\n");
    } else {
        roomDetailed = preflightGltfAssetDetailed(
            sceneAssets.roomAssetPath, stylePolicy, styleLoadPolicy, &preparationCache);
        roomResult = &roomDetailed;
        roomOk = printPreflightResult("room", roomDetailed.asset, 5.0f);
        if (roomDetailed.hasSurfaceCatalog) {
            printSurfaceCatalog("room", roomDetailed.surfaces);
        }
        if (roomDetailed.hasSceneStyleReport) {
            printSceneStyleReport("room", roomDetailed.sceneStyle);
        }
    }
    const AssetStylePreflightResult saberDetailed =
        preflightGltfAssetDetailed(
            sceneAssets.saberAssetPath, stylePolicy, styleLoadPolicy, &preparationCache);
    const bool saberOk = printPreflightResult("saber", saberDetailed.asset, 0.14f);
    if (saberDetailed.hasSurfaceCatalog) {
        printSurfaceCatalog("saber", saberDetailed.surfaces);
    }
    if (saberDetailed.hasSceneStyleReport) {
        printSceneStyleReport("saber", saberDetailed.sceneStyle);
    }
    // This branch is a CPU preview basis. Sealing/native adoption can still
    // choose another runtime fallback; no GPU eligibility is inferred here.
    const bool sourceRoom = roomResult && assetReadinessRenderable(roomResult->asset.readiness);
    const char* roomBasis = sceneAssets.usesProceduralRoom ? "procedural-selection"
        : sourceRoom ? "source-renderable" : "procedural-fallback";
    DecorationPreparationEvidence decorations;
    decorations.themePath = styleLoadPolicy.themePath.string();
    decorations.allowProceduralAnchors = !sourceRoom;
    if (sourceRoom) {
        decorations.sourceAnchorInputs = roomResult->sourceAnchors.anchors.size();
        decorations.sourceAnchorInputSha256 = roomResult->sourceAnchors.selectionSha256;
    }
    decorations.maxInstances = quality.graphics.scene.maxDecorationInstances;
    decorations.maxTriangles = quality.graphics.scene.maxDecorationTriangles;
    decorations.maxBatches = quality.graphics.scene.maxDecorationBatches;
    try {
        const style::SourceAnchorSet noAnchors;
        if (!isProceduralRoomRoute(sceneAssets.roomAssetPath)) {
        auto prepared = prepareDojoDecorations(
            dojoRoomEnvelope(sceneAssets.roomAssetPath), quality.graphics.scene,
            sourceRoom ? roomResult->sourceAnchors : noAnchors, dojoRoomPlacement(),
            !sourceRoom, styleLoadPolicy, preparationCache);
        decorations = std::move(static_cast<DecorationPreparationEvidence&>(prepared));
        }
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const std::exception& error) {
        decorations.diagnostics.emplace_back(error.what());
    } catch (...) {
        decorations.diagnostics.emplace_back("decoration CPU preparation failed: unknown error");
    }
    std::printf("[mdojoxr::preflight] decorations: %s (%s; native publication unresolved)\n",
                decorationPreparationStatusName(decorations.status), roomBasis);
    if (decorations.geometry) {
        const auto& geometry = *decorations.geometry;
        std::printf("[mdojoxr::preflight] decorations CPU: %zu/%zu instances, %zu triangles, "
                    "%zu batches; generator %s v%u\n", geometry.admittedInstances,
                    geometry.candidateInstances, geometry.submittedTriangles,
                    geometry.addedBatches, geometry.generatorId.c_str(), geometry.generatorVersion);
    }
    for (const auto& diagnostic : decorations.diagnostics) {
        std::fprintf(stderr, "[mdojoxr::preflight] decorations: %s\n", diagnostic.c_str());
    }
    const bool reportOk = options.preflightReportPath.empty() || writePreflightReport(
        options.preflightReportPath, sceneAssets.usesProceduralRoom, roomResult,
        saberDetailed, roomOk, saberOk, options.sceneTheme, styleLoadPolicy,
        decorations, roomBasis, proc2aPreflight, proc2bPreflight);
    return (roomOk && saberOk && reportOk) ? 0 : 1;
}

}  // namespace mdojo

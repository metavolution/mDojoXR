#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <type_traits>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "app/AppOptions.h"
#include "assets/DojoAssetAnalysis.h"
#include "assets/DojoAssetCpuLoad.h"
#include "assets/DojoAssetPreflight.h"
#include "assets/DojoAssetPlacement.h"
#include "assets/ScenePreparation.h"
#include "support/asset_bounds_checks.h"
#include "mgfx/scene/EmbeddedImageStore.h"

static_assert(std::is_same_v<mdojo::AssetPreflightResult, mdojo::AssetCpuEvidence>);
static_assert(std::is_base_of_v<mdojo::AssetCpuEvidence, mdojo::CpuAssetLoadResult>);

namespace {

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

mdojo::AppOptions parse(std::vector<const char*> args) {
    std::vector<char*> mutableArgs;
    mutableArgs.reserve(args.size());
    for (const char* arg : args) {
        mutableArgs.push_back(const_cast<char*>(arg));
    }
    return mdojo::parseOptions(static_cast<int>(mutableArgs.size()), mutableArgs.data());
}

bool finiteVec3(const mgfx::math::vec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool hasReportedMaterialTexture(const mdojo::AssetVisualCapabilities& capabilities) {
    return capabilities.hasBaseColorTexture ||
           capabilities.hasMetallicRoughnessTexture ||
           capabilities.hasNormalTexture ||
           capabilities.hasEmissiveTexture;
}

bool hasFailureCode(const mdojo::AssetPreflightResult& result, const char* expected) {
    return std::string(mdojo::assetFailureCodeName(
        mdojo::assetFailureCodeForCpuReadiness(result.readiness))) == expected;
}

bool checkEmbeddedSourceLifetime() {
    auto& store = mgfx::scene::EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount();
    const auto baselineBytes = store.totalBytes();
    // Another asset may still be reading its encoded source. Preflight must
    // release only its own imports, never clear the process-wide store.
    const unsigned char retainedBytes[] = {17, 29, 41};
    mgfx::scene::Scene retainedScene;
    retainedScene.textures.emplace_back().uri =
        store.store("image/x-test-retained", retainedBytes, sizeof(retainedBytes));
    mdojo::EmbeddedSceneSourcesGuard retainedSources(retainedScene);

    const std::filesystem::path fixtureDir = "build/audit/asset-preflight-lifetime-contract";
    std::filesystem::create_directories(fixtureDir);
    const auto fixturePath = fixtureDir / "embedded.gltf";
    for (int iteration = 0; iteration < 6; ++iteration) {
        const int branch = iteration % 3;
        {
            std::ofstream fixture(fixturePath, std::ios::trunc);
            if (!fixture) return fail("could not write embedded image fixture");
            // One triangle; one embedded PNG used by two distinct texture roles.
            // A metadata hint exercises applied styling; no hint preserves the
            // source; a missing theme exercises transactional style rejection.
            fixture << R"({"asset":{"version":"2.0"},
"buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAA"}],
"bufferViews":[{"buffer":0,"byteLength":36}],
"accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[1,1,0]}],
"images":[{"uri":"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNI61j1HwAFiAKYYfIIaAAAAABJRU5ErkJggg=="}],
"textures":[{"source":0}],
"materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":0}}}],
"meshes":[{"primitives":[{"attributes":{"POSITION":0},"material":0}]}],
"nodes":[{"mesh":0)";
            if (branch != 0) fixture << R"(,"extras":{"mdojo:surface":"metal.generic"})";
            fixture << R"(}],"scenes":[{"nodes":[0]}],"scene":0})";
            fixture.close();
            if (!fixture) return fail("could not finish embedded image fixture");
        }
        mdojo::style::SceneStyleAssetLoadPolicy loadPolicy;
        if (branch == 2) loadPolicy.themePath = fixtureDir / "missing-theme.json";
        const auto result = mdojo::preflightGltfAssetDetailed(fixturePath.string(), {}, loadPolicy);
        if (result.asset.readiness != mdojo::AssetReadiness::Renderable ||
            result.asset.summary.textureCount != 2 ||
            !result.asset.visualCapabilities.hasBaseColorTexture ||
            !result.asset.visualCapabilities.hasMetallicRoughnessTexture ||
            !result.hasSurfaceCatalog || !result.hasSceneStyleReport) {
            return fail("embedded fixture did not exercise textured preflight evidence");
        }
        const auto expectedStatus = branch == 0 ? mdojo::style::SceneStyleStatus::NotApplicable :
            branch == 1 ? mdojo::style::SceneStyleStatus::Applied : mdojo::style::SceneStyleStatus::Rejected;
        if (result.sceneStyle.status != expectedStatus) {
            return fail("embedded fixture did not exercise the intended style branch");
        }
        if (store.entryCount() != baselineEntries + 1 ||
            store.totalBytes() != baselineBytes + sizeof(retainedBytes)) {
            return fail("preflight retained embedded sources after producing its report");
        }
        const std::uint8_t* bytes = nullptr;
        std::size_t size = 0;
        if (!store.retrieve(retainedScene.textures.front().uri, &bytes, &size) ||
            size != sizeof(retainedBytes) || bytes[0] != retainedBytes[0] ||
            bytes[1] != retainedBytes[1] || bytes[2] != retainedBytes[2]) {
            return fail("preflight damaged another asset's encoded source");
        }
    }
    std::filesystem::remove(fixturePath);
    retainedSources.release();
    if (store.entryCount() != baselineEntries || store.totalBytes() != baselineBytes) {
        return fail("embedded preflight checks did not restore the original store");
    }
    return true;
}

bool checkLoadedDefaultAsset(const char* label, const std::string& path) {
    if (!std::filesystem::exists(path)) return fail("default asset path does not exist");

    auto& store = mgfx::scene::EmbeddedImageStore::instance();
    const auto baselineEntries = store.entryCount();
    const auto baselineBytes = store.totalBytes();
    const mdojo::AssetPreflightResult result = mdojo::preflightGltfAsset(path);
    if (store.entryCount() != baselineEntries || store.totalBytes() != baselineBytes) {
        return fail("compact preflight retained default-asset embedded sources");
    }
    if (result.readiness != mdojo::AssetReadiness::Renderable) {
        return fail("preflight did not mark default asset renderable");
    }
    if (result.summary.meshCount == 0) return fail("default asset has no meshes");
    if (result.summary.triangleCount == 0) return fail("default asset has no triangles");
    if (!result.summary.hasBounds) return fail("default asset has no bounds");
    if (!finiteVec3(result.summary.aabbMin) || !finiteVec3(result.summary.aabbMax)) {
        return fail("default asset bounds are not finite");
    }
    if (result.summary.aabbMax.x < result.summary.aabbMin.x ||
        result.summary.aabbMax.y < result.summary.aabbMin.y ||
        result.summary.aabbMax.z < result.summary.aabbMin.z) {
        return fail("default asset bounds are inverted");
    }
    if (std::string(label) == "room" && hasReportedMaterialTexture(result.visualCapabilities)) {
        return fail("textureless default room reported a supported material texture slot");
    }

    std::printf("%s: %zu objects / %zu meshes / %zu materials / %zu textures / %zu tris\n",
                label,
                result.summary.objectCount,
                result.summary.meshCount,
                result.summary.materialCount,
                result.summary.textureCount,
                result.summary.triangleCount);
    return true;
}

bool checkMissingFileFailsCleanly() {
    const mdojo::AssetPreflightResult result =
        mdojo::preflightGltfAsset("/tmp/mdojoxr_missing_asset_for_preflight.glb");
    if (result.readiness != mdojo::AssetReadiness::Missing) {
        return fail("missing asset did not preserve the missing verdict");
    }
    if (result.diagnostics.empty()) return fail("missing asset produced no diagnostic");
    if (!hasFailureCode(result, "source-missing")) {
        return fail("missing asset did not map to the stable failure code");
    }
    if (hasReportedMaterialTexture(result.visualCapabilities)) {
        return fail("missing asset published material capability provenance");
    }
    return true;
}

// A file that exists but fails to parse (bad GLB magic) is the load-failed
// branch of loadGltfAssetCpu — distinct from both the happy path and the
// missing-file path above. tinygltf's parse
// failures are try/catch-guarded in GLTFLoader::load(), so this must fail
// loudly via diagnostics, not silently report an empty-but-loaded scene.
bool checkMalformedFileFailsCleanly() {
    const std::string path = "/tmp/mdojoxr_malformed_asset_for_preflight.glb";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) return fail("could not write malformed asset fixture");
        out << "not a glb file, just garbage bytes";
    }

    const mdojo::AssetPreflightResult result = mdojo::preflightGltfAsset(path);
    std::filesystem::remove(path);

    if (result.readiness != mdojo::AssetReadiness::LoadFailed) {
        return fail("malformed asset did not preserve the load-failed verdict");
    }
    if (result.diagnostics.empty()) return fail("malformed asset produced no diagnostic");
    if (!hasFailureCode(result, "source-load-failed")) {
        return fail("malformed asset did not map to the stable failure code");
    }
    if (result.summary.meshCount != 0) return fail("malformed asset reported nonzero meshes");
    if (result.summary.hasBounds) return fail("malformed asset reported bounds");
    if (hasReportedMaterialTexture(result.visualCapabilities)) {
        return fail("malformed asset published material capability provenance");
    }
    return true;
}

// The current mGFX glTF loader rejects an empty-but-syntactically-valid scene
// before mDojoXR sees a CPU scene. Pin that boundary explicitly: it remains a
// load failure today, while AssetReadiness::NonRenderable stays available for
// a future loader that successfully returns geometry-free content.
bool checkEmptySceneIsRejectedByLoader() {
    const std::string path = "/tmp/mdojoxr_empty_asset_for_preflight.gltf";
    {
        std::ofstream out(path, std::ios::trunc);
        if (!out) return fail("could not write empty glTF fixture");
        out << "{\"asset\":{\"version\":\"2.0\"}}";
    }

    const mdojo::AssetPreflightResult result = mdojo::preflightGltfAsset(path);
    std::filesystem::remove(path);

    if (result.readiness != mdojo::AssetReadiness::LoadFailed) {
        return fail("empty glTF did not preserve the loader-failure verdict");
    }
    if (result.summary.meshCount != 0 || result.summary.triangleCount != 0 ||
        result.summary.hasBounds) {
        return fail("empty glTF reported drawable geometry");
    }
    if (!hasFailureCode(result, "source-load-failed")) {
        return fail("empty glTF did not map to the stable failure code");
    }
    if (hasReportedMaterialTexture(result.visualCapabilities)) {
        return fail("empty glTF published material capability provenance");
    }
    return true;
}

bool checkRenderableSummaryContract() {
    mdojo::AssetCpuSummary valid;
    valid.hasBounds = true;
    valid.meshCount = 1;
    valid.triangleCount = 1;
    if (!mdojo::isRenderableAssetSummary(valid)) {
        return fail("bounded mesh summary should be renderable");
    }

    mdojo::AssetCpuSummary noBounds = valid;
    noBounds.hasBounds = false;
    if (mdojo::isRenderableAssetSummary(noBounds)) {
        return fail("bounds-less summary should not be renderable");
    }

    mdojo::AssetCpuSummary noMeshes = valid;
    noMeshes.meshCount = 0;
    if (mdojo::isRenderableAssetSummary(noMeshes)) {
        return fail("mesh-less summary should not be renderable");
    }

    mdojo::AssetCpuSummary noTriangles = valid;
    noTriangles.triangleCount = 0;
    if (mdojo::isRenderableAssetSummary(noTriangles)) {
        return fail("triangle-less summary should not be renderable");
    }

    mdojo::AssetCpuSummary nonFinite = valid;
    nonFinite.aabbMax.x = std::numeric_limits<float>::infinity();
    if (mdojo::isRenderableAssetSummary(nonFinite)) {
        return fail("non-finite bounds should not be renderable");
    }

    mdojo::AssetCpuSummary inverted = valid;
    inverted.aabbMin.z = 2.0f;
    inverted.aabbMax.z = 1.0f;
    if (mdojo::isRenderableAssetSummary(inverted)) {
        return fail("inverted bounds should not be renderable");
    }

    mdojo::AssetCpuSummary large = valid;
    const float maximum = std::numeric_limits<float>::max();
    large.aabbMin = {maximum * 0.75f, -maximum, -1};
    large.aabbMax = {maximum, maximum, 1};
    const auto placement = mdojo::planAssetOnFloor(large, {0, 0, 0}, 5);
    if (!placement.usedBounds || !finiteVec3(placement.assetCentre) ||
        !finiteVec3(placement.assetHalfExtent) || !std::isfinite(placement.uniformScale) ||
        placement.uniformScale <= 0) {
        return fail("finite extreme source bounds overflowed placement arithmetic");
    }
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (!std::isfinite(placement.model[column][row])) {
                return fail("finite extreme source bounds produced a non-finite placement matrix");
            }
        }
    }

    // The external glTF loader presently rejects an empty scene before this
    // point, but a successful loader outcome with no drawable geometry is a
    // distinct, valid mDojoXR state. Exercise that state through the same
    // classifier the real CPU-load path uses.
    if (mdojo::classifyCpuAssetReadiness(true, true, noTriangles) !=
        mdojo::AssetReadiness::NonRenderable) {
        return fail("successful geometry-free load did not become non-renderable");
    }
    if (std::string(mdojo::assetFailureCodeName(
            mdojo::assetFailureCodeForCpuReadiness(mdojo::AssetReadiness::NonRenderable))) !=
            "source-non-renderable") {
        return fail("non-renderable readiness did not map to the stable failure code");
    }
    if (mdojo::classifyCpuAssetReadiness(false, true, valid) !=
        mdojo::AssetReadiness::Missing) {
        return fail("missing source did not take precedence in readiness classification");
    }
    if (mdojo::classifyCpuAssetReadiness(true, false, valid) !=
        mdojo::AssetReadiness::LoadFailed) {
        return fail("failed load did not take precedence in readiness classification");
    }
    if (mdojo::classifyCpuAssetReadiness(true, true, valid) !=
        mdojo::AssetReadiness::Renderable) {
        return fail("drawable summary did not remain renderable");
    }

    if (mdojo::hasTextureSources(valid)) {
        return fail("summary without textures should report no texture sources");
    }
    valid.textureCount = 1;
    if (!mdojo::hasTextureSources(valid)) {
        return fail("summary with a texture should report texture sources");
    }
    return true;
}

bool checkDrawableGeometryBoundsContract() {
    return asset_bounds_checks::checkDrawableGeometryBounds(fail);
}

bool checkVisualCapabilityProjectionContract() {
    mgfx::scene::AssetCapabilityReport extracted;
    extracted.hasVertexUVs = true;
    extracted.hasVertexColors = true;
    extracted.hasPBRMetallicRoughness = true;
    extracted.hasBaseColorTexture = true;
    extracted.hasNormalTexture = true;
    extracted.hasUnlit = true;

    const mdojo::AssetVisualCapabilities visual =
        mdojo::summarizeAssetVisualCapabilities(extracted);
    if (!visual.hasVertexUVs || !visual.hasVertexColors ||
        !visual.hasPBRMetallicRoughness || !visual.hasBaseColorTexture ||
        !visual.hasNormalTexture || !visual.hasUnlit) {
        return fail("visual capability projection lost supported facts");
    }
    if (visual.hasMetallicRoughnessTexture || visual.hasEmissiveTexture) {
        return fail("visual capability projection invented unsupported texture facts");
    }
    return true;
}

bool checkSurfaceDetailClassification() {
    mdojo::AssetVisualCapabilities capabilities;
    if (mdojo::classifyAssetSurfaceDetail(capabilities) !=
        mdojo::AssetSurfaceDetail::GeometryOnly) {
        return fail("empty visual capability set must be geometry-only");
    }

    capabilities.hasPBRMetallicRoughness = true;
    if (mdojo::classifyAssetSurfaceDetail(capabilities) !=
        mdojo::AssetSurfaceDetail::MaterialFactors) {
        return fail("PBR factors without detail sources must be material-factors");
    }

    capabilities.hasVertexColors = true;
    if (mdojo::classifyAssetSurfaceDetail(capabilities) !=
        mdojo::AssetSurfaceDetail::VertexColors) {
        return fail("vertex colors must outrank factor-only detail");
    }

    capabilities.hasNormalTexture = true;
    if (mdojo::classifyAssetSurfaceDetail(capabilities) !=
        mdojo::AssetSurfaceDetail::TextureMapped ||
        std::string(mdojo::assetSurfaceDetailName(
            mdojo::classifyAssetSurfaceDetail(capabilities))) != "texture-mapped") {
        return fail("bound texture slots must produce texture-mapped detail");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkEmbeddedSourceLifetime()) return 1;
    const auto options = parse({"mdojoxr"});
    if (!checkLoadedDefaultAsset("room", options.roomAsset)) return 1;
    if (!checkLoadedDefaultAsset("saber", options.saberAsset)) return 1;
    if (!checkMissingFileFailsCleanly()) return 1;
    if (!checkMalformedFileFailsCleanly()) return 1;
    if (!checkEmptySceneIsRejectedByLoader()) return 1;
    if (!checkRenderableSummaryContract()) return 1;
    if (!checkDrawableGeometryBoundsContract()) return 1;
    if (!checkVisualCapabilityProjectionContract()) return 1;
    if (!checkSurfaceDetailClassification()) return 1;

    std::printf("asset preflight contract ok\n");
    return 0;
}

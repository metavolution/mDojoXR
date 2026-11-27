#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

#include <nlohmann/json.hpp>

#include "app/DojoPresentationGenerationConfigResolver.h"
#include "app/QuestRoomSelection.h"
#include "assets/style/DojoRoomStyle.h"
#include "assets/AssetContentDigest.h"
#include "render/DojoStylePreparationPolicy.h"
#include "render/DojoStylePublicationIdentity.h"
#include "mgfx/vk/XREyeExtentPolicy.h"

namespace {
using namespace mdojo;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

AppOptions parse(std::initializer_list<const char*> arguments) {
    std::vector<char*> argv;
    for (const char* argument : arguments) argv.push_back(const_cast<char*>(argument));
    return parseOptions(static_cast<int>(argv.size()), argv.data());
}

void checkSelection() {
    const auto defaults = parse({"mdojoxr"});
    require(defaults.sceneRenderScale == 1.0f &&
            parse({"mdojoxr", "--scene-scale=0.75"}).sceneRenderScale == 0.75f &&
            parse({"mdojoxr", "--scene-scale=0.5", "--scene-scale=bad"}).sceneRenderScale == 0.5f &&
            parse({"mdojoxr", "--scene-scale=0.5", "--scene-scale=native"}).sceneRenderScale == 1.0f,
            "scene startup scale vocabulary/default/override failed");
    require(defaults.sceneTheme == SceneTheme::Off &&
            resolveSceneThemePath(defaults.assetDir, defaults.sceneTheme).empty(),
            "default theme changed");
    require(parse({"mdojoxr", "--scene-theme=winter"}).sceneTheme == SceneTheme::Winter,
            "winter CLI selection failed");
    require(parse({"mdojoxr", "--scene-theme=winter", "--scene-theme=solarpunk"}).sceneTheme == SceneTheme::Solarpunk,
            "last valid CLI theme did not win");
    require(parse({"mdojoxr", "--scene-theme=winter", "--scene-theme=unknown"}).sceneTheme == SceneTheme::Winter &&
            parse({"mdojoxr", "--scene-theme="}).sceneTheme == SceneTheme::Off,
            "invalid CLI theme changed valid/default intent");
    require(parse({"mdojoxr", "--scene-theme=winter", "--scene-theme=off"}).sceneTheme == SceneTheme::Off,
            "explicit off selection failed");
    SceneTheme intent = SceneTheme::Solarpunk;
    require(parseSceneTheme("winter", intent) && intent == SceneTheme::Winter,
            "shared host token parser rejected winter");
    for (const auto token : {"Winter", "../winter", "", "winter\n"}) {
        require(!parseSceneTheme(token, intent) && intent == SceneTheme::Winter,
                "invalid host token broadened allowed theme vocabulary");
    }
    const auto replay = parse({"mdojoxr", "--scene-theme=winter", "--replay=source.mdojoxr", "--record"});
    require(replay.sceneTheme == SceneTheme::Winter && replay.recordingPolicy == RecordingPolicy::Disabled &&
            !replay.enableXR && !replay.basicGame, "presentation intent changed replay exclusivity");
}

void checkHostNeutralConfiguration() {
    for (const auto name : {"room01s1", "room01s2", "room01s3"}) {
        const std::string argument = std::string("--room=") + name;
        const auto named = parse({"mdojoxr", argument.c_str()});
        DojoPresentationGenerationRequest namedRequest;
        namedRequest.graphics = resolveGraphicsQuality(
            GraphicsProfile::Mobile, GraphicsDetail::High,
            kDefaultMobileGlowMode, named.room01sRenderRecipe);
        const auto selected = resolveDojoPresentationGenerationConfig(named, namedRequest);
        auto candidate = selected;
        candidate.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low);
        const bool prototype3 = std::string_view(name) == "room01s3";
        require(selected.room01sPrototype3 == prototype3 &&
                candidate.room01sPrototype3 == prototype3,
                "preparation/replacement lost independent Room01s3 prototype intent");
    }
    auto options = parse({"mdojoxr", "--scene-theme=winter", "--asset-dir=/private/runtime/assets"});
    for (const auto profile : {GraphicsProfile::Mobile, GraphicsProfile::Desktop}) {
        for (const auto detail : {GraphicsDetail::Low, GraphicsDetail::High}) {
            DojoPresentationGenerationRequest request;
            request.graphics = resolveGraphicsQuality(profile, detail);
            auto generation = resolveDojoPresentationGenerationConfig(options, request);
            const auto preflight = resolveDojoStyleTextureIntent(
                request.graphics.scene, resolveSceneThemePath(options.assetDir, options.sceneTheme));
            require(generation.sceneThemePath == "/private/runtime/assets/styles/winter-festive.json" &&
                    preflight.themePath == generation.sceneThemePath,
                    "runtime/preflight/private Quest asset roots selected different themes");
            require(preflight.target == request.graphics.scene.styleTarget &&
                    preflight.maxReferencedTextureBytes == request.graphics.scene.stylePolicy.maxStyleTextureBytes &&
                    preflight.variants.preferredEdge == request.graphics.scene.preferredStyleTextureEdge &&
                    preflight.variants.supportedFormats == style::SceneStyleTextureVariantPolicy{}.supportedFormats,
                    "theme choice changed quality or fabricated native texture support");
            // This is the same independent config-value copy used by the
            // replacement owner; quality never owns the selected theme path.
            auto candidate = generation;
            candidate.graphics = resolveGraphicsQuality(profile,
                detail == GraphicsDetail::Low ? GraphicsDetail::High : GraphicsDetail::Low);
            require(candidate.sceneThemePath == generation.sceneThemePath,
                    "quality candidate lost independently owned theme intent");
        }
    }
    AppOptions quest;
    quest.sceneRenderScale = 0.75f;
    applyQuestRoomSelection(quest, QuestRoom::ForestAstra, "/private/runtime/assets/gltf/room01-complete.glb");
    DojoPresentationGenerationRequest request;
    request.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
    const auto generation = resolveDojoPresentationGenerationConfig(quest,request);
    require(generation.sceneRenderScale == 0.75f &&
            generation.roomAssetPath == kProceduralForestAstraRoomUri &&
            generation.visualProfile.lights[0].label == "astra-soft-daylight",
            "Quest selection lost Astra room or lighting at shared generation boundary");
    auto replacement = generation;
    replacement.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::Low);
    require(replacement.sceneRenderScale == 0.75f &&
            replacement.roomAssetPath == generation.roomAssetPath &&
            replacement.graphics.scene.astraBudget == generation.graphics.scene.astraBudget,
            "replacement recipe lost explicit room or preserved content envelope");

    QuestRoom room = QuestRoom::Room01;
    require(parseQuestRoom("room01s", room) && room == QuestRoom::Room01s,
            "Quest rejected independent Room 01s launch token");
    for (const auto token : {"Room01s", "room01s\n", "../room01s"})
        require(!parseQuestRoom(token, room) && room == QuestRoom::Room01s,
                "invalid Quest token changed room selection");
    applyQuestRoomSelection(quest, room,
        "/private/runtime/assets/gltf/room01-complete.glb",
        "/private/runtime/assets/gltf/room01s-complete.glb");
    const auto copy = resolveDojoPresentationGenerationConfig(quest, request);
    require(copy.roomAssetPath == "/private/runtime/assets/gltf/room01s-complete.glb" &&
            !quest.proceduralRoom && !quest.forestRoom && !quest.forestAstraRoom &&
            questSceneWorkloadIdentity(copy.roomAssetPath, copy.graphics.scene).room == "room01s",
            "Quest copy selection or requested workload identity drifted");
    for (const auto profile : {GraphicsProfile::Desktop, GraphicsProfile::Mobile}) {
        for (const auto detail : {GraphicsDetail::High, GraphicsDetail::Low}) {
            request.graphics = resolveGraphicsQuality(profile, detail);
            require(resolveDojoPresentationGenerationConfig(quest, request).roomAssetPath == copy.roomAssetPath,
                    "quality resolution replaced independently selected room");
        }
    }
    bool missingCopyRejected = false;
    try { applyQuestRoomSelection(quest, room, "assets/gltf/room01-complete.glb"); }
    catch (const std::invalid_argument&) { missingCopyRejected = true; }
    require(missingCopyRejected && quest.roomAsset == copy.roomAssetPath,
            "missing packaged copy silently selected procedural content or mutated intent");
}

mgfx::scene::Scene guideSource() {
    using namespace mgfx::scene;
    Scene source;
    MaterialDef material;
    material.name = "authored guide";
    material.baseColorFactor = {0.5f, 0.5f, 0.5f, 1};
    material.metallicFactor = 0;
    material.roughnessFactor = 0.5f;
    material.emissiveFactor = {0.2f, 0.3f, 0.4f};
    source.materials.push_back(material);
    MeshData mesh;
    mesh.vertices = {{{0, 0, 0}, {0, 0, 1}, {0, 0}},
                     {{1, 0, 0}, {0, 0, 1}, {1, 0}},
                     {{0, 1, 0}, {0, 0, 1}, {0, 1}}};
    mesh.indices = {0, 1, 2};
    source.meshes.push_back(std::move(mesh));
    SceneObject object;
    object.mesh = object.material = 0;
    object.metadata["mdojo:surface"] = "light.guide";
    source.objects.push_back(std::move(object));
    return source;
}

void checkProductPreparation() {
    using namespace mgfx::scene;
    const auto source = guideSource();
    style::SceneStyleAssetLoadPolicy offPolicy;
    offPolicy.themePath.clear();
    style::SceneStyleAssetCache offCache;
    const auto unstyled = style::compileDojoLightGuideStyle(source, {}, &offCache, offPolicy);
    require(unstyled.report.status == style::SceneStyleStatus::NotApplicable && !unstyled.derived &&
            offCache.verifiedPayloadBytes() == 0 && source.materials[0].baseColorFactor == mgfx::math::vec4(0.5f, 0.5f, 0.5f, 1),
            "themes off read/adopted authoring or changed source appearance");
    for (const auto profile : {GraphicsProfile::Mobile, GraphicsProfile::Desktop}) {
        const auto graphics = resolveGraphicsQuality(profile, GraphicsDetail::High);
        auto solarPolicy = resolveDojoStyleTextureIntent(
            graphics.scene, resolveSceneThemePath("assets", SceneTheme::Solarpunk));
        auto winterPolicy = resolveDojoStyleTextureIntent(
            graphics.scene, resolveSceneThemePath("assets", SceneTheme::Winter));
        style::SceneStyleAssetCache solarCache;
        const auto solar = style::compileDojoLightGuideStyle(source, graphics.scene.stylePolicy,
                                                           &solarCache, solarPolicy);
        style::SceneStyleAssetCache winterCache;
        winterCache.seedReusableTextures(solarCache, winterPolicy.maxReferencedTextureBytes);
        const auto winter = style::compileDojoLightGuideStyle(source, graphics.scene.stylePolicy,
                                                            &winterCache, winterPolicy);
        require(solar.derived && winter.derived && solar.report.status == style::SceneStyleStatus::Applied &&
                winter.report.status == style::SceneStyleStatus::Applied, "product adapter rejected selected theme");
        const auto& solarMaterial = solar.derived->materials[solar.derived->objects[0].material];
        const auto& winterMaterial = winter.derived->materials[winter.derived->objects[0].material];
        require(solarMaterial.baseColorFactor == mgfx::math::vec4(0.43f, 0.48f, 0.46f, 1) &&
                winterMaterial.baseColorFactor == mgfx::math::vec4(0.4f, 0.46f, 0.5f, 1),
                "theme selection did not change compiled guide palette");
        require(solar.report.themeId == "solarpunk_temple" && winter.report.themeId == "winter_festive" &&
                solar.report.assignmentSha256 == winter.report.assignmentSha256 &&
                solar.report.themeSha256 != winter.report.themeSha256 &&
                solar.report.surfaceResolutionSha256 != winter.report.surfaceResolutionSha256,
                "selected theme did not bind correct preparation identity");
        require(source.materials.size() == 1 && source.objects[0].material == 0 &&
                source.materials[0].baseColorFactor == mgfx::math::vec4(0.5f, 0.5f, 0.5f, 1) &&
                winterMaterial.emissiveFactor == source.materials[0].emissiveFactor &&
                winterMaterial.roughnessFactor == source.materials[0].roughnessFactor,
                "selected palette mutated source or unrelated authored response");
        const auto solarIdentity = makeDojoStylePublicationIdentity({&solar.report, 1}, 0);
        const auto winterIdentity = makeDojoStylePublicationIdentity({&winter.report, 1}, 0);
        require(solarIdentity.valid() && winterIdentity.valid() && solarIdentity.sha256 != winterIdentity.sha256,
                "publication identity ignored selected theme");

        // One cache cannot mix themes mid-generation; rejection preserves the
        // original snapshot and the caller's source appearance.
        const auto mixed = style::compileDojoLightGuideStyle(source, graphics.scene.stylePolicy,
                                                           &solarCache, winterPolicy);
        require(mixed.report.status == style::SceneStyleStatus::Rejected && !mixed.derived,
                "preparation owner accepted mixed theme revisions");
        const auto retained = style::compileDojoLightGuideStyle(source, graphics.scene.stylePolicy,
                                                              &solarCache, solarPolicy);
        require(retained.derived && retained.report.themeSha256 == solar.report.themeSha256,
                "failed mixed-theme candidate damaged accepted snapshot");
    }
}
void checkSelectedStylePackageRoot() {
    const auto root = std::filesystem::absolute("build/audit/selected-style-root-contract/styles");
    std::filesystem::create_directories(root);
    const auto themePath = root / "winter-festive.json";
    const auto assignmentPath = root / "light-guide.style.json";
    std::filesystem::copy_file("assets/styles/winter-festive.json", themePath,
                              std::filesystem::copy_options::overwrite_existing);
    std::ifstream input("assets/styles/light-guide.style.json");
    auto assignment = nlohmann::json::parse(input);
    assignment["id"] = "selected-root-only";
    {
        std::ofstream output(assignmentPath);
        output << assignment.dump() << '\n';
        output.close();
        require(!output.fail(), "failed to write selected-root assignment");
    }
    const auto source = guideSource();
    style::SceneStyleAssetLoadPolicy policy;
    policy.themePath = themePath;
    const auto result = style::compileDojoLightGuideStyle(source, {}, nullptr, policy);
    require(result.report.status == style::SceneStyleStatus::Applied && result.derived &&
            result.report.styleId == "selected-root-only", "selected theme used a CWD assignment");
    std::filesystem::remove(assignmentPath);
    const auto missing = style::compileDojoLightGuideStyle(source, {}, nullptr, policy);
    require(missing.report.status == style::SceneStyleStatus::Rejected && !missing.derived,
            "missing selected-root assignment silently fell back to CWD");
    require(source.materials.front().baseColorFactor == mgfx::math::vec4(0.5f, 0.5f, 0.5f, 1),
            "selected-root rejection mutated source appearance");
    std::filesystem::remove(themePath);
}
void checkIndependentRoomStyleDispatch() {
    // This is a style-adapter fixture, not a GLB-import fixture. Bind the
    // supplied CPU scene to distinct source bytes through the real digest gate.
    const auto root = std::filesystem::absolute("build/audit/room01s-style-dispatch");
    std::filesystem::create_directories(root / "assets/gltf");
    std::filesystem::create_directories(root / "assets/styles");
    const auto theme = root / "assets/styles/winter-festive.json";
    std::filesystem::copy_file("assets/styles/winter-festive.json", theme,
                              std::filesystem::copy_options::overwrite_existing);
    std::ifstream input("assets/styles/light-guide.style.json");
    const auto guideAssignment = nlohmann::json::parse(input);
    const auto write = [](const std::filesystem::path& path, const std::string& bytes) {
        std::ofstream output(path, std::ios::binary);
        output << bytes;
        output.close();
        require(!output.fail(), "failed to write room style fixture");
    };
    const auto source = guideSource();
    for (const auto room : {"room01", "room01s"}) {
        const std::string name(room);
        const std::string relative = "assets/gltf/" + name + "-complete.glb";
        const auto path = root / relative;
        write(path, "style-adapter-source-" + name);
        auto assignment = guideAssignment;
        assignment["id"] = name + ".dispatch-fixture";
        assignment["asset"] = {{"path", relative}, {"sha256", assetSha256Hex(path)}};
        const auto assignmentPath = root / ("assets/styles/" + name + ".style.json");
        write(assignmentPath, assignment.dump());
        style::SceneStyleAssetLoadPolicy policy;
        policy.themePath = theme;
        const auto styled = style::compileDojoRoomStyle(source, path.string(), {}, nullptr, policy);
        require(styled.derived && styled.report.styleId == name + ".dispatch-fixture",
                "built-in room used another room's reviewed assignment or generic style");
        style::SceneStyleAssetLoadPolicy off;
        off.themePath.clear();
        const auto unstyled = style::compileDojoRoomStyle(source, path.string(), {}, nullptr, off);
        require(!unstyled.derived && unstyled.report.status == style::SceneStyleStatus::NotApplicable,
                "themes-off room styling changed authored appearance");
        write(path, "changed-source");
        const auto rejected = style::compileDojoRoomStyle(source, path.string(), {}, nullptr, policy);
        require(!rejected.derived && rejected.report.status == style::SceneStyleStatus::Rejected &&
                rejected.report.styleId == name + ".external-style",
                "reviewed room accepted changed source bytes or borrowed rejection identity");
        write(path, "style-adapter-source-" + name);
        assignment["asset"]["path"] = "assets/gltf/some-other-room.glb";
        write(assignmentPath, assignment.dump());
        require(style::compileDojoRoomStyle(source, path.string(), {}, nullptr, policy).report.status ==
                    style::SceneStyleStatus::Rejected,
                "reviewed room accepted another source path");
        std::filesystem::remove(assignmentPath);
        require(style::compileDojoRoomStyle(source, path.string(), {}, nullptr, policy).report.status ==
                    style::SceneStyleStatus::Rejected,
                "missing own assignment fell back to another room's style");
        std::filesystem::remove(path);
    }
    std::filesystem::remove(theme);
}

void checkQuestRoomResolution() {
    DojoPresentationGenerationRequest request;
    request.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
    for (const auto token : {"room01", "room01s"}) {
        const std::string flag = std::string("--room=") + token;
        const auto options = parse({"mdojoxr", flag.c_str()});
        const auto generation = resolveDojoPresentationGenerationConfig(options, request);
        const auto mode = resolveQuestEyeResolution(options.questEyeResolution, generation.roomAssetPath);
        const auto fixed = resolveQuestFixedEyeExtent(mode, 1.0f, generation.sceneRenderScale);
        require(bool(fixed) == (std::string_view(token) == "room01s"),
                "Quest room default changed original or failed to pin Room 01s");
        if (fixed) {
            require(fixed->width == 2064 && fixed->height == 2208,
                    "Room 01s panel default lost exact dimensions");
            const auto allocated = mgfx::vk::resolveXREyeExtent(
                {1680, 1760}, {4096, 4096}, 1.0f, VkExtent2D{fixed->width, fixed->height});
            require(allocated.width == fixed->width && allocated.height == fixed->height,
                    "native extent policy silently resized fixed panel request");
            bool rejected = false;
            try { (void)mgfx::vk::resolveXREyeExtent(
                {1680, 1760}, {2048, 2208}, 1.0f, VkExtent2D{fixed->width, fixed->height}); }
            catch (const std::invalid_argument&) { rejected = true; }
            require(rejected, "unsupported fixed panel request silently shrank");
        }
    }
    require(resolveQuestEyeResolution(QuestEyeResolution::RoomDefault,
                "notassets/gltf/room01s-complete.glb") == QuestEyeResolution::RuntimeRecommended &&
            resolveQuestEyeResolution(QuestEyeResolution::RoomDefault, kProceduralForestAstraRoomUri) ==
                QuestEyeResolution::RuntimeRecommended,
            "copy policy leaked into custom or forest room");
    const auto recommended = resolveQuestEyeResolution(
        QuestEyeResolution::RuntimeRecommended, kDojoRoom01sAssetPath);
    require(!resolveQuestFixedEyeExtent(recommended, 0.75f, 0.5f),
            "explicit recommended diagnostic request was overridden");
    for (const auto scale : {0.5f, 0.75f, 0.0f, 1.1f, std::numeric_limits<float>::quiet_NaN()}) {
        for (const bool eye : {true, false}) {
            bool rejected = false;
            try { (void)resolveQuestFixedEyeExtent(
                QuestEyeResolution::Quest3Panel, eye ? scale : 1.0f, eye ? 1.0f : scale); }
            catch (const std::invalid_argument&) { rejected = true; }
            require(rejected, "scaled/invalid fixed panel request was admitted");
        }
    }
    bool unresolvedRejected = false;
    try { (void)resolveQuestFixedEyeExtent(QuestEyeResolution::RoomDefault, 1.0f, 1.0f); }
    catch (const std::invalid_argument&) { unresolvedRejected = true; }
    require(unresolvedRejected, "unresolved room policy reached native allocation");
}
} // namespace

int main() {
    try {
        checkSelection();
        checkHostNeutralConfiguration();
        checkProductPreparation();
        checkSelectedStylePackageRoot();
        checkIndependentRoomStyleDispatch();
        checkQuestRoomResolution();
        std::puts("scene_theme_selection_contract: PASS");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "scene_theme_selection_contract: FAIL: %s\n", error.what());
        return 1;
    }
}

#include <cstdio>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "app/AppOptions.h"
#include "tracking/MockTrackingSource.h"
#include "app/TrackingPipelineConfigResolver.h"
#include "mgfx/vk/XRDiagnosticViewRecipe.h"
#include "app/AmbientProbePreflightCommand.h"
#include "app/DesktopQualityPolicy.h"
#include "app/EffectiveSessionSummary.h"
#include "app/QuestRoomSelection.h"
#include "app/SceneAssetSelection.h"
#include "app/SceneWorkloadIdentityJson.h"
#include "render/Room01sVisualIdentity.h"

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

bool checkDiagnosticHeadViews() {
    using namespace mdojo;
    const std::array cases{QuestDiagnosticView::Legacy, QuestDiagnosticView::Front,
        QuestDiagnosticView::Rear, QuestDiagnosticView::Left, QuestDiagnosticView::Right};
    for (auto view : cases) {
        AppOptions options;
        options.questAutomatedTest = true;
        options.questDiagnosticView = view;
        const auto tracking = resolveTrackingPipelineConfig(options);
        auto recipe = mgfx::vk::kXRDiagnosticViewRecipe;
        if (auto yaw = questDiagnosticHeadYaw(view)) {
            recipe.yawRadians.fill(*yaw);
            recipe.yawRadians[0] = 0.f;
            recipe.yawBoundariesSeconds[0] = kQuestDiagnosticViewSettleSeconds;
        }
        if (!recipe.valid()) return fail("fixed diagnostic recipe invalid");
        for (double t : {0., .999, 1., 2.5, 2.999, 3., 6.999, 7., 10.999, 11., 13.999, 14., 32.}) {
            const auto sample = mockQuestAutomationSample(t, tracking.mockQuestHeadYaw, tracking.mockQuestHeadYawStartSeconds);
            const float yaw = recipe.yawAtTime(t);
            if (std::abs(sample.head.orientation[1] - std::sin(yaw * .5f)) > 1e-6f ||
                std::abs(sample.head.orientation[3] - std::cos(yaw * .5f)) > 1e-6f ||
                sample.head.position[1] != recipe.headHeightM)
                return fail("synthetic tracking and stereo recipe diverged");
            const auto legacy = mockQuestAutomationSample(t);
            if (!std::equal(sample.rightPose.position, sample.rightPose.position + 3, legacy.rightPose.position) ||
                !std::equal(sample.leftPose.position, sample.leftPose.position + 3, legacy.leftPose.position) ||
                !std::equal(sample.rightPose.orientation, sample.rightPose.orientation + 4, legacy.rightPose.orientation))
                return fail("diagnostic head turn changed anchored hand interaction");
        }
    }
    if (questDiagnosticHeadYaw(QuestDiagnosticView::Legacy))
        return fail("legacy view must retain original timed yaw route");
    // Assert facing semantics independently of the mapping/recipe plumbing.
    const float left = *questDiagnosticHeadYaw(QuestDiagnosticView::Left);
    const float right = *questDiagnosticHeadYaw(QuestDiagnosticView::Right);
    const float rear = *questDiagnosticHeadYaw(QuestDiagnosticView::Rear);
    if (-std::sin(left) > -.999f || -std::sin(right) < .999f || -std::cos(rear) < .999f)
        return fail("diagnostic view facing convention reversed");
    return true;
}

bool checkDefaults() {
    const auto o = parse({"mdojoxr"});
    if (o.visualSaberTrail) return fail("saber trails must be off by default");
    if (!parse({"mdojoxr", "--saber-trail"}).visualSaberTrail ||
        parse({"mdojoxr", "--saber-trail", "--no-saber-trail"}).visualSaberTrail) {
        return fail("saber trails must require explicit opt-in and honor explicit disable");
    }
    if (o.enableXR) return fail("XR should be opt-in");
    if (o.basicGame) return fail("basic game should be opt-in");
    if (o.mockGuardDrill) return fail("mock guard drill should be opt-in");
    if (o.mockControllerDropout) return fail("mock controller dropout should be opt-in");
    if (o.mockHeadsetDropout) return fail("mock headset dropout should be opt-in");
    if (o.metaImmortal) return fail("MeTaImmOrTaL should be opt-in");
    if (o.wellness) return fail("wellness should be opt-in");
    if (o.level != "1") return fail("default start level should be 1");
    if (o.recordingPolicy != mdojo::RecordingPolicy::BestEffort) {
        return fail("recording should default to best-effort");
    }
    if (o.roomAsset != "assets/gltf/room01-complete.glb") return fail("default room path mismatch");
    if (o.saberAsset != "assets/gltf/obi_wans_light_saber.glb") {
        return fail("default saber path mismatch");
    }
    if (o.screenshotPathExplicit) {
        return fail("default screenshot path must remain build-local");
    }
    return true;
}

bool checkAssetDirDerivesDefaults() {
    const auto o = parse({"mdojoxr", "--asset-dir=/tmp/dojo-assets"});
    if (o.roomAsset != "/tmp/dojo-assets/gltf/room01-complete.glb") {
        return fail("asset-dir did not derive room path");
    }
    if (o.saberAsset != "/tmp/dojo-assets/gltf/obi_wans_light_saber.glb") {
        return fail("asset-dir did not derive saber path");
    }
    return true;
}

bool checkExplicitAssetOverrides() {
    const auto o = parse({"mdojoxr", "--asset-dir=/tmp/dojo-assets",
                          "--room=/custom/room.glb", "--saber=/custom/saber.glb"});
    if (o.roomAsset != "/custom/room.glb") return fail("explicit room override lost");
    if (o.saberAsset != "/custom/saber.glb") return fail("explicit saber override lost");
    const auto copy = parse({"mdojoxr", "--room=room01s", "--asset-dir=assets"});
    if (copy.roomAsset != "assets/gltf/room01s-complete.glb" ||
        copy.proceduralRoom || copy.forestRoom || copy.forestAstraRoom) {
        return fail("built-in Room 01s selection lost its independent asset");
    }
    if (parse({"mdojoxr", "--room=room01s", "--room=/custom/room.glb"}).roomAsset != "/custom/room.glb" ||
        parse({"mdojoxr", "--room=/custom/room.glb", "--room=room01s"}).roomAsset != "assets/gltf/room01s-complete.glb" ||
        parse({"mdojoxr", "--room=room01s", "--room=room01"}).roomAsset != "assets/gltf/room01-complete.glb" ||
        parse({"mdojoxr", "--room=room01s", "--asset-dir=build/admission-assets"}).roomAsset !=
            "build/admission-assets/gltf/room01s-complete.glb") {
        return fail("built-in/path overrides must honor final room and asset root");
    }
    return true;
}

bool checkRoom02sVariant() {
    using namespace mdojo;
    const auto options = parse({"mdojoxr", "--room=room02s1", "--asset-dir=assets",
        "--room01s-content=lean", "--room01s-render=direct4", "--graphics-detail=low"});
    const auto selection = selectSceneAssets(options);
    if (!procedural::isRoom02s1(selection.roomAssetPath) || !selection.usesProceduralRoom ||
        selection.usesForestRoom || options.room01sPrototype3 ||
        options.room01sContent != Room01sContent::Reference ||
        options.graphicsProfile != "mobile" || options.graphicsDetail != "high" ||
        options.room01sRenderRecipe != Room01sRenderRecipe::Direct2 ||
        options.questEyeResolution != QuestEyeResolution::Quest3Panel ||
        options.visualLed || options.visualStars || options.animatedDojo || !options.visualGlow)
        return fail("Room02s1 must retain its procedural/panel/direct2 recipe");
    QuestRoom room;
    if (!parseQuestRoom("room02s1", room) || room != QuestRoom::Room02s1)
        return fail("Quest Room02s1 token missing");
    AppOptions quest;
    applyQuestRoomSelection(quest, room, "", ""); // No materialized room GLB required.
    applyRoom02sVariant(quest, "room02s1");
    if (selectSceneAssets(quest).roomAssetPath != selection.roomAssetPath ||
        quest.room01sRenderRecipe != options.room01sRenderRecipe ||
        quest.room01sPrototype3 || quest.room01sContent != Room01sContent::Reference)
        return fail("Quest and desktop Room02s1 recipes diverge");
    const auto graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High,
        kDefaultMobileGlowMode, options.room01sRenderRecipe);
    const auto renderer = resolveRendererQuality(graphics);
    if (renderer.presentationPath != mgfx::PresentationPath::DirectForward ||
        renderer.directForwardSamples != 2 || renderer.bloomEnabled)
        return fail("Room02s1 render intent must resolve to direct/2x without bloom");
    if (parse({"mdojoxr", "--room=room02s1", "--room=room01"}).roomAsset !=
        "assets/gltf/room01-complete.glb" ||
        parse({"mdojoxr", "--room=room01s3", "--room=room02s1"}).room01sPrototype3)
        return fail("final room selection must cancel the previous named recipe");
    auto facts = makeSceneAdoptionFacts("room02s1", false, false, true, false, false,
        std::string(procedural::kRoom02s1Uri));
    facts.room02s = procedural::Room02sAdoptionFacts{100, 50, true};
    const auto native = sceneWorkloadIdentityJson(adoptedSceneWorkloadIdentity(facts, {}));
    if (native["recipe"]["revision"] != 1 || native["recipe"]["uri"] != procedural::kRoom02s1Uri ||
        native["adoption"]["effectiveRoom"] != "room02s1" ||
        !native["adoption"]["proceduralRoom"]["decorationsAdopted"].get<bool>())
        return fail("Room02s1 identity must describe actual procedural adoption");
    for (int invalid = 0; invalid < 3; ++invalid) {
        auto rejectedFacts = facts;
        if (invalid == 0) rejectedFacts.roomAdopted = false;
        if (invalid == 1) rejectedFacts.requestedProceduralUri = "procedural://dojo-room?seed=7";
        if (invalid == 2) rejectedFacts.room02s.reset();
        bool rejected = false;
        try { (void)sceneWorkloadIdentityJson(adoptedSceneWorkloadIdentity(rejectedFacts, {})); }
        catch (const std::runtime_error&) { rejected = true; }
        if (!rejected) return fail("Room02s1 accepted fallback or substituted identity");
    }
    return true;
}

bool checkRoom02s2Variant() {
    using namespace mdojo;
    const auto options = parse({"mdojoxr", "--room=room02s2", "--asset-dir=assets",
        "--room01s-content=lean", "--room01s-render=direct4", "--graphics-detail=low"});
    const auto selection = selectSceneAssets(options);
    if (!procedural::isRoom02s2(selection.roomAssetPath) || !selection.usesProceduralRoom ||
        selection.usesForestRoom || options.room01sPrototype3 ||
        options.room01sContent != Room01sContent::Reference ||
        options.graphicsProfile != "mobile" || options.graphicsDetail != "high" ||
        options.room01sRenderRecipe != Room01sRenderRecipe::Direct4 ||
        options.questEyeResolution != QuestEyeResolution::Quest3Panel ||
        options.visualLed || options.visualStars || options.animatedDojo || !options.visualGlow)
        return fail("Room02s2 must retain its procedural/panel/direct4 recipe");
    QuestRoom room;
    if (!parseQuestRoom("room02s2", room) || room != QuestRoom::Room02s2)
        return fail("Quest Room02s2 token missing");
    AppOptions quest;
    applyQuestRoomSelection(quest, room, "", ""); // No materialized room GLB required.
    applyRoom02sVariant(quest, "room02s2");
    if (selectSceneAssets(quest).roomAssetPath != selection.roomAssetPath ||
        quest.room01sRenderRecipe != options.room01sRenderRecipe ||
        quest.room01sPrototype3 || quest.room01sContent != Room01sContent::Reference)
        return fail("Quest and desktop Room02s2 recipes diverge");
    const auto graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High,
        kDefaultMobileGlowMode, options.room01sRenderRecipe);
    const auto renderer = resolveRendererQuality(graphics);
    if (renderer.presentationPath != mgfx::PresentationPath::DirectForward ||
        renderer.directForwardSamples != 4 || renderer.bloomEnabled)
        return fail("Room02s2 render intent must resolve to direct/4x without bloom");
    if (parse({"mdojoxr", "--room=room02s2", "--room=room01"}).roomAsset !=
        "assets/gltf/room01-complete.glb" ||
        parse({"mdojoxr", "--room=room01s3", "--room=room02s2"}).room01sPrototype3)
        return fail("final room selection must cancel the previous named recipe");
    auto facts = makeSceneAdoptionFacts("room02s2", false, false, true, false, false,
        std::string(procedural::kRoom02s2Uri));
    facts.room02s = procedural::Room02sAdoptionFacts{100, 50, true};
    const auto native = sceneWorkloadIdentityJson(adoptedSceneWorkloadIdentity(facts, {}));
    if (native["recipe"]["revision"] != 1 || native["recipe"]["uri"] != procedural::kRoom02s2Uri ||
        native["adoption"]["effectiveRoom"] != "room02s2" ||
        !native["adoption"]["proceduralRoom"]["decorationsAdopted"].get<bool>())
        return fail("Room02s2 identity must describe actual procedural adoption");
    for (int invalid = 0; invalid < 3; ++invalid) {
        auto rejectedFacts = facts;
        if (invalid == 0) rejectedFacts.roomAdopted = false;
        if (invalid == 1) rejectedFacts.requestedProceduralUri = "procedural://dojo-room?seed=7";
        if (invalid == 2) rejectedFacts.room02s.reset();
        bool rejected = false;
        try { (void)sceneWorkloadIdentityJson(adoptedSceneWorkloadIdentity(rejectedFacts, {})); }
        catch (const std::runtime_error&) { rejected = true; }
        if (!rejected) return fail("Room02s2 accepted fallback or substituted identity");
    }
    return true;
}

bool checkProcedural2ASuccessorAnd2BVariants() {
    using namespace mdojo;
    struct Proc2ACase {
        const char* token;
        std::string_view canonicalUri;
        QuestRoom questEnum;
        bool animated;
        bool stars;
        int starCount;
        void (*validate)(const AppOptions&);
    };
    const std::array<Proc2ACase, 5> cases{{
        {"room03s2", kRoom03s2Uri, QuestRoom::Room03s2, false, false, 0, validateRoom03s2Selection},
        {"room04x1", kRoom04x1Uri, QuestRoom::Room04x1, true,  true,  kRoom04x1StarCount, validateRoom04x1Selection},
        {"room03m",  kRoom03mUri,  QuestRoom::Room03m,  false, false, 1500, validateRoom03mSelection},
        {"room03x",  kRoom03xUri,  QuestRoom::Room03x,  false, false, 1500, validateRoom03xSelection},
        {"room03x2", kRoom03x2Uri, QuestRoom::Room03x2, false, false, 1500, validateRoom03x2Selection},
    }};
    if (kRoom04x1StarCount != 384) return fail("Room04x1 star count must equal 3 * 128 (384)");

    for (const auto& c : cases) {
        const std::string arg = std::string("--room=") + c.token;
        const auto o = parse({"mdojoxr", arg.c_str()});
        const auto selection = selectSceneAssets(o);
        if (o.roomAsset != c.canonicalUri || selection.roomAssetPath != c.canonicalUri ||
            !selection.usesProceduralRoom || selection.usesForestRoom ||
            o.graphicsProfile != "mobile" || o.graphicsDetail != "high" ||
            o.room01sRenderRecipe != Room01sRenderRecipe::Direct4 ||
            o.questEyeResolution != QuestEyeResolution::Quest3Panel ||
            o.questFoveation != QuestFoveationMode::Off || !o.directDitherEnabled ||
            o.animatedDojo != c.animated || o.visualStars != c.stars || !o.visualGlow) {
            return fail("Procedural 2A successor room did not pin Mobile High/Direct4/Quest3Panel policy");
        }
        c.validate(o);

        if (std::string_view(c.token) != "room03m") {
            bool multiRoomRejected = false;
            try { (void)parse({"mdojoxr", "--room=room01", arg.c_str()}); }
            catch (const std::invalid_argument&) { multiRoomRejected = true; }
            if (!multiRoomRejected) return fail("Exclusive Procedural 2A room accepted multiple --room flags");
        }

        QuestRoom qr{};
        if (!parseQuestRoom(c.token, qr) || qr != c.questEnum) {
            return fail("Quest room token parsing failed for Procedural 2A successor room");
        }
        AppOptions quest;
        applyQuestRoomSelection(quest, qr, "");
        if (quest.roomAsset != c.canonicalUri ||
            questSceneWorkloadIdentity(quest.roomAsset, {}).room != c.token) {
            return fail("Quest room selection or workload identity diverged from canonical URI");
        }

        auto mutated = o;
        mutated.sceneRenderScale = 0.75f;
        bool rejected = false;
        try { c.validate(mutated); }
        catch (const std::invalid_argument&) { rejected = true; }
        if (!rejected) return fail("Procedural 2A successor room accepted lowered sceneRenderScale");
    }

    // Verify Room03B & Room03B2 CLI and Quest selection routing.
    for (const auto& [token, expectedRoom, expectedEnum] :
         std::array<std::tuple<const char*, std::string_view, QuestRoom>, 2>{{
             {"room03b", "room03b", QuestRoom::Room03b},
             {"room03b2", "room03b2", QuestRoom::Room03b2},
         }}) {
        const std::string arg = std::string("--room=") + token;
        const auto o = parse({"mdojoxr", arg.c_str()});
        const auto selection = selectSceneAssets(o);
        if (!selection.usesProceduralRoom || selection.usesForestRoom ||
            questSceneWorkloadIdentity(selection.roomAssetPath, {}).room != expectedRoom) {
            return fail("Procedural 2B CLI selection or workload identity drifted");
        }
        QuestRoom qr{};
        if (!parseQuestRoom(token, qr) || qr != expectedEnum) {
            return fail("Quest room token parsing failed for Procedural 2B room");
        }
        AppOptions quest;
        applyQuestRoomSelection(quest, qr, "");
        if (quest.room01sRenderRecipe != Room01sRenderRecipe::Direct4 ||
            questSceneWorkloadIdentity(quest.roomAsset, {}).room != expectedRoom ||
            !isProceduralRoomRoute(quest.roomAsset) ||
            !isMultiWindowQuestAutomatedRoom(quest.roomAsset)) {
            return fail("Quest Procedural 2B selection did not pin Direct4 and canonical URI");
        }
    }
    if (!isProceduralRoomRoute("room03a") || isMultiWindowQuestAutomatedRoom("room03a") ||
        !isProceduralRoomRoute("room03m") || isMultiWindowQuestAutomatedRoom("room03m") ||
        !isProcedural2AFamilyUri("room03s2") || isProcedural2BFamilyUri("room03s2") ||
        !isProcedural2BFamilyUri("room03b2") || isProcedural2AFamilyUri("room03b2") ||
        isProceduralRoomRoute("assets/gltf/room01s-complete.glb")) {
        return fail("isProceduralRoomRoute / family / isMultiWindowQuestAutomatedRoom classification drifted");
    }
    return true;
}

bool checkNamedRoom01sVariants() {
    for (const char* name : {"room01s1", "room01s2", "room01s3"}) {
        const std::string roomArg = std::string("--room=") + name;
        // A named recipe remains reproducible despite conflicting loose flags.
        const auto o = parse({"mdojoxr", roomArg.c_str(), "--room01s-content=reference",
                              "--graphics-detail=low", "--scene-theme=winter"});
        const bool preserved = std::string_view(name) == "room01s1";
        const bool prototype3 = std::string_view(name) == "room01s3";
        const auto content = preserved ? mdojo::Room01sContent::Lean8 : mdojo::Room01sContent::Lean;
        if (o.roomAsset != "assets/gltf/room01s-complete.glb" ||
            o.room01sContent != content || o.room01sGeometry != mdojo::Room01sGeometry::Imported ||
            o.room01sRenderRecipe != mdojo::Room01sRenderRecipe::Direct2 ||
            o.graphicsProfile != "mobile" || o.graphicsDetail != "high" ||
            o.sceneTheme != mdojo::SceneTheme::Off ||
            o.questEyeResolution != mdojo::QuestEyeResolution::Quest3Panel ||
            o.questEyeRenderScale != 1.0f || o.sceneRenderScale != 1.0f ||
            o.questFoveation != mdojo::QuestFoveationMode::Off || !o.directDitherEnabled ||
            o.room01sPrototype3 != prototype3) {
            return fail("named Room01s recipe did not pin its content/panel/direct2 configuration");
        }
        mdojo::QuestRoom room;
        if (!mdojo::parseQuestRoom(name, room) ||
            room != (preserved ? mdojo::QuestRoom::Room01s1
                : prototype3 ? mdojo::QuestRoom::Room01s3 : mdojo::QuestRoom::Room01s2))
            return fail("Quest named room parsing diverged from CLI");
        mdojo::AppOptions quest;
        mdojo::applyQuestRoomSelection(quest, room, "assets/gltf/room01-complete.glb",
                                      "assets/gltf/room01s-complete.glb");
        mdojo::applyRoom01sVariant(quest, name);
        if (quest.roomAsset != o.roomAsset || quest.room01sContent != content ||
            quest.room01sPrototype3 != prototype3)
            return fail("Quest named room path/content diverged from CLI");
        const auto extent = mdojo::resolveQuestFixedEyeExtent(
            o.questEyeResolution, o.questEyeRenderScale, o.sceneRenderScale);
        if (!extent || extent->width != 2064 || extent->height != 2208)
            return fail("named room lost full Quest3 panel extent");
        const auto renderer = mdojo::resolveRendererQuality(mdojo::resolveGraphicsQuality(
            mdojo::GraphicsProfile::Mobile, mdojo::GraphicsDetail::High,
            mdojo::kDefaultMobileGlowMode, o.room01sRenderRecipe));
        if (renderer.presentationPath != mgfx::PresentationPath::DirectForward ||
            renderer.directForwardSamples != 2)
            return fail("named room lost direct-forward 2x MSAA request");
        mdojo::Room01sVisualStamp stamp;
        stamp.deviceGeneration = stamp.renderer = 1;
        auto& recipe = stamp.recipe;
        recipe.content = content;
        recipe.contentRevision = preserved ? mdojo::kRoom01sLean8ContentRevision : mdojo::kRoom01sLeanContentRevision;
        recipe.floorUnlit = true;
        recipe.targetGlowRevision = mdojo::kRoom01sCompactTargetGlowRevision;
        recipe.saberGlowRevision = mdojo::kRoom01sCompactSaberGlowRevision;
        recipe.bladeRadialSegments = recipe.sphereMeridians = 3;
        recipe.sphereParallels = 2;
        if (!stamp.valid()) return fail("named palette visual identity rejected");
        recipe.contentRevision = preserved ? 9 : 8;
        if (stamp.valid()) return fail("named palettes may not share a content revision");
    }
    const auto original = parse({"mdojoxr", "--room=room01s1", "--room=room01"});
    if (original.room01sContent != mdojo::Room01sContent::Reference ||
        original.room01sRenderRecipe != mdojo::Room01sRenderRecipe::Auto)
        return fail("superseded named selection leaked into original Room01");
    const auto cancelled = parse({"mdojoxr", "--room=room01s3", "--room=room01s2"});
    if (cancelled.room01sPrototype3 || cancelled.room01sContent != mdojo::Room01sContent::Lean)
        return fail("prototype experiments leaked into room01s2");
    if (parse({"mdojoxr", "--room=room01s3", "--room=room01"}).room01sPrototype3)
        return fail("prototype experiments leaked into original Room01");
    return true;
}

bool checkRuntimeFlags() {
    const auto o = parse({"mdojoxr", "--xr", "--no-record", "--max-frames=9",
                          "--session-dir=/tmp/sessions", "--basic-game", "--mock-guard-drill",
                          "--mock-controller-dropout", "--mock-headset-dropout",
                          "--resize-smoke=4", "--no-vsync", "--help"});
    if (!o.enableXR) return fail("--xr did not enable XR");
    if (!o.basicGame) return fail("--basic-game did not enable basic game mode");
    if (!o.mockGuardDrill) return fail("--mock-guard-drill did not enable the profile");
    if (!o.mockControllerDropout) {
        return fail("--mock-controller-dropout did not enable fault injection");
    }
    if (!o.mockHeadsetDropout) {
        return fail("--mock-headset-dropout did not enable fault injection");
    }
    if (o.recordingPolicy != mdojo::RecordingPolicy::Disabled) {
        return fail("--no-record did not disable recording");
    }
    if (o.maxFrames != 9) return fail("--max-frames parse mismatch");
    if (o.resizeSmokeFrame != 4) return fail("--resize-smoke parse mismatch");
    if (o.sessionDir != "/tmp/sessions") return fail("--session-dir parse mismatch");
    if (!o.noVsync) return fail("--no-vsync parse mismatch");
    if (!o.showHelp) return fail("--help parse mismatch");
    return true;
}

bool checkExplicitScreenshotPath() {
    const auto o = parse({"mdojoxr", "--screenshot=8", "--screenshot-path=artifacts/frame.ppm"});
    if (o.screenshotFrame != 8 || o.screenshotPath != "artifacts/frame.ppm" ||
        !o.screenshotPathExplicit) {
        return fail("explicit screenshot path did not retain caller-path intent");
    }
    return true;
}

bool checkAmbientProbeFlag() {
    if (parse({"mdojoxr", "--ambient-probe=zero"}).ambientProbe !=
        mdojo::AmbientProbe::Zero) {
        return fail("--ambient-probe=zero parse mismatch");
    }
    if (parse({"mdojoxr", "--ambient-probe=sky"}).ambientProbe !=
        mdojo::AmbientProbe::AnalyticalSky) {
        return fail("--ambient-probe=sky parse mismatch");
    }
    if (parse({"mdojoxr", "--ambient-probe=env"}).ambientProbe !=
        mdojo::AmbientProbe::EnvironmentIrradiance) {
        return fail("--ambient-probe=env parse mismatch");
    }
    if (parse({"mdojoxr", "--ambient-probe=room"}).ambientProbe !=
        mdojo::AmbientProbe::RoomReflection) {
        return fail("--ambient-probe=room parse mismatch");
    }
    if (parse({"mdojoxr", "--ambient-probe=bad"}).ambientProbe !=
        mdojo::AmbientProbe::Stable) {
        return fail("invalid ambient probe did not fail closed");
    }
    if (mdojo::resolveAmbientProbe(
            mdojo::AmbientProbe::AnalyticalSky,
            mdojo::resolveGraphicsQuality(
                mdojo::GraphicsProfile::Desktop, mdojo::GraphicsDetail::High)) !=
            mdojo::AmbientProbe::AnalyticalSky ||
        mdojo::resolveAmbientProbe(
            mdojo::AmbientProbe::EnvironmentIrradiance,
            mdojo::resolveGraphicsQuality(
                mdojo::GraphicsProfile::Desktop, mdojo::GraphicsDetail::Low)) !=
            mdojo::AmbientProbe::Stable) {
        return fail("ambient probe quality admission drifted");
    }
    return true;
}

bool checkAmbientProbePreflightPolicy() {
    mdojo::AppOptions options = parse({"mdojoxr", "--preflight-ambient-probe",
                                       "--ambient-probe=sky", "--quality=high"});
    if (options.preflightCommand != mdojo::PreflightCommand::AmbientProbe) {
        return fail("ambient probe preflight parse mismatch");
    }
    if (mdojo::runAmbientProbePreflightCommand(options) != 0) {
        return fail("valid High ambient probe request was rejected");
    }

    options.quality = "standard";
    if (mdojo::runAmbientProbePreflightCommand(options) == 0) {
        return fail("non-High ambient probe request was accepted");
    }
    options.quality = "high";
    options.ambientProbe = mdojo::AmbientProbe::Stable;
    if (mdojo::runAmbientProbePreflightCommand(options) == 0) {
        return fail("stable ambient path was accepted as a diagnostic probe");
    }
    return true;
}

bool checkAmbientProbePreflightReceipt() {
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() / "mdojo_ambient_probe_preflight_contract";
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root, ec);
    if (ec) return fail("could not create ambient preflight receipt fixture");

    const fs::path acceptedPath = root / "nested" / "accepted.json";
    const std::string acceptedArg = "--preflight-ambient-report=" + acceptedPath.string();
    mdojo::AppOptions accepted = parse({"mdojoxr", acceptedArg.c_str(),
                                        "--ambient-probe=zero", "--quality=high"});
    if (accepted.preflightCommand != mdojo::PreflightCommand::AmbientProbe ||
        accepted.ambientProbePreflightReportPath != acceptedPath.string()) {
        return fail("ambient preflight report did not select its command/path");
    }
    if (mdojo::runAmbientProbePreflightCommand(accepted) != 0) {
        return fail("accepted ambient preflight request failed");
    }
    std::ifstream acceptedFile(acceptedPath);
    const std::string acceptedJson((std::istreambuf_iterator<char>(acceptedFile)), {});
    acceptedFile.close(); // Retire the reader before replacement/cleanup, including FUSE hosts.
    if (acceptedJson.find("\"schema\": \"mdojoxr.ambientProbePreflight.v1\"") ==
            std::string::npos ||
        acceptedJson.find("\"requestedProbe\": \"zero\"") == std::string::npos ||
        acceptedJson.find("\"admitted\": true") == std::string::npos ||
        acceptedJson.find("\"runtimeEvidenceRequired\": true") == std::string::npos) {
        return fail("accepted ambient preflight receipt omitted required truth");
    }

    // Reuse the same target for a rejected request: the receipt must replace
    // the earlier complete one rather than retaining an admitted claim.
    accepted.quality = "standard";
    if (mdojo::runAmbientProbePreflightCommand(accepted) != 2) {
        return fail("rejected ambient preflight request did not preserve policy exit");
    }
    std::ifstream replacementFile(acceptedPath);
    const std::string replacementJson((std::istreambuf_iterator<char>(replacementFile)), {});
    replacementFile.close();
    if (replacementJson.find("\"admitted\": false") == std::string::npos ||
        replacementJson.find("\"reason\": \"desktop-high-required\"") == std::string::npos) {
        return fail("ambient preflight receipt did not replace the prior admitted state");
    }

    const fs::path rejectedPath = root / "rejected.json";
    accepted.ambientProbePreflightReportPath = rejectedPath.string();
    if (mdojo::runAmbientProbePreflightCommand(accepted) != 2) {
        return fail("rejected ambient preflight request did not preserve policy exit");
    }
    std::ifstream rejectedFile(rejectedPath);
    const std::string rejectedJson((std::istreambuf_iterator<char>(rejectedFile)), {});
    rejectedFile.close();
    if (rejectedJson.find("\"admitted\": false") == std::string::npos ||
        rejectedJson.find("\"reason\": \"desktop-high-required\"") == std::string::npos) {
        return fail("rejected ambient preflight receipt overclaimed admission");
    }

    const auto empty = parse({"mdojoxr", "--preflight-ambient-report="});
    if (empty.preflightCommand != mdojo::PreflightCommand::None ||
        !empty.ambientProbePreflightReportPath.empty()) {
        return fail("empty ambient preflight report path should be ignored");
    }
    fs::remove_all(root, ec);
    return true;
}

bool checkRecordingPolicies() {
    const auto required = parse({"mdojoxr", "--recording=required"});
    if (required.recordingPolicy != mdojo::RecordingPolicy::Required) {
        return fail("--recording=required did not select required capture");
    }
    const auto aliases = parse({"mdojoxr", "--recording=required", "--record", "--no-record"});
    if (aliases.recordingPolicy != mdojo::RecordingPolicy::Disabled) {
        return fail("recording aliases did not preserve left-to-right policy");
    }
    const auto invalid = parse({"mdojoxr", "--recording=required", "--recording=maybe"});
    if (invalid.recordingPolicy != mdojo::RecordingPolicy::Required) {
        return fail("invalid recording policy replaced a valid policy");
    }
    return true;
}

bool checkPreflightFlag() {
    const auto o = parse({"mdojoxr", "--preflight-assets"});
    if (o.preflightCommand != mdojo::PreflightCommand::Assets) {
        return fail("--preflight-assets parse mismatch");
    }
    if (o.roomAsset != "assets/gltf/room01-complete.glb") return fail("preflight room default mismatch");
    if (o.saberAsset != "assets/gltf/obi_wans_light_saber.glb") {
        return fail("preflight saber default mismatch");
    }
    return true;
}

bool checkPreflightReportFlag() {
    const auto o = parse({"mdojoxr", "--preflight-report=/tmp/dojo-assets.json"});
    if (o.preflightCommand != mdojo::PreflightCommand::Assets) {
        return fail("--preflight-report did not enable preflight mode");
    }
    if (o.preflightReportPath != "/tmp/dojo-assets.json") {
        return fail("--preflight-report path parse mismatch");
    }
    const auto empty = parse({"mdojoxr", "--preflight-report="});
    if (empty.preflightCommand != mdojo::PreflightCommand::None ||
        !empty.preflightReportPath.empty()) {
        return fail("empty --preflight-report path should be ignored");
    }
    return true;
}

bool checkPreflightCommandPrecedence() {
    const auto ambientLast = parse({"mdojoxr", "--preflight-assets",
                                    "--preflight-ambient-probe"});
    if (ambientLast.preflightCommand != mdojo::PreflightCommand::AmbientProbe) {
        return fail("last ambient preflight flag did not own startup dispatch");
    }
    const auto assetLast = parse({"mdojoxr", "--preflight-ambient-probe",
                                  "--preflight-report=/tmp/assets.json"});
    if (assetLast.preflightCommand != mdojo::PreflightCommand::Assets) {
        return fail("last asset preflight flag did not own startup dispatch");
    }
    return true;
}

bool checkMetaImmortalFlags() {
    const auto o = parse({"mdojoxr", "--metaimmortal", "--level=survival"});
    if (!o.metaImmortal) return fail("--metaimmortal did not enable the combat campaign");
    if (o.level != "survival") return fail("--level did not parse the start stage");
    if (o.basicGame) return fail("--metaimmortal should not imply basic game");

    const auto lvl2 = parse({"mdojoxr", "--metaimmortal", "--level=2"});
    if (lvl2.level != "2") return fail("--level=2 parse mismatch");
    return true;
}

bool checkWellnessFlag() {
    const auto o = parse({"mdojoxr", "--wellness"});
    if (!o.wellness) return fail("--wellness did not enable the flow-guide mode");
    if (o.basicGame) return fail("--wellness should not imply basic game");
    if (o.metaImmortal) return fail("--wellness should not imply MeTaImmOrTaL");
    return true;
}

bool checkReplayFlagDisablesRecordingByDefault() {
    const auto o = parse({"mdojoxr", "--replay=/tmp/session.mdojoxr"});
    if (o.replayPath != "/tmp/session.mdojoxr") return fail("--replay path parse mismatch");
    if (o.recordingPolicy != mdojo::RecordingPolicy::Disabled) {
        return fail("--replay should disable recording by default");
    }
    if (o.replayOnce) return fail("--replay should loop by default");
    return true;
}

bool checkReplayIsSourceExclusive() {
    const auto o = parse({"mdojoxr", "--replay=/tmp/session.mdojoxr",
                          "--replay-once", "--record", "--xr", "--basic-game", "--mock-guard-drill",
                          "--mock-controller-dropout", "--mock-headset-dropout"});
    if (o.recordingPolicy != mdojo::RecordingPolicy::Disabled) {
        return fail("--record should not override replay read-only mode");
    }
    if (o.enableXR) return fail("--xr should not override replay source mode");
    if (o.basicGame) return fail("--basic-game should not override replay source mode");
    if (o.mockGuardDrill) return fail("--mock-guard-drill should not override replay source mode");
    if (o.mockControllerDropout) {
        return fail("mock controller dropout should not override replay source mode");
    }
    if (o.mockHeadsetDropout) {
        return fail("mock headset dropout should not override replay source mode");
    }
    if (!o.replayOnce) return fail("--replay-once flag was not preserved");
    return true;
}

bool checkScenarioPrecedenceForMockFaultInjection() {
    const auto presetAfterFault = parse({"mdojoxr", "--mock-controller-dropout",
                                         "--mock-headset-dropout", "--scenario=preview"});
    if (presetAfterFault.mockControllerDropout || presetAfterFault.mockHeadsetDropout) {
        return fail("scenario preset did not clear earlier mock fault injection");
    }
    const auto faultAfterPreset = parse({"mdojoxr", "--scenario=preview",
                                         "--mock-controller-dropout", "--mock-headset-dropout"});
    if (!faultAfterPreset.mockControllerDropout || !faultAfterPreset.mockHeadsetDropout) {
        return fail("explicit mock fault injection did not override scenario preset");
    }
    return true;
}

bool checkInvalidCountsFailClosed() {
    const auto o = parse({"mdojoxr", "--max-frames=9", "--max-frames=-1",
                          "--screenshot=12", "--screenshot=not-a-number",
                          "--resize-smoke=3", "--resize-smoke=-1",
                          "--stars=7", "--stars=999999999999999999999",
                          "--nebula=3", "--nebula=-2"});
    if (o.maxFrames != 9) return fail("invalid max-frames value replaced a valid count");
    if (o.screenshotFrame != 12) return fail("invalid screenshot value replaced a valid count");
    if (o.resizeSmokeFrame != 3) return fail("invalid resize-smoke value replaced a valid count");
    if (o.starCount != 7 || !o.visualStars) {
        return fail("invalid stars value replaced a valid visual setting");
    }
    if (o.nebulaCount != 3 || !o.visualNebula) {
        return fail("invalid nebula value replaced a valid visual setting");
    }

    const auto defaults = parse({"mdojoxr", "--stars=-1", "--nebula=oops"});
    if (defaults.starCount != 1500 || !defaults.visualStars ||
        defaults.nebulaCount != 5 || !defaults.visualNebula) {
        return fail("invalid visual count did not preserve defaults");
    }
    return true;
}

bool checkDesktopQualityPolicy() {
    const auto defaults = mdojo::resolveDesktopQuality("");
    if (defaults.explicitRequest || defaults.requested != "default" ||
        defaults.effective != "high" ||
        defaults.graphics.detail != mdojo::GraphicsDetail::High) {
        return fail("default desktop quality must resolve to High");
    }
    const auto ultra = mdojo::resolveDesktopQuality("ultra");
    if (!ultra.explicitRequest || !ultra.downgraded || ultra.invalid ||
        ultra.requested != "ultra" || ultra.effective != "high") {
        return fail("ultra should resolve to the supported High tier");
    }

    for (const char* tier : {"basic", "mobile", "standard", "high"}) {
        const auto selection = mdojo::resolveDesktopQuality(tier);
        if (!selection.explicitRequest || selection.downgraded || selection.invalid ||
            selection.effective != tier) {
            return fail("supported desktop tier was unexpectedly changed");
        }
    }

    const auto invalid = mdojo::resolveDesktopQuality("experimental");
    if (!invalid.explicitRequest || invalid.downgraded || !invalid.invalid ||
        invalid.requested != "invalid" || invalid.effective != "high") {
        return fail("invalid quality provenance should record the stable fallback safely");
    }

    // Partial public settings inherit High; Low must be explicitly requested.
    const auto mobile = mdojo::resolveDesktopQuality(
        parse({"mdojoxr", "--graphics-profile=mobile"}));
    if (mobile.graphics.profile != mdojo::GraphicsProfile::Mobile ||
        mobile.graphics.detail != mdojo::GraphicsDetail::High) {
        return fail("profile-only selection must inherit High detail");
    }
    const auto glow = mdojo::resolveRendererQuality(mobile.graphics);
    if (!glow.bloomEnabled || !glow.translucentEnabled ||
        glow.bloomMipCount != 3 || glow.shadowMapSize != 1024 ||
        glow.refractionEnabled || glow.atmosphereIBLEnabled) {
        return fail("Mobile High must own bounded glow without desktop optical resources");
    }
    const auto low = mdojo::resolveDesktopQuality(
        parse({"mdojoxr", "--graphics-profile=mobile", "--graphics-detail=low"}));
    const auto debugRenderer = mdojo::resolveRendererQuality(low.graphics);
    if (low.graphics.detail != mdojo::GraphicsDetail::Low ||
        debugRenderer.bloomEnabled || debugRenderer.translucentEnabled) {
        return fail("explicit Mobile Low must retain its lightweight debug path");
    }
    return true;
}

bool checkEffectiveSessionSummary() {
    char out[256] = {};
    const auto check = [&](mdojo::EffectiveSessionSummaryInput input,
                           const char* expected) {
        if (!mdojo::formatEffectiveSessionSummary(input, out, sizeof(out))) {
            return fail("effective session summary did not fit its fixed buffer");
        }
        if (std::string(out) != expected) return fail("effective session summary mismatch");
        return true;
    };

    if (!check({}, "[mdojoxr] session: source=mock-saber mode=basic recording=best-effort/disabled "
                   "objective=none source-time=unbounded quality=default->high "
                   "scene-room=unknown scene-saber=unknown")) return false;
    if (!check({
            .source = "replay",
            .mode = mdojo::EffectiveSessionMode::Basic,
            .recording = mdojo::EffectiveRecordingState::Disabled,
            .sessionSeconds = 90,
        }, "[mdojoxr] session: source=replay mode=basic recording=best-effort/disabled "
           "objective=none source-time=limit=90s quality=default->high "
           "scene-room=unknown scene-saber=unknown")) return false;
    if (!check({
            .source = "desktop",
            .mode = mdojo::EffectiveSessionMode::Basic,
            .recording = mdojo::EffectiveRecordingState::Active,
            .objective = "score",
            .objectiveGoal = 12,
        }, "[mdojoxr] session: source=desktop mode=basic recording=best-effort/active "
           "objective=score=12 source-time=unbounded quality=default->high "
           "scene-room=unknown scene-saber=unknown")) return false;
    if (!check({
            .source = "live-xr-primary/mock-guard-fallback",
            .mode = mdojo::EffectiveSessionMode::Wellness,
            .recording = mdojo::EffectiveRecordingState::Unavailable,
            .objective = "cycles",
            .objectiveGoal = 3,
        }, "[mdojoxr] session: source=live-xr-primary/mock-guard-fallback "
           "mode=wellness recording=best-effort/unavailable objective=cycles=3 "
           "source-time=unbounded quality=default->high "
           "scene-room=unknown scene-saber=unknown")) return false;
    if (!check({
            .source = "mock-guard",
            .mode = mdojo::EffectiveSessionMode::MetaImmortal,
            .recording = mdojo::EffectiveRecordingState::Active,
            .level = "survival",
        }, "[mdojoxr] session: source=mock-guard mode=campaign(level=survival) "
           "recording=best-effort/active objective=none source-time=unbounded "
           "quality=default->high scene-room=unknown scene-saber=unknown")) return false;
    if (!check({
            .requestedDesktopQuality = "ultra",
            .effectiveDesktopQuality = "standard",
        }, "[mdojoxr] session: source=mock-saber mode=basic recording=best-effort/disabled "
           "objective=none source-time=unbounded quality=ultra->standard "
           "scene-room=unknown scene-saber=unknown")) return false;
    if (!check({
            .requestedDesktopQuality = "invalid",
            .effectiveDesktopQuality = "standard",
        }, "[mdojoxr] session: source=mock-saber mode=basic recording=best-effort/disabled "
           "objective=none source-time=unbounded quality=invalid->standard "
           "scene-room=unknown scene-saber=unknown")) return false;
    return true;
}

}  // namespace

int main() {
    for (auto detail : {mdojo::GraphicsDetail::Low, mdojo::GraphicsDetail::High}) {
        const auto quality = mdojo::resolveRendererQuality(
            mdojo::resolveGraphicsQuality(mdojo::GraphicsProfile::Mobile, detail));
        if (quality.antialiasingFXAA != (detail == mdojo::GraphicsDetail::High) || quality.antialiasingTAA) {
            fail("Mobile High needs spatial AA; Low must omit AA; neither needs temporal history");
            return 1;
        }
    }
    if (parse({"mdojoxr"}).saberContactMode != mdojo::SaberContactMode::MinimalForgiveness ||
        parse({"mdojoxr", "--strict-blade-contact"}).saberContactMode != mdojo::SaberContactMode::BladeOnly ||
        parse({"mdojoxr", "--strict-blade-contact", "--minimal-blade-contact"}).saberContactMode !=
            mdojo::SaberContactMode::MinimalForgiveness) {
        fail("contact policy defaults/last-option precedence mismatch");
        return 1;
    }
    if (parse({"mdojoxr"}).gfxProfile != mdojo::GfxProfileMode::Off ||
        parse({"mdojoxr", "--gfx-profile=bad"}).gfxProfile != mdojo::GfxProfileMode::Off ||
        parse({"mdojoxr", "--gfx-profile=room01", "--gfx-profile=bad"}).gfxProfile !=
            mdojo::GfxProfileMode::Room01 ||
        parse({"mdojoxr", "--gfx-profile=room01", "--gfx-profile=off"}).gfxProfile !=
            mdojo::GfxProfileMode::Off ||
        parse({"mdojoxr", "--gfx-profile-report=result.json"}).gfxProfile !=
            mdojo::GfxProfileMode::Off ||
        parse({"mdojoxr", "--gfx-profile-report=result.json"}).gfxProfileReportPath != "result.json") {
        fail("graphics profiling opt-in/override/destination contract failed"); return 1;
    }
    if (parse({"mdojoxr"}).desktopSequence != mdojo::DesktopSequenceMode::Off ||
        parse({"mdojoxr", "--desktop-sequence=bad"}).desktopSequence !=
            mdojo::DesktopSequenceMode::Off ||
        parse({"mdojoxr", "--desktop-sequence=basic-demo", "--desktop-sequence=bad"}).desktopSequence !=
            mdojo::DesktopSequenceMode::BasicDemo ||
        parse({"mdojoxr", "--desktop-sequence=basic-demo", "--desktop-sequence=off"}).desktopSequence !=
            mdojo::DesktopSequenceMode::Off) {
        fail("desktop sequence opt-in/override/invalid-token contract failed");
        return 1;
    }
    {
        const auto demo = parse({"mdojoxr", "--scenario=demo"});
        if (!demo.basicGame ||
            demo.desktopSequence != mdojo::DesktopSequenceMode::BasicDemo ||
            demo.maxFrames != 900) {
            fail("--scenario=demo did not configure basicGame + basic-demo sequence + 900 frames");
            return 1;
        }
    }
    {
        const auto benchmark = parse({"mdojoxr", "--desktop-sequence=benchmark", "--session-dir=isolated"});
        if (!benchmark.basicGame || benchmark.desktopSequence != mdojo::DesktopSequenceMode::Benchmark ||
            benchmark.recordingPolicy != mdojo::RecordingPolicy::Disabled) {
            fail("benchmark must select synthetic Basic and disable recording"); return 1;
        }
        for (const char* conflict : {"--xr", "--replay=recording.mdojoxr", "--session-dir=sessions"}) {
            bool rejected = false;
            try { (void)parse({"mdojoxr", "--desktop-sequence=benchmark", "--session-dir=isolated", conflict}); }
            catch (const std::exception&) { rejected = true; }
            if (!rejected) { fail("benchmark accepted conflicting source/storage"); return 1; }
        }
    }
    if (!checkDiagnosticHeadViews()) return 1;
    if (!checkDefaults()) return 1;
    if (!checkAssetDirDerivesDefaults()) return 1;
    if (!checkExplicitAssetOverrides()) return 1;
    if (!checkNamedRoom01sVariants()) return 1;
    if (!checkRoom02sVariant() || !checkRoom02s2Variant()) return 1;
    if (!checkProcedural2ASuccessorAnd2BVariants()) return 1;
    if (!checkRuntimeFlags()) return 1;
    if (!checkExplicitScreenshotPath()) return 1;
    if (!checkAmbientProbeFlag()) return 1;
    if (!checkAmbientProbePreflightPolicy()) return 1;
    if (!checkAmbientProbePreflightReceipt()) return 1;
    if (!checkRecordingPolicies()) return 1;
    if (!checkMetaImmortalFlags()) return 1;
    if (!checkWellnessFlag()) return 1;
    if (!checkPreflightFlag()) return 1;
    if (!checkPreflightReportFlag()) return 1;
    if (!checkPreflightCommandPrecedence()) return 1;
    if (!checkReplayFlagDisablesRecordingByDefault()) return 1;
    if (!checkReplayIsSourceExclusive()) return 1;
    if (!checkScenarioPrecedenceForMockFaultInjection()) return 1;
    if (!checkInvalidCountsFailClosed()) return 1;
    if (!checkDesktopQualityPolicy()) return 1;
    if (!checkEffectiveSessionSummary()) return 1;

    if (parse({"mdojoxr"}).questFoveation != mdojo::QuestFoveationMode::Off ||
        parse({"mdojoxr"}).questDisplayRefreshHz != 0.0f ||
        parse({"mdojoxr", "--xr-foveation=medium"}).questFoveation != mdojo::QuestFoveationMode::Medium ||
        parse({"mdojoxr", "--xr-foveation=high"}).questFoveation != mdojo::QuestFoveationMode::High ||
        parse({"mdojoxr", "--xr-foveation=dynamic"}).questFoveation != mdojo::QuestFoveationMode::Dynamic ||
        parse({"mdojoxr", "--xr-refresh-hz=72"}).questDisplayRefreshHz != 72.0f ||
        parse({"mdojoxr", "--xr-refresh-hz=80"}).questDisplayRefreshHz != 80.0f ||
        parse({"mdojoxr", "--xr-refresh-hz=90"}).questDisplayRefreshHz != 90.0f ||
        parse({"mdojoxr", "--xr-refresh-hz=120"}).questDisplayRefreshHz != 120.0f ||
        parse({"mdojoxr", "--xr-refresh-hz=default"}).questDisplayRefreshHz != 0.0f) {
        fail("Quest foveation / refresh CLI flag contract failed");
        return 1;
    }
    for (const char* badFlag : {"--xr-foveation=ultra", "--xr-refresh-hz=60", "--xr-refresh-hz=144"}) {
        bool rejected = false;
        try { (void)parse({"mdojoxr", badFlag}); }
        catch (const std::exception&) { rejected = true; }
        if (!rejected) { fail("invalid foveation/refresh flag must be rejected"); return 1; }
    }
    std::printf("app options contract ok\n");
    return 0;
}

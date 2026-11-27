// Room03m URI, policy, recipe and evidence contract. No native owner is created.
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/SceneAssetSelection.h"
#include "app/SceneWorkloadIdentityJson.h"
#include "render/WorldRenderContract.h"
#include "render/procedural2A/Room03mRecipes.h"

namespace {
constexpr auto defaultPreparation = mdojo::prepareRoom03mRecipe("room03m");
static_assert(defaultPreparation.canonicalUri == mdojo::kRoom03mUri &&
              defaultPreparation.recipe.rain.cycleMultiplier == 1 &&
              defaultPreparation.recipe.rain.glyphMotion ==
                  mgfx::proc2a::CodeRainGlyphMotion::FixedCells &&
              defaultPreparation.recipe.rain.columnFlow ==
                  mgfx::proc2a::CodeRainColumnFlow::Uniform &&
              !defaultPreparation.recipe.readablePanelUvs &&
              !defaultPreparation.recipe.panelSize);
constexpr auto studyPreparation = mdojo::prepareRoom03mRecipe(mdojo::kRoom03mPanelStudyUri);
static_assert(studyPreparation.canonicalUri == mdojo::kRoom03mPanelStudyUri &&
              studyPreparation.recipe.panelSize.has_value() &&
              studyPreparation.recipe.panelSize->width == 2.0f &&
              studyPreparation.recipe.panelSize->height == 1.5f &&
              studyPreparation.recipe.rain.columns == 24 &&
              studyPreparation.recipe.rain.rows == 18 &&
              studyPreparation.recipe.rain.cellPixels == 8 &&
              studyPreparation.recipe.rain.frameCount == 24 &&
              studyPreparation.recipe.rain.framesPerSecond == 12 &&
              studyPreparation.recipe.rain.density == .65f &&
              studyPreparation.recipe.rain.cycleMultiplier == 1 &&
              studyPreparation.recipe.rain.glyphMotion == mgfx::proc2a::CodeRainGlyphMotion::FollowStream &&
              studyPreparation.recipe.rain.columnFlow == mgfx::proc2a::CodeRainColumnFlow::Uniform &&
              !studyPreparation.recipe.readablePanelUvs &&
              studyPreparation.recipe.floorY == mdojo::kDojoDeckY);
constexpr auto readablePreparation = mdojo::prepareRoom03mRecipe(mdojo::kRoom03mPanelStudyReadableUri);
static_assert(readablePreparation.canonicalUri == mdojo::kRoom03mPanelStudyReadableUri &&
              readablePreparation.recipe.readablePanelUvs && readablePreparation.recipe.panelSize &&
              readablePreparation.recipe.panelSize->width == 2.0f &&
              readablePreparation.recipe.panelSize->height == 1.5f &&
              readablePreparation.recipe.rain.columns == 24 && readablePreparation.recipe.rain.rows == 18 &&
              readablePreparation.recipe.rain.cellPixels == 8 && readablePreparation.recipe.rain.frameCount == 24 &&
              readablePreparation.recipe.rain.framesPerSecond == 12 && readablePreparation.recipe.rain.density == .65f &&
              readablePreparation.recipe.rain.cycleMultiplier == 1 &&
              readablePreparation.recipe.rain.glyphMotion == mgfx::proc2a::CodeRainGlyphMotion::FollowStream &&
              readablePreparation.recipe.rain.columnFlow == mgfx::proc2a::CodeRainColumnFlow::Uniform &&
              readablePreparation.recipe.floorY == mdojo::kDojoDeckY);
constexpr auto streamPreparation = mdojo::prepareRoom03mRecipe(mdojo::kRoom03mStreamUris[1]);
static_assert(streamPreparation.canonicalUri == mdojo::kRoom03mStreamUris[1] &&
              streamPreparation.recipe.rain.cycleMultiplier == 2 &&
              streamPreparation.recipe.rain.glyphMotion ==
                  mgfx::proc2a::CodeRainGlyphMotion::FollowStream &&
              streamPreparation.recipe.floorY == mdojo::kDojoDeckY);
constexpr auto counterflowPreparation = mdojo::prepareRoom03mRecipe(mdojo::kRoom03mCounterflowUris[1]);
static_assert(counterflowPreparation.canonicalUri == mdojo::kRoom03mCounterflowUris[1] &&
              counterflowPreparation.recipe.rain.cycleMultiplier == 1 &&
              counterflowPreparation.recipe.rain.glyphMotion == mgfx::proc2a::CodeRainGlyphMotion::FollowStream &&
              counterflowPreparation.recipe.rain.columnFlow == mgfx::proc2a::CodeRainColumnFlow::Seeded);
static_assert(!mdojo::lookupRoom03mSelection("room03m?cadence=2"));

int checks = 0;
int failures = 0;

void expect(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

void checkFrameSelection() {
    using mgfx::proc2a::codeRainFrame;
    using mdojo::room03mCodeFrame;
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    // Binary-exact quarter-second boundaries independently establish the
    // intended floor and wrap, including the immediately adjacent values.
    struct Case { double seconds; double fps; std::size_t count; std::size_t expected; };
    const Case cases[] = {
        {0, 4, 4, 0}, {std::nextafter(.25, 0.), 4, 4, 0}, {.25, 4, 4, 1},
        {std::nextafter(.25, inf), 4, 4, 1},
        {std::nextafter(1., 0.), 4, 4, 3}, {1., 4, 4, 0},
        {std::nextafter(1., inf), 4, 4, 0}, {2.75, 4, 4, 3},
        {-1, 12, 24, 0}, {nan, 12, 24, 0}, {inf, 12, 24, 0},
        {1, 0, 24, 0}, {1, -1, 24, 0}, {1, inf, 24, 0},
        {1, nan, 24, 0}, {1, 12, 0, 0}, {1, 12, 1, 0},
    };
    for (const auto& c : cases) {
        expect(codeRainFrame(c.seconds, c.fps, c.count) == c.expected &&
               room03mCodeFrame(c.seconds, c.fps, c.count) == c.expected,
               "generator and Room03m must agree on known frame boundaries and invalid inputs");
    }
    // Exercise the actual study and nonintegral rates as well as large finite
    // operands: neither function may overflow or diverge from the other.
    const double times[] = {0., std::nextafter(1. / 12., 0.), 1. / 12.,
        std::nextafter(2., 0.), 2., std::nextafter(2., inf), 12345.678,
        1099511627776., std::numeric_limits<double>::max()};
    const double rates[] = {12., .125, 11.5, 120., std::numeric_limits<double>::max()};
    for (const auto time : times) for (const auto rate : rates) {
        for (const std::size_t count : {std::size_t{2}, std::size_t{24}, std::size_t{64}}) {
            const auto generated = codeRainFrame(time, rate, count);
            expect(generated < count && generated == room03mCodeFrame(time, rate, count),
                   "generator and Room03m diverged for bounded or large finite time");
        }
    }
}
template<class F> bool rejects(F&& action) {
    try { action(); } catch (const std::invalid_argument&) { return true; }
    return false;
}

mdojo::Room03mFacts validFacts(std::string_view uri) {
    mdojo::Room03mFacts f;
    f.uri = uri;
    f.recipeSha256 = f.modulesSha256 = f.budgetSha256 = f.layoutSha256 =
        f.outputSha256 = f.animationSha256 = std::string(64, 'a');
    f.textureSha256 = {std::string(64, 'a'), std::string(64, 'b')};
    f.codeFrameCount = 2;
    f.framesPerSecond = 12;
    f.uniqueTriangles = 10; f.expandedTriangles = 8;
    f.instances = 3; f.materials = 3; f.textureBytes = f.transientBytes = f.work = 1;
    f.architectureBatches = 1; f.maxCodeBatches = 1; f.residentCodeBatches = 2;
    f.activeReplayItems = 2; f.replayItemLimit = 2;
    return f;
}

void checkUris() {
    using namespace mdojo;
    const std::array<std::string_view, 10> uris{
        "procedural2a://room03m/digital-dojo-v2",
        "procedural2a://room03m/digital-dojo-v2?cadence=2",
        "procedural2a://room03m/digital-dojo-v2?cadence=3",
        "procedural2a://room03m/digital-dojo-v2?cadence=4",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=2&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=3&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=4&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=alternating",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=seeded",
    };
    expect(resolveRoom03m("room03m") == uris[0] && room03mCycleMultiplier("room03m") == 1 &&
           !room03mGlyphsFollowStream("room03m"),
           "room03m alias lost its original canonical default");
    AppOptions alias;
    applyRoom03mSelection(alias, "room03m");
    validateRoom03mSelection(alias);
    expect(alias.roomAsset == uris[0] && room03mRecipe("room03m").rain.cycleMultiplier == 1,
           "default selection or recipe changed for room03m alias");
    for (std::size_t i = 0; i < uris.size(); ++i) {
        const auto uri = uris[i];
        const auto multiplier = i < 8 ? i % 4 + 1 : 1;
        const bool stream = i >= 4;
        const auto productFlow = i == 8 ? Room03mColumnFlow::Alternating
            : i == 9 ? Room03mColumnFlow::Seeded : Room03mColumnFlow::Uniform;
        const auto generatorFlow = i == 8 ? mgfx::proc2a::CodeRainColumnFlow::Alternating
            : i == 9 ? mgfx::proc2a::CodeRainColumnFlow::Seeded
                     : mgfx::proc2a::CodeRainColumnFlow::Uniform;
        auto input = std::string(uri);
        const auto selection = lookupRoom03mSelection(input);
        const auto prepared = prepareRoom03mRecipe(input);
        input.assign("changed input");
        const auto canonical = i >= 8 ? kRoom03mCounterflowUris[i - 8]
            : stream ? kRoom03mStreamUris[i % 4] : kRoom03mUris[i % 4];
        expect(selection && selection->canonicalUri.data() == canonical.data() &&
               selection->canonicalUri == uri && selection->cycleMultiplier == multiplier &&
               selection->followStream == stream && selection->columnFlow == productFlow &&
               selection->variant == Room03mRecipeVariant::Legacy,
               "selection must retain table-backed facts after input changes");
        expect(prepared.canonicalUri.data() == canonical.data() &&
               prepared.canonicalUri == uri && prepared.recipe.rain.cycleMultiplier == multiplier &&
               prepared.recipe.rain.columnFlow == generatorFlow && !prepared.recipe.panelSize &&
               !prepared.recipe.readablePanelUvs &&
               prepared.recipe.rain.columns == 12 && prepared.recipe.rain.rows == 24 &&
               prepared.recipe.rain.cellPixels == 8 && prepared.recipe.rain.frameCount == 24 &&
               prepared.recipe.rain.framesPerSecond == 12 && prepared.recipe.rain.density == .65f &&
               prepared.recipe.rain.glyphMotion == (stream
                   ? mgfx::proc2a::CodeRainGlyphMotion::FollowStream
                   : mgfx::proc2a::CodeRainGlyphMotion::FixedCells),
               "prepared recipe and canonical provenance must come from one selection");
        expect(resolveRoom03m(uri) == uri && room03mCycleMultiplier(uri) == multiplier,
               "supported cadence URI changed identity or multiplier");
        expect(room03mRecipe(uri).rain.cycleMultiplier == multiplier,
               "cadence selection did not reach the rain recipe");
        expect(room03mGlyphsFollowStream(uri) == stream &&
               room03mRecipe(uri).rain.glyphMotion == (stream
                   ? mgfx::proc2a::CodeRainGlyphMotion::FollowStream
                   : mgfx::proc2a::CodeRainGlyphMotion::FixedCells),
               "glyph motion does not match canonical room selection");

        AppOptions options;
        applyRoom03mSelection(options, uri);
        expect(options.roomAsset == uri && options.graphicsProfile == "mobile" &&
               options.graphicsDetail == "high" && options.room01sRenderRecipe == Room01sRenderRecipe::Direct4 &&
               options.questEyeResolution == QuestEyeResolution::Quest3Panel &&
               options.sceneRenderScale == 1.0f && options.questEyeRenderScale == 1.0f &&
               options.questFoveation == QuestFoveationMode::Off && options.sceneTheme == SceneTheme::Off &&
               options.room01sContent == Room01sContent::Reference &&
               options.room01sGeometry == Room01sGeometry::Imported && options.directDitherEnabled &&
               !options.room01sPrototype3 && !options.animatedDojo &&
               options.visualGlow && !options.visualStars && !options.visualLed,
               "cadence selection changed the fixed room envelope");
        validateRoom03mSelection(options);
        auto conflicting = options;
        conflicting.graphicsDetail = "low";
        expect(rejects([&] { validateRoom03mSelection(conflicting); }),
               "conflicting room quality was accepted");
        conflicting = options; conflicting.questEyeRenderScale = 0.9f;
        expect(rejects([&] { validateRoom03mSelection(conflicting); }),
               "conflicting eye scale was accepted");

        DojoPresentationGenerationConfig config;
        config.roomAssetPath = uri;
        config.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High,
                                                  kDefaultMobileGlowMode, Room01sRenderRecipe::Direct4);
        config.visual.ledBars = false;
        config.visual.starfield = false;
#if MGFX_PROC2A_ANIMATION
        const auto contract = resolveWorldRenderContract(config);
        expect(!contract.sceneProfile.admitLedBars && !contract.sceneProfile.admitStarfield &&
               contract.sceneProfile.localGameplayGlowRequired && contract.engineConfig.enableDirectForward &&
               contract.engineConfig.quality.directForwardSamples == 4,
               "canonical room cadence did not pass CPU world admission");
#else
        bool missingAnimation = false;
        try { (void)resolveWorldRenderContract(config); }
        catch (const std::invalid_argument& error) {
            missingAnimation = std::string_view(error.what()) ==
                "Room03m requires MGFX_PROC2A_ANIMATION=ON";
        }
        expect(missingAnimation, "Room03m did not reject the missing animation capability");
#endif

        auto facts = validFacts(uri);
        expect(room03mFactsValid(facts), "valid cadence native facts rejected");
        SceneWorkloadIdentity identity;
        identity.room = "room03m";
        identity.adoption.emplace();
        identity.adoption->roomAdopted = true;
        identity.adoption->effectiveRoom = "room03m";
        identity.adoption->requestedProceduralUri = std::string(uri);
        identity.adoption->room03m = facts;
        const auto json = sceneWorkloadIdentityJson(identity);
        expect(json.at("recipe").at("uri") == uri &&
               !json.at("recipe").contains("readablePanelUvs") &&
               json.at("adoption").at("requestedProceduralUri") == uri &&
               json.at("adoption").at("procedural2a").at("schema") == "mdojoxr.room03m.generation.v1",
               "serialized room identity lost cadence or changed schema");
        identity.adoption->room03m->uri = uris[(i + 1) % uris.size()];
        bool mismatchRejected = false;
        try { (void)sceneWorkloadIdentityJson(identity); }
        catch (const std::runtime_error&) { mismatchRejected = true; }
        expect(mismatchRejected, "mismatched requested and adopted cadence was accepted");
    }

    for (const auto studyUri : {kRoom03mPanelStudyUri, kRoom03mPanelStudyReadableUri}) {
        const bool readable = studyUri == kRoom03mPanelStudyReadableUri;
        auto studyInput = std::string(studyUri);
        const auto studySelection = lookupRoom03mSelection(studyInput);
        const auto study = prepareRoom03mRecipe(studyInput);
        studyInput.assign("changed input");
        expect(studySelection && studySelection->canonicalUri.data() == studyUri.data() &&
               studySelection->variant == (readable ? Room03mRecipeVariant::PanelStudyReadable : Room03mRecipeVariant::PanelStudy) &&
               studySelection->cycleMultiplier == 1 && studySelection->followStream &&
               studySelection->columnFlow == Room03mColumnFlow::Uniform &&
               study.canonicalUri.data() == studyUri.data() && study.recipe.readablePanelUvs == readable,
               "panel study must retain its table-backed selection and provenance");
        expect(study.recipe.panelSize && study.recipe.rain.columns == 24 &&
               study.recipe.rain.rows == 18 &&
               study.recipe.panelSize->width * study.recipe.rain.rows ==
                   study.recipe.panelSize->height * study.recipe.rain.columns,
               "panel study cell aspect must match its physical panel");
        AppOptions studyOptions;
        applyRoom03mSelection(studyOptions, studyUri);
        validateRoom03mSelection(studyOptions);
        expect(studyOptions.roomAsset == studyUri &&
               studyOptions.graphicsProfile == "mobile" && studyOptions.graphicsDetail == "high" &&
               studyOptions.room01sRenderRecipe == Room01sRenderRecipe::Direct4 &&
               studyOptions.questEyeResolution == QuestEyeResolution::Quest3Panel &&
               studyOptions.sceneRenderScale == 1.0f && studyOptions.questEyeRenderScale == 1.0f,
               "panel study lost its exact selection or fixed room policy");
        const auto studyAssets = selectSceneAssets(studyOptions);
        expect(studyAssets.usesProceduralRoom && !studyAssets.usesForestRoom &&
               studyAssets.roomAssetPath == studyUri,
               "shared asset selection lost the panel study URI");
        auto malformedStudyOptions = studyOptions;
        malformedStudyOptions.roomAsset = std::string(studyUri) + "?width=2";
        expect(rejects([&] { (void)selectSceneAssets(malformedStudyOptions); }),
               "shared asset selection must reject unknown panel study parameters");
        DojoPresentationGenerationConfig studyConfig;
        studyConfig.roomAssetPath = studyAssets.roomAssetPath;
        studyConfig.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High,
                                                      kDefaultMobileGlowMode, Room01sRenderRecipe::Direct4);
        studyConfig.visual.ledBars = false;
        studyConfig.visual.starfield = false;
    #if MGFX_PROC2A_ANIMATION
        const auto studyContract = resolveWorldRenderContract(studyConfig);
        expect(studyContract.engineConfig.enableDirectForward &&
               studyContract.engineConfig.quality.directForwardSamples == 4,
               "panel study did not pass fixed world render admission");
    #else
        expect(rejects([&] { (void)resolveWorldRenderContract(studyConfig); }),
               "panel study must reject unavailable animation capability");
    #endif
        auto studyFacts = validFacts(studyUri);
        studyFacts.codeResidency = Room03mCodeResidency{Room03mCodeReplayMode::SeparateFrameScenes, 2};
        expect(room03mFactsValid(studyFacts), "panel study generation facts were rejected");
        SceneWorkloadIdentity studyIdentity;
        studyIdentity.room = "room03m";
        studyIdentity.adoption.emplace();
        studyIdentity.adoption->roomAdopted = true;
        studyIdentity.adoption->effectiveRoom = "room03m";
        studyIdentity.adoption->requestedProceduralUri = std::string(studyUri);
        studyIdentity.adoption->room03m = studyFacts;
        const auto studyJson = sceneWorkloadIdentityJson(studyIdentity);
        expect(studyJson.at("recipe").at("uri") == studyUri &&
               studyJson.at("recipe").contains("readablePanelUvs") == readable &&
               (!readable || studyJson.at("recipe").at("readablePanelUvs") == true) &&
               studyJson.at("adoption").at("requestedProceduralUri") == studyUri &&
               studyJson.at("adoption").at("procedural2a").at("schema") == "mdojoxr.room03m.generation.v2",
               "panel study lost its Room03m provenance or native residency schema");
        studyIdentity.adoption->room03m->uri = readable ? kRoom03mPanelStudyUri
                                                        : kRoom03mPanelStudyReadableUri;
        bool crossStudyRejected = false;
        try { (void)sceneWorkloadIdentityJson(studyIdentity); }
        catch (const std::runtime_error&) { crossStudyRejected = true; }
        expect(crossStudyRejected, "panel study receipt accepted the other variant's provenance");
        studyFacts.codeResidency = Room03mCodeResidency{Room03mCodeReplayMode::SharedPanelScene, 1};
        expect(!room03mFactsValid(studyFacts), "panel study accepted incompatible shared residency");
    }

    const std::array<std::string_view, 35> bad{
        "procedural2a://room03m/panel-study-v1?",
        "procedural2a://room03m/panel-study-v1?width=2",
        "procedural2a://room03m/panel-study-v1?glyphs=stream",
        "procedural2a://room03m/panel-study-v3",
        "procedural2a://room03m/panel-study-v2?",
        "procedural2a://room03m/panel-study-v2?width=2",
        "procedural2a://room03m/digital-dojo-v2?cadence=1",
        "procedural2a://room03m/digital-dojo-v2?cadence=0",
        "procedural2a://room03m/digital-dojo-v2?cadence=5",
        "procedural2a://room03m/digital-dojo-v2?cadence=02",
        "procedural2a://room03m/digital-dojo-v2?cadence=2&cadence=2",
        "procedural2a://room03m/digital-dojo-v2?cadence=2&x=1",
        "procedural2a://room03m/digital-dojo-v2?cadence=2 ",
        " procedural2a://room03m/digital-dojo-v2?cadence=2",
        "procedural2a://room03m/digital-dojo-v2?cadence=",
        "room03m?cadence=2",
        "room03m?glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&cadence=2",
        "procedural2a://room03m/digital-dojo-v2?cadence=1&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=02&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=2&glyphs=stream&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=2&cadence=2&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?glyphs=fixed",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&x=1",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream ",
        "procedural2a://room03m/digital-dojo-v2?flow=alternating",
        "procedural2a://room03m/digital-dojo-v2?flow=seeded&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=uniform",
        "procedural2a://room03m/digital-dojo-v2?glyphs=fixed&flow=seeded",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=Seeded",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=seeded&flow=seeded",
        "procedural2a://room03m/digital-dojo-v2?glyphs=stream&flow=alternating&glyphs=stream",
        "procedural2a://room03m/digital-dojo-v2?cadence=1&glyphs=stream&flow=alternating",
        "procedural2a://room03m/digital-dojo-v2?cadence=2&glyphs=stream&flow=seeded",
    };
    for (const auto uri : bad) {
        expect(!lookupRoom03mSelection(uri) && rejects([&] { (void)prepareRoom03mRecipe(uri); }),
               "unknown recipe must reject before generation preparation");
        expect(room03mCycleMultiplier(uri) == 0 && !room03mGlyphsFollowStream(uri) &&
               rejects([&] { (void)resolveRoom03m(uri); }),
               "unsupported cadence URI was admitted");
        auto facts = validFacts(uri);
        expect(!room03mFactsValid(facts), "unsupported cadence URI was admitted as facts");
    }
    expect(!room03mFactsValid(validFacts("room03m")), "noncanonical alias was admitted as facts");
}
} // namespace

int main() {
    checkUris();
    checkFrameSelection();
    std::printf("room03m_cadence_selection_contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}

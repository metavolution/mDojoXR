// CPU policy only: no Engine, Context, window, or XR session is constructed.
#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/FlowRoomRecipeGrammar.h"
#include "app/UriQueryView.h"
#include "render/WorldRenderContract.h"

namespace {
int checks = 0;
int failures = 0;

void expect(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::fprintf(stderr, "FAIL: %s\n", message);
    }
}

template<class F>
std::string invalidArgument(F&& action) {
    try {
        action();
    } catch (const std::invalid_argument& error) {
        return error.what();
    } catch (...) {
        return "<wrong exception type>";
    }
    return "<no exception>";
}

void checkProc2B() {
    using namespace mdojo;
    const std::array rooms{
        kRoom03BCanonicalUri, kRoom03B2CanonicalUri, kRoom04B1CanonicalUri,
        kRoom04B2CanonicalUri, kRoom04B3CanonicalUri, kRoom05cCanonicalUri, kRoom05bCanonicalUri,
    };
    for (const auto room : rooms) {
        for (const auto profile : {GraphicsProfile::Mobile, GraphicsProfile::Desktop}) {
            DojoPresentationGenerationConfig config;
            config.roomAssetPath = room;
            config.graphics = resolveGraphicsQuality(profile, GraphicsDetail::High);
            const auto original = config;
#ifdef MDOJO_HAS_PROC2B
            const auto contract = resolveWorldRenderContract(config);
            const auto repeated = resolveWorldSceneProfile(config);
            const auto& scene = contract.sceneProfile;
            expect(scene.admitHexGlow && !scene.fuseHexGlowIntoDeck &&
                   !scene.admitLedBars && !scene.admitStarfield &&
                   !scene.analyticUnlitFloor &&
                   scene.localGameplayGlowRequired == (profile == GraphicsProfile::Mobile),
                   "enabled Proc2B room profile changed");
            expect(repeated.localGameplayGlowRequired == scene.localGameplayGlowRequired &&
                   repeated.admitHexGlow == scene.admitHexGlow,
                   "repeated scene resolution changed profile");
            expect(scene.styleTarget == (profile == GraphicsProfile::Mobile
                       ? style::SurfaceTarget::Mobile : style::SurfaceTarget::Desktop),
                   "admitted style target does not match the requested platform");
            expect(profile == GraphicsProfile::Mobile
                   ? (contract.engineConfig.enableDirectForward &&
                      contract.engineConfig.quality.presentationPath == mgfx::PresentationPath::DirectForward &&
                      contract.engineConfig.quality.directForwardSamples == 4)
                   : (!contract.engineConfig.enableDirectForward &&
                      contract.engineConfig.quality.presentationPath == mgfx::PresentationPath::HdrComposite),
                   "Proc2B renderer policy changed for the requested platform");
#else
            const auto error = invalidArgument([&] { (void)resolveWorldRenderContract(config); });
            expect(error.find("Procedural 2B app rooms adapter") != std::string::npos,
                   "disabled Proc2B room did not reject missing product adapter");
#endif
            expect(config.roomAssetPath == original.roomAssetPath &&
                   sameGraphicsSelection(config.graphics, original.graphics) &&
                   config.sceneThemePath == original.sceneThemePath &&
                   config.sceneRenderScale == original.sceneRenderScale &&
                   config.directDitherEnabled == original.directDitherEnabled,
                   "resolution changed retained configuration");
        }
    }
    DojoPresentationGenerationConfig malformed;
    malformed.roomAssetPath = "procedural2B://room03b2?unknown=1";
    const auto parsed = room03b2::parse(malformed.roomAssetPath);
    expect(!parsed, "malformed Room03B2 fixture unexpectedly parsed");
    if (!parsed) {
        const auto error = invalidArgument([&] { (void)resolveWorldSceneProfile(malformed); });
        expect(error == parsed.error().message,
               "Room03B2 parser error did not precede capability admission");
    }
}

void checkOtherRooms() {
    using namespace mdojo;
    DojoPresentationGenerationConfig ordinary;
    ordinary.roomAssetPath = kDojoRoom01AssetPath;
    const auto contract = resolveWorldRenderContract(ordinary);
    expect(!contract.sceneProfile.localGameplayGlowRequired,
           "ordinary room did not resolve its reference profile");

    DojoPresentationGenerationConfig contemplative;
    contemplative.roomAssetPath = kRoom04a1Uri;
    const auto error = invalidArgument([&] { (void)resolveWorldSceneProfile(contemplative); });
    expect(error.find("Procedural 2A contemplative adapter") != std::string::npos &&
           error.find("app rooms adapter") == std::string::npos,
           "Room04a1 must use its separate Proc2A capability admission");

    DojoPresentationGenerationConfig fixed;
    fixed.roomAssetPath = kDojoRoom01sAssetPath;
    fixed.room01sContent = Room01sContent::Lean;
    fixed.graphics = resolveGraphicsQuality(GraphicsProfile::Mobile, GraphicsDetail::High);
    const auto before = fixed;
    const auto valid = resolveWorldRenderContract(fixed);
    expect(valid.sceneProfile.localGameplayGlowRequired &&
           valid.sceneProfile.room01sContent == Room01sContent::Lean,
           "valid Room01s lean fixed policy rejected or changed");
    (void)resolveWorldRenderContract(fixed);
    expect(fixed.roomAssetPath == before.roomAssetPath &&
           sameGraphicsSelection(fixed.graphics, before.graphics) &&
           fixed.room01sContent == before.room01sContent &&
           fixed.sceneRenderScale == before.sceneRenderScale,
           "repeated resolution changed fixed-room input");
    fixed.graphics = resolveGraphicsQuality(GraphicsProfile::Desktop, GraphicsDetail::High);
    const auto rejected = invalidArgument([&] { (void)resolveWorldRenderContract(fixed); });
    expect(rejected.find("Room01s lean content requires") != std::string::npos,
           "invalid Room01s lean quality was not rejected by CPU policy");
}

void checkUriQueryAndPolicyDescriptors() {
    using namespace mdojo;
    constexpr std::array<uri_query::QueryFieldDescriptor, 3> fields{{
        {"seed", {}},
        {"dark", {"alignment", "cyber"}},
        {"portal", {}},
    }};
    expect(!uri_query::parseQueryFields<3>("", fields).has_value(), "empty query accepted");
    expect(!uri_query::parseQueryFields<3>("seed=42&", fields).has_value(), "trailing ampersand accepted");
    expect(!uri_query::parseQueryFields<3>("seed==42", fields).has_value(), "double equals accepted");
    const auto dupAlias = uri_query::parseQueryFields<3>("dark=0.2&cyber=0.4", fields);
    expect(!dupAlias && dupAlias.error().kind == uri_query::QueryFailureKind::DuplicateKey,
           "alias duplicate key was not rejected");
    float zero = -1.0f;
    expect(uri_query::parseFiniteFloat("-0.0", zero, -1.0f, 1.0f) && !std::signbit(zero),
           "negative zero was not canonicalized");
    bool portalOpen = false;
    expect(uri_query::parseBoolean("hangar", portalOpen, uri_query::BooleanStyle::OpenClosedHangar) && portalOpen,
           "portal hangar boolean failed");
    const auto flowParsed = flow_room::parse(
        "procedural2B://room05b?version=1&seed=108&density=1.25&tier=high",
        room05b::kCanonicalUri);
    expect(flowParsed && flow_room::canonicalUri(*flowParsed, room05b::kCanonicalUri) ==
               "procedural2B://room05b?version=1&seed=108&density=1.25&tier=high",
           "FlowRoomRecipeGrammar round-trip changed");

    for (const auto& desc : kProc2BModernRoomDescriptors) {
        const std::string expectedSchema = "mdojoxr." + std::string(desc.workloadId) + ".preflight.v1";
        expect(desc.preflightSchema != nullptr && expectedSchema == desc.preflightSchema,
               "Proc2BModernRoomDescriptor preflight schema mismatch");
        const bool isFlow = (desc.workloadId == "room05b" || desc.workloadId == "room05c");
        expect(desc.requiresFlowModules == isFlow && desc.usesFlowReplacementBudget == isFlow,
               "Proc2BModernRoomDescriptor Flow capability flags drifted");
    }
}
} // namespace

int main() {
    checkProc2B();
    checkOtherRooms();
    checkUriQueryAndPolicyDescriptors();
    std::printf("world_render_contract_contract: %d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}

#pragma once

// Proc2BRoomPolicy — Declarative policy table and zero-mGFX selection helpers
// for Procedural 2B sanctuary worlds (`Room03B`, `Room03B2`, `Room04B1`,
// `Room04B2`, `Room04B3`).
//
// ─── ARCHITECTURAL & EDUCATIONAL OVERVIEW ──────────────────────────────────
// Procedural 2B worlds differ from Procedural 2A fixed-envelope rooms in two
// structural ways:
//   1. Parameterized URI Grammars: Each room accepts deterministic query
//      parameters (`seed`, `density`, `tier`, world-specific knobs) that are
//      canonicalized at the CLI/Intent boundary before `DojoScene` sees them.
//   2. Dual-Envelope Tiering: Modern Procedural 2B rooms (`Room03B2` and the
//      `Room04B1..3` studies) support both Quest 3 `Mobile High` (tile-local
//      DirectForward 4x MSAA, `Med` tier default) and `Desktop High`
//      (`HdrComposite` Stage-3 PBR, `High` tier default), governed by explicit
//      replacement byte reservations (`Room03B2ReplacementBudget.h`).
//
// Keeping this descriptor table free of `mGFX` headers lets CLI parsing,
// Android JNI intent admission, pre-Engine world render contracts, quality
// replacement reservation, and JSON receipt serialization share one source of
// truth without coupling `AppOptions` to GPU libraries.
// ───────────────────────────────────────────────────────────────────────────

#include <array>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "app/AppOptions.h"
#include "app/Room03b2RecipeGrammar.h"
#include "app/Room04b1RecipeGrammar.h"
#include "app/Room04b2RecipeGrammar.h"
#include "app/Room04b3RecipeGrammar.h"
#include "app/Room05cRecipeGrammar.h"
#include "app/Room05bRecipeGrammar.h"

namespace mdojo {

template <auto ParseFn, auto CanonicalUriFn>
[[nodiscard]] inline std::string resolveProc2BRecipeUri(std::string_view raw) {
    const auto recipe = ParseFn(raw);
    if (!recipe) {
        throw std::invalid_argument(recipe.error().message);
    }
    return CanonicalUriFn(*recipe);
}

template <auto ParseFn, auto CanonicalUriFn>
inline void applyProc2BRoomSelection(AppOptions& options, std::string_view uri) {
    options.roomAsset = resolveProc2BRecipeUri<ParseFn, CanonicalUriFn>(uri);
    options.proceduralRoom = false;
    options.forestRoom = false;
    options.forestAstraRoom = false;
    options.sceneTheme = SceneTheme::Off;
}

namespace detail {

template <auto ParseFn>
[[nodiscard]] inline bool parseProc2BExplicitTier(
    std::string_view uri,
    std::optional<room03b2::Tier>& outExplicitTier) noexcept {
    try {
        const auto recipe = ParseFn(uri);
        if (!recipe) return false;
        outExplicitTier = recipe->explicitTier;
        return true;
    } catch (...) {
        // Parsers can allocate their diagnostic strings. A noexcept admission
        // query must reject on allocation failure rather than terminate.
        return false;
    }
}

template <auto ParseFn>
[[nodiscard]] inline bool isValidProc2BRecipeToken(std::string_view uri) noexcept {
    try { return ParseFn(uri).has_value(); }
    catch (...) { return false; }
}

// Compare typed values after resolving only an omitted tier. Every other
// authored field must remain identical; a different host never matches.
template <auto ParseFn, auto CanonicalUriFn>
[[nodiscard]] inline bool matchesEffectiveProc2BRecipe(
    std::string_view requestedUri, std::string_view effectiveUri) {
    auto requested = ParseFn(requestedUri);
    const auto effective = ParseFn(effectiveUri);
    if (!requested || !effective || !effective->explicitTier ||
        (requested->explicitTier && requested->explicitTier != effective->explicitTier)) return false;
    requested->explicitTier = effective->explicitTier;
    return CanonicalUriFn(*requested) == effectiveUri && CanonicalUriFn(*effective) == effectiveUri;
}

}  // namespace detail

struct Proc2BModernRoomDescriptor {
    std::string_view workloadId;
    std::string_view displayName;
    std::string_view canonicalUri;
    std::string_view recipeVersion;
    const char* preflightSchema;
    const char* missingAdapterContractError;
    const char* missingPresenterMacroError;
    const char* invalidReplacementRecipeError;
    bool requiresFlowModules;
    bool usesFlowReplacementBudget;
    bool (*matchesToken)(std::string_view) noexcept;
    bool (*isValidRecipe)(std::string_view) noexcept;
    std::string (*resolveCanonicalUri)(std::string_view);
    bool (*extractExplicitTier)(std::string_view, std::optional<room03b2::Tier>&) noexcept;
    bool (*matchesEffectiveRecipe)(std::string_view, std::string_view);
};

// Ordered from newest specific study to foundational `Room03B2` host.
inline constexpr std::array<Proc2BModernRoomDescriptor, 6> kProc2BModernRoomDescriptors{{
    {
        .workloadId = "room05b", .displayName = "Room05b",
        .canonicalUri = room05b::kCanonicalUri, .recipeVersion = room05b::kRecipeVersion,
        .preflightSchema = "mdojoxr.room05b.preflight.v1",
        .missingAdapterContractError = "Room05b requires the enabled Procedural 2B app rooms adapter",
        .missingPresenterMacroError = "Room05b requires MGFX_ENABLE_PROC2B=ON",
        .invalidReplacementRecipeError = "Room05b replacement has invalid recipe",
        .requiresFlowModules = true,
        .usesFlowReplacementBudget = true,
        .matchesToken = &room05b::isRoomToken,
        .isValidRecipe = &detail::isValidProc2BRecipeToken<room05b::parse>,
        .resolveCanonicalUri = &resolveProc2BRecipeUri<room05b::parse, room05b::canonicalUri>,
        .extractExplicitTier = &detail::parseProc2BExplicitTier<room05b::parse>,
        .matchesEffectiveRecipe = &detail::matchesEffectiveProc2BRecipe<room05b::parse, room05b::canonicalUri>,
    },
    {
        .workloadId = "room05c", .displayName = "Room05c",
        .canonicalUri = room05c::kCanonicalUri, .recipeVersion = room05c::kRecipeVersion,
        .preflightSchema = "mdojoxr.room05c.preflight.v1",
        .missingAdapterContractError = "Room05c requires the enabled Procedural 2B app rooms adapter",
        .missingPresenterMacroError = "Room05c requires MGFX_ENABLE_PROC2B=ON",
        .invalidReplacementRecipeError = "Room05c replacement has invalid recipe",
        .requiresFlowModules = true,
        .usesFlowReplacementBudget = true,
        .matchesToken = &room05c::isRoomToken,
        .isValidRecipe = &detail::isValidProc2BRecipeToken<room05c::parse>,
        .resolveCanonicalUri = &resolveProc2BRecipeUri<room05c::parse, room05c::canonicalUri>,
        .extractExplicitTier = &detail::parseProc2BExplicitTier<room05c::parse>,
        .matchesEffectiveRecipe = &detail::matchesEffectiveProc2BRecipe<room05c::parse, room05c::canonicalUri>,
    },
    {
        .workloadId = "room04b3",
        .displayName = "Room04B3",
        .canonicalUri = room04b3::kCanonicalUri,
        .recipeVersion = room04b3::kRecipeVersion,
        .preflightSchema = "mdojoxr.room04b3.preflight.v1",
        .missingAdapterContractError =
            "Room04B3 requires the enabled Procedural 2B app rooms adapter",
        .missingPresenterMacroError = "Room04B3 requires MGFX_ENABLE_PROC2B=ON",
        .invalidReplacementRecipeError = "Room04B3 replacement has invalid recipe",
        .requiresFlowModules = false,
        .usesFlowReplacementBudget = false,
        .matchesToken = &room04b3::isRoomToken,
        .isValidRecipe = &detail::isValidProc2BRecipeToken<room04b3::parse>,
        .resolveCanonicalUri =
            &resolveProc2BRecipeUri<room04b3::parse, room04b3::canonicalUri>,
        .extractExplicitTier = &detail::parseProc2BExplicitTier<room04b3::parse>,
        .matchesEffectiveRecipe = &detail::matchesEffectiveProc2BRecipe<room04b3::parse, room04b3::canonicalUri>,
    },
    {
        .workloadId = "room04b2",
        .displayName = "Room04B2",
        .canonicalUri = room04b2::kCanonicalUri,
        .recipeVersion = room04b2::kRecipeVersion,
        .preflightSchema = "mdojoxr.room04b2.preflight.v1",
        .missingAdapterContractError =
            "Room04B2 requires the enabled Procedural 2B app rooms adapter",
        .missingPresenterMacroError = "Room04B2 requires MGFX_ENABLE_PROC2B=ON",
        .invalidReplacementRecipeError = "Room04B2 replacement has invalid recipe",
        .requiresFlowModules = false,
        .usesFlowReplacementBudget = false,
        .matchesToken = &room04b2::isRoomToken,
        .isValidRecipe = &detail::isValidProc2BRecipeToken<room04b2::parse>,
        .resolveCanonicalUri =
            &resolveProc2BRecipeUri<room04b2::parse, room04b2::canonicalUri>,
        .extractExplicitTier = &detail::parseProc2BExplicitTier<room04b2::parse>,
        .matchesEffectiveRecipe = &detail::matchesEffectiveProc2BRecipe<room04b2::parse, room04b2::canonicalUri>,
    },
    {
        .workloadId = "room04b1",
        .displayName = "Room04B1",
        .canonicalUri = room04b1::kCanonicalUri,
        .recipeVersion = room04b1::kRecipeVersion,
        .preflightSchema = "mdojoxr.room04b1.preflight.v1",
        .missingAdapterContractError =
            "Room04B1 requires the enabled Procedural 2B app rooms adapter",
        .missingPresenterMacroError = "Room04B1 requires MGFX_ENABLE_PROC2B=ON",
        .invalidReplacementRecipeError = "Room04B1 replacement has invalid recipe",
        .requiresFlowModules = false,
        .usesFlowReplacementBudget = false,
        .matchesToken = &room04b1::isRoomToken,
        .isValidRecipe = &detail::isValidProc2BRecipeToken<room04b1::parse>,
        .resolveCanonicalUri =
            &resolveProc2BRecipeUri<room04b1::parse, room04b1::canonicalUri>,
        .extractExplicitTier = &detail::parseProc2BExplicitTier<room04b1::parse>,
        .matchesEffectiveRecipe = &detail::matchesEffectiveProc2BRecipe<room04b1::parse, room04b1::canonicalUri>,
    },
    {
        .workloadId = "room03b2",
        .displayName = "Room03B2",
        .canonicalUri = room03b2::kCanonicalUri,
        .recipeVersion = room03b2::kRecipeVersion,
        .preflightSchema = "mdojoxr.room03b2.preflight.v1",
        .missingAdapterContractError =
            "Room03B2 requires the enabled Procedural 2B app rooms adapter",
        .missingPresenterMacroError = "Room03B2 requires MGFX_ENABLE_PROC2B=ON",
        .invalidReplacementRecipeError = "Room03B2 replacement has invalid recipe",
        .requiresFlowModules = false,
        .usesFlowReplacementBudget = false,
        .matchesToken = &room03b2::isRoomToken,
        .isValidRecipe = &detail::isValidProc2BRecipeToken<room03b2::parse>,
        .resolveCanonicalUri =
            &resolveProc2BRecipeUri<room03b2::parse, room03b2::canonicalUri>,
        .extractExplicitTier = &detail::parseProc2BExplicitTier<room03b2::parse>,
        .matchesEffectiveRecipe = &detail::matchesEffectiveProc2BRecipe<room03b2::parse, room03b2::canonicalUri>,
    },
}};

[[nodiscard]] inline const Proc2BModernRoomDescriptor* findProc2BModernRoomByUri(
    std::string_view uri) noexcept {
    for (const auto& descriptor : kProc2BModernRoomDescriptors) {
        if (descriptor.matchesToken(uri)) {
            return &descriptor;
        }
    }
    return nullptr;
}

[[nodiscard]] inline const Proc2BModernRoomDescriptor* findProc2BModernRoomById(
    std::string_view workloadId) noexcept {
    for (const auto& descriptor : kProc2BModernRoomDescriptors) {
        if (descriptor.workloadId == workloadId) {
            return &descriptor;
        }
    }
    return nullptr;
}

[[nodiscard]] inline bool isProcedural2BModernRoomUri(std::string_view uri) noexcept {
    return findProc2BModernRoomByUri(uri) != nullptr;
}

[[nodiscard]] inline room03b2::Tier resolveProc2BModernReplacementTier(
    std::string_view uri,
    bool requireExplicit,
    room03b2::Tier fallback) {
    const auto* descriptor = findProc2BModernRoomByUri(uri);
    if (!descriptor) {
        descriptor = &kProc2BModernRoomDescriptors.back();
    }
    std::optional<room03b2::Tier> explicitTier;
    if (!descriptor->extractExplicitTier(uri, explicitTier)) {
        throw std::invalid_argument(descriptor->invalidReplacementRecipeError);
    }
    if (requireExplicit && !explicitTier) {
        throw std::invalid_argument("replacement has no effective tier");
    }
    return explicitTier.value_or(fallback);
}

}  // namespace mdojo

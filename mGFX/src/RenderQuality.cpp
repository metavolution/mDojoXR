// src/RenderQuality.cpp — preset factories + CLI / config-file parsing.
//
// Parsing is transactional; detailed diagnostics own their source text.

#include "mgfx/RenderQuality.h"
#include "mgfx/PostEffectCatalog.h"

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace mgfx {

void RenderQuality::validateProductionPolicy() const {
    if (composedImageFXAA && !antialiasingFXAA)
        throw std::invalid_argument("RenderQuality: composed FXAA requires FXAA");
    if (compositeSamples != 1U && compositeSamples != 4U)
        throw std::invalid_argument("RenderQuality: composite samples must be 1 or 4");
    if (compositeRenderMode != CompositeRenderMode::Uniform &&
        compositeRenderMode != CompositeRenderMode::OpaqueMsaa)
        throw std::invalid_argument("RenderQuality: invalid composite render mode");
    if (compositeRenderMode == CompositeRenderMode::OpaqueMsaa &&
        (presentationPath != PresentationPath::HdrComposite || compositeSamples != 4U))
        throw std::invalid_argument("RenderQuality: opaque-msaa requires composite presentation and 4 samples");
    if (motionBlurEnabled)
        throw std::invalid_argument("RenderQuality: motion blur is not admitted in production");
    if (duotoneImplementation != DuotoneImplementation::ExperimentalSmoothstep &&
        duotoneImplementation != DuotoneImplementation::LinearLuminance)
        throw std::invalid_argument("RenderQuality: invalid duotone implementation");
    if (bleachBypassImplementation != BleachBypassImplementation::ExperimentalOverlay &&
        bleachBypassImplementation != BleachBypassImplementation::LumaChromaContrast)
        throw std::invalid_argument("RenderQuality: invalid bleach bypass implementation");
    if (colorVisionImplementation != ColorVisionImplementation::LinearRgbMatrix &&
        colorVisionImplementation != ColorVisionImplementation::DisplayRgbMatrix)
        throw std::invalid_argument("RenderQuality: invalid color vision implementation");
    if (colorInvertImplementation != ColorInvertImplementation::LinearRgb &&
        colorInvertImplementation != ColorInvertImplementation::DisplayRgb)
        throw std::invalid_argument("RenderQuality: invalid color invert implementation");
    if (selectedOptionalPostModuleCount(*this) > 1)
        throw std::invalid_argument("RenderQuality: optional post effects cannot be combined");
    for (const auto& effect : kPostEffectCatalog) {
        if (!isPostEffectAvailable(effect) && isPostEffectEnabled(*this, effect)) {
            throw std::invalid_argument("RenderQuality: post effect '" +
                std::string(effect.name) + "' is not admitted in production");
        }
    }
}

const char* qualityTierName(QualityTier t) noexcept {
    switch (t) {
        case QualityTier::Basic:    return "basic";
        case QualityTier::Mobile:   return "mobile";
        case QualityTier::Standard: return "standard";
        case QualityTier::High:     return "high";
        case QualityTier::Ultra:    return "ultra";
        case QualityTier::Custom:   return "custom";
    }
    return "unknown";
}

bool parseQualityTier(const char* s, QualityTier& out) noexcept {
    if (!s) return false;
    if (std::strcmp(s, "basic")    == 0) { out = QualityTier::Basic;    return true; }
    if (std::strcmp(s, "mobile")   == 0) { out = QualityTier::Mobile;   return true; }
    if (std::strcmp(s, "android")  == 0) { out = QualityTier::Mobile;   return true; }
    if (std::strcmp(s, "standard") == 0) { out = QualityTier::Standard; return true; }
    if (std::strcmp(s, "high")     == 0) { out = QualityTier::High;     return true; }
    if (std::strcmp(s, "ultra")    == 0) { out = QualityTier::Ultra;    return true; }
    if (std::strcmp(s, "custom")   == 0) { out = QualityTier::Custom;   return true; }
    return false;
}

bool parseCompositeRenderMode(const char* s, CompositeRenderMode& out) noexcept {
    if (!s) return false;
    if (std::strcmp(s, "uniform") == 0) { out = CompositeRenderMode::Uniform; return true; }
    if (std::strcmp(s, "opaque-msaa") == 0) { out = CompositeRenderMode::OpaqueMsaa; return true; }
    return false;
}

const char* aoModeName(AmbientOcclusionMode m) noexcept {
    switch (m) {
        case AmbientOcclusionMode::Depth: return "depth";
        case AmbientOcclusionMode::GTAO:  return "gtao";
    }
    return "unknown";
}

bool parseAoMode(const char* s, AmbientOcclusionMode& out) noexcept {
    if (!s) return false;
    if (std::strcmp(s, "depth") == 0 || std::strcmp(s, "ssao") == 0) {
        out = AmbientOcclusionMode::Depth; return true;
    }
    if (std::strcmp(s, "gtao") == 0 || std::strcmp(s, "hbao") == 0) {
        // hbao alias accepted for muscle-memory; the kernel is GTAO-family.
        out = AmbientOcclusionMode::GTAO;  return true;
    }
    return false;
}

const char* shadowFilterModeName(ShadowFilterMode m) noexcept {
    switch (m) {
        case ShadowFilterMode::Hard1Tap: return "hard";
        case ShadowFilterMode::PCF9:     return "pcf9";
        case ShadowFilterMode::PCF13:    return "pcf13";
        case ShadowFilterMode::PCF21:    return "pcf21";
        case ShadowFilterMode::PCSS:     return "pcss";
    }
    return "unknown";
}

bool parseShadowFilterMode(const char* s, ShadowFilterMode& out) noexcept {
    if (!s) return false;
    // Accept compact aliases first, then the canonical names.
    if (std::strcmp(s, "hard") == 0 || std::strcmp(s, "1tap") == 0) {
        out = ShadowFilterMode::Hard1Tap; return true;
    }
    if (std::strcmp(s, "pcf9")  == 0 || std::strcmp(s, "9")  == 0) {
        out = ShadowFilterMode::PCF9;  return true;
    }
    if (std::strcmp(s, "pcf13") == 0 || std::strcmp(s, "13") == 0) {
        out = ShadowFilterMode::PCF13; return true;
    }
    if (std::strcmp(s, "pcf21") == 0 || std::strcmp(s, "21") == 0) {
        out = ShadowFilterMode::PCF21; return true;
    }
    if (std::strcmp(s, "pcss") == 0) { out = ShadowFilterMode::PCSS; return true; }
    return false;
}

bool parsePresentationPath(const char* s, PresentationPath& out) noexcept {
    if (!s) return false;
    if (std::strcmp(s, "composite") == 0 || std::strcmp(s, "hdr") == 0) {
        out = PresentationPath::HdrComposite; return true;
    }
    if (std::strcmp(s, "direct") == 0 || std::strcmp(s, "forward") == 0) {
        out = PresentationPath::DirectForward; return true;
    }
    return false;
}

// ── Preset factories ────────────────────────────────────────────────────────

RenderQuality RenderQuality::basic() {
    RenderQuality q;
    q.tier                          = QualityTier::Basic;
    q.shadowsEnabled                = false;
    q.shadowAtlasEnabled            = false;
    q.bloomEnabled                  = false;
    q.translucentEnabled            = false;
    q.tonemapEnabled                = true;   // tonemap is cheap and ALWAYS desirable
    // Atmospheric irradiance feeds every mesh fragment. It is a High-risk
    // presentation feature, not a Basic fallback.
    q.atmosphereIBLEnabled          = false;
    q.textOverlayEnabled            = true;   // text overlay is cheap; HUD always works
    q.ambientOcclusionEnabled       = false;
    q.screenSpaceReflectionsEnabled = false;
    q.volumetricLightingEnabled     = false;
    q.refractionEnabled             = false;
    q.antialiasingFXAA              = false;
    q.antialiasingTAA               = false;
    q.shadowMapSize                 = 1024;   // smaller — basic doesn't draw it
    q.bloomMipCount                 = 4;      // unused unless bloom flipped on
    q.shadowFilterMode              = ShadowFilterMode::Hard1Tap;
                                                // shadows are off; mode irrelevant.
    return q;
}

RenderQuality RenderQuality::mobile() {
    RenderQuality q                  = basic();
    q.tier                           = QualityTier::Mobile;
    q.shadowsEnabled                 = true;
    q.shadowAtlasEnabled             = false;
    q.bloomEnabled                   = false;
    q.translucentEnabled             = false;
    q.tonemapEnabled                 = true;
    q.atmosphereIBLEnabled           = false;
    q.textOverlayEnabled             = true;
    q.antialiasingFXAA               = false;
    q.antialiasingTAA                = false;
    q.shadowMapSize                  = 1024;
    q.shadowCascadeCount             = 1;
    q.bloomMipCount                  = 3;
    q.shadowFilterMode               = ShadowFilterMode::PCF9;
    return q;
}

RenderQuality RenderQuality::questHigh() {
    // Target scope recipe for standalone Quest / mobile XR High:
    // keeps translucency, bloom, analytical atmosphere IBL, and 2-cascade PCF9
    // shadows while keeping TAA/FXAA, cubemap IBL bake, shadow atlas, motion
    // blur, lens flares, contact shadows, and VRS strictly off.
    RenderQuality q                  = standard();
    q.tier                           = QualityTier::High;
    q.shadowsEnabled                 = true;
    q.shadowAtlasEnabled             = false;
    q.bloomEnabled                   = true;
    q.translucentEnabled             = true;
    q.tonemapEnabled                 = true;
    q.atmosphereIBLEnabled           = true;
    q.envIBLEnabled                  = false;
    q.textOverlayEnabled             = true;
    q.antialiasingFXAA               = false;
    q.antialiasingTAA                = false;
    q.motionBlurEnabled              = false;
    q.lensFlaresEnabled              = false;
    q.contactShadowsEnabled          = false;
    q.variableRateShadingEnabled     = false;
    q.shadowMapSize                  = 2048;
    q.shadowCascadeCount             = 2;
    q.bloomMipCount                  = 4;
    q.shadowFilterMode               = ShadowFilterMode::PCF9;
    q.directForwardSamples           = 4;
    return q;
}

RenderQuality RenderQuality::standard() {
    RenderQuality q;
    q.tier                          = QualityTier::Standard;
    q.shadowsEnabled                = true;
    q.shadowAtlasEnabled            = true;
    q.bloomEnabled                  = true;
    q.translucentEnabled            = true;
    q.tonemapEnabled                = true;
    // Standard owns stable shadows/bloom/transparency; atmosphere remains
    // High-only until its UBO and ambient sampling path are proven.
    q.atmosphereIBLEnabled          = false;
    q.textOverlayEnabled            = true;
    q.shadowMapSize                 = 2048;
    q.bloomMipCount                 = 5;
    return q;
}

RenderQuality RenderQuality::high() {
    RenderQuality q                  = standard();
    q.tier                           = QualityTier::High;
    q.shadowMapSize                  = 4096;
    q.bloomMipCount                  = 6;
    q.atmosphereIBLEnabled           = true;   // High owns atmosphere/IBL risk
    q.envIBLEnabled                  = true;   // real prefiltered cubes
    q.shadowFilterMode               = ShadowFilterMode::PCF13;
    return q;
}

RenderQuality RenderQuality::pcvr() {
    // Target scope recipe for Linux PCVR (RTX 4070 class):
    // full High lighting (4096 PCF13 shadows, shadow atlas, prefiltered env IBL,
    // bloom, translucency) with TAA/FXAA, motion blur, lens flares, contact
    // shadows, and VRS off for crisp stereo correspondence.
    RenderQuality q                  = high();
    q.antialiasingFXAA               = false;
    q.antialiasingTAA                = false;
    q.motionBlurEnabled              = false;
    q.lensFlaresEnabled              = false;
    q.contactShadowsEnabled          = false;
    q.variableRateShadingEnabled     = false;
    return q;
}

RenderQuality RenderQuality::ultra() {
    RenderQuality q = high();
    q.tier = QualityTier::Ultra;
    q.ambientOcclusionEnabled = true;
    q.ambientOcclusionMode = AmbientOcclusionMode::GTAO;
    q.refractionEnabled = true;
    q.shadowFilterMode = ShadowFilterMode::PCSS;
    return q;
}

RenderQuality RenderQuality::fromTier(QualityTier t) {
    switch (t) {
        case QualityTier::Basic:    return basic();
        case QualityTier::Mobile:   return mobile();
        case QualityTier::Standard: return standard();
        case QualityTier::High:     return high();
        case QualityTier::Ultra:    return ultra();
        case QualityTier::Custom:   return RenderQuality{};   // defaults match Standard, tier=Custom below
    }
    return RenderQuality{};
}

RenderQuality& RenderQuality::applyTier(QualityTier t) {
    if (t == QualityTier::Custom) {
        tier = QualityTier::Custom;
        return *this;
    }
    *this = fromTier(t);
    return *this;
}

// ── Argument-style parsing ─────────────────────────────────────────────────

namespace {

// trim leading/trailing whitespace from a string_view in-place
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))  s.remove_suffix(1);
    return s;
}

bool parseBoolToken(std::string_view v, bool& out) {
    auto t = trim(v);
    std::string lower(t);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                    [](unsigned char c){ return std::tolower(c); });
    if (lower == "1" || lower == "true"  || lower == "on"  || lower == "yes") { out = true;  return true; }
    if (lower == "0" || lower == "false" || lower == "off" || lower == "no")  { out = false; return true; }
    return false;
}

// Apply a single canonical key/value flip. `key` is the dash-stripped
// canonical name (e.g. "shadows", "no-bloom", "shadow-map-size"). Returns
// the classification of the attempted option.
RenderQualityParseError applyOne(RenderQuality& q, std::string_view key,
                                 std::string_view val, bool hasValue) {
    using Error = RenderQualityParseError;
    auto eq = [&](const char* k){ return key == k; };

    // Tier preset
    if (eq("quality")) {
        QualityTier t;
        std::string vs(trim(val));
        if (vs.find('\0') != std::string::npos) return Error::InvalidValue;
        std::string lower = vs;
        std::transform(lower.begin(), lower.end(), lower.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (lower == "quest-high" || lower == "quest_high" || lower == "questhigh") {
            q = RenderQuality::questHigh();
            return Error::None;
        }
        if (lower == "pcvr") {
            q = RenderQuality::pcvr();
            return Error::None;
        }
        if (parseQualityTier(vs.c_str(), t)) {
            q.applyTier(t);
            return Error::None;
        }
        return Error::InvalidValue;
    }

    // Phase 3.7 — switchable AO kernel. `--ao-mode=depth|gtao` (also
    // accepts `ssao` / `hbao` aliases). Setting the mode does *not*
    // toggle `ambientOcclusionEnabled` — the user is selecting the
    // kernel; whether AO actually runs is still a separate flag (so
    // `--ao-mode=gtao --no-ao` is valid and means "if AO ever flips on,
    // use GTAO"). Tier-snap is preserved when the picked mode matches
    // the preset's default; otherwise the struct lifts to Custom.
    if (key == "ao-mode") {
        AmbientOcclusionMode m;
        std::string vs(trim(val));
        if (vs.find('\0') != std::string::npos || !parseAoMode(vs.c_str(), m)) return Error::InvalidValue;
        q.ambientOcclusionMode = m;
        if (q.tier != QualityTier::Custom) {
            const RenderQuality preset = RenderQuality::fromTier(q.tier);
            if (preset.ambientOcclusionMode != m) q.tier = QualityTier::Custom;
        }
        return Error::None;
    }

    // Phase 3.7+ — shadow PCF kernel select. Same Custom-lift rule as
    // `ao-mode`: lifts to Custom only when the picked mode differs from
    // the active preset's default. `--shadow-filter=pcf21` on Standard
    // lifts to Custom; `--shadow-filter=pcf21` on Ultra (where pcf21 is
    // already the default) keeps the tier intact.
    if (key == "shadow-filter") {
        ShadowFilterMode m;
        std::string vs(trim(val));
        if (vs.find('\0') != std::string::npos || !parseShadowFilterMode(vs.c_str(), m)) return Error::InvalidValue;
        q.shadowFilterMode = m;
        if (q.tier != QualityTier::Custom) {
            const RenderQuality preset = RenderQuality::fromTier(q.tier);
            if (preset.shadowFilterMode != m) q.tier = QualityTier::Custom;
        }
        return Error::None;
    }

    // Numeric keys come *before* bool parsing — "--shadow-map-size=8192"
    // would otherwise be rejected by parseBoolToken("8192") and never
    // reach the numeric branch.
    if (key == "shadow-map-size") {
        const std::string_view text = trim(val);
        if (text.empty()) return Error::InvalidValue;
        std::uint32_t n = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), n);
        if (error != std::errc{} || end != text.data() + text.size() || n == 0 || n > 16384)
            return Error::InvalidValue;
        q.shadowMapSize = static_cast<std::uint32_t>(n);
        if (q.tier != QualityTier::Custom) q.tier = QualityTier::Custom;
        return Error::None;
    }
    if (key == "bloom-mip-count") {
        const std::string_view text = trim(val);
        if (text.empty()) return Error::InvalidValue;
        std::uint32_t n = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), n);
        if (error != std::errc{} || end != text.data() + text.size() || n == 0 || n > 16)
            return Error::InvalidValue;
        q.bloomMipCount = static_cast<std::uint32_t>(n);
        if (q.tier != QualityTier::Custom) q.tier = QualityTier::Custom;
        return Error::None;
    }
    // `--presentation=direct|composite` selects the frame graph shape (a
    // request; PresentationPathPolicy may still fall back to composite).
    if (key == "presentation") {
        PresentationPath p;
        std::string vs(trim(val));
        if (vs.find('\0') != std::string::npos || !parsePresentationPath(vs.c_str(), p)) return Error::InvalidValue;
        q.presentationPath = p;
        if (q.tier != QualityTier::Custom) {
            const RenderQuality preset = RenderQuality::fromTier(q.tier);
            if (preset.presentationPath != p) q.tier = QualityTier::Custom;
        }
        return Error::None;
    }
    if (key == "render-mode") {
        CompositeRenderMode mode;
        std::string vs(trim(val));
        if (vs.find('\0') != std::string::npos || !parseCompositeRenderMode(vs.c_str(), mode)) return Error::InvalidValue;
        q.compositeRenderMode = mode;
        if (q.tier != QualityTier::Custom && RenderQuality::fromTier(q.tier).compositeRenderMode != mode)
            q.tier = QualityTier::Custom;
        return Error::None;
    }
    if (key == "direct-msaa") {
        const std::string_view text = trim(val);
        if (text.empty()) return Error::InvalidValue;
        std::uint32_t n = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), n);
        if (error != std::errc{} || end != text.data() + text.size() || (n != 1 && n != 2 && n != 4 && n != 8))
            return Error::InvalidValue;
        q.directForwardSamples = static_cast<std::uint32_t>(n);
        if (q.tier != QualityTier::Custom) q.tier = QualityTier::Custom;
        return Error::None;
    }
    if (key == "composite-msaa") {
        const std::string_view text = trim(val);
        if (text.empty()) return Error::InvalidValue;
        std::uint32_t samples = 0;
        const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), samples);
        if (error != std::errc{} || end != text.data() + text.size() ||
            (samples != 1U && samples != 4U)) return Error::InvalidValue;
        q.compositeSamples = samples;
        if (q.tier != QualityTier::Custom) q.tier = QualityTier::Custom;
        return Error::None;
    }

    // Parse a Boolean only after recognizing its key. Unknown CLI options
    // belong to the application, even if their values are not Boolean.
    const bool prefixedNo = key.substr(0, 3) == "no-";
    const std::string_view feat = prefixedNo ? key.substr(3) : key;
    bool desired = !prefixedNo;
    bool parsed = false;
    const bool validBool = !hasValue || parseBoolToken(val, parsed);
    if (hasValue && validBool) desired = prefixedNo ? !parsed : parsed;

    auto setBool = [&](bool RenderQuality::* field, bool on) {
        if (!validBool) return Error::InvalidValue;
        q.*field = on;
        if (q.tier != QualityTier::Custom) {
            const RenderQuality preset = RenderQuality::fromTier(q.tier);
            if (preset.*field != on) q.tier = QualityTier::Custom;
        }
        return Error::None;
    };

    // Motion blur is prohibited independently of the post-effect catalog.
    if (feat == "composed-fxaa") {
        if (!validBool) return Error::InvalidValue;
        const auto result = setBool(&RenderQuality::composedImageFXAA, desired);
        if (desired) setBool(&RenderQuality::antialiasingFXAA, true);
        return result;
    }

    if (feat == "motion-blur" || feat == "mblur") {
        if (!validBool) return Error::InvalidValue;
        if (desired) return Error::ProhibitedOption;
        return setBool(&RenderQuality::motionBlurEnabled, false);
    }

    // Specialization-gated full-screen effects are catalog-driven. The same
    // descriptor supplies CLI aliases and the shader specialization ABI; this
    // avoids a second hand-maintained switch growing in this parser.
    if (const auto* effect = findPostEffect(feat)) {
        if (!validBool) return Error::InvalidValue;
        if (desired && !isPostEffectAvailable(*effect)) return Error::ProhibitedOption;
        return setBool(effect->enabledFlag, desired);
    }

    if (feat == "shadows")              { return setBool(&RenderQuality::shadowsEnabled,                desired); }
    if (feat == "shadow-atlas")         { return setBool(&RenderQuality::shadowAtlasEnabled,            desired); }
    if (feat == "bloom")                { return setBool(&RenderQuality::bloomEnabled,                  desired); }
    if (feat == "translucent")          { return setBool(&RenderQuality::translucentEnabled,            desired); }
    if (feat == "tonemap")              { return setBool(&RenderQuality::tonemapEnabled,                desired); }
    if (feat == "atmosphere-ibl")       { return setBool(&RenderQuality::atmosphereIBLEnabled,          desired); }
    if (feat == "env-ibl")              { return setBool(&RenderQuality::envIBLEnabled,                 desired); }
    if (feat == "text-overlay")         { return setBool(&RenderQuality::textOverlayEnabled,            desired); }
    if (feat == "ao")                   { return setBool(&RenderQuality::ambientOcclusionEnabled,       desired); }
    if (feat == "ssr")                  { return setBool(&RenderQuality::screenSpaceReflectionsEnabled, desired); }
    if (feat == "volumetric")           { return setBool(&RenderQuality::volumetricLightingEnabled,     desired); }
    if (feat == "vignette")             { return setBool(&RenderQuality::vignetteEnabled,               desired); }
    if (feat == "taa")                  { return setBool(&RenderQuality::antialiasingTAA,               desired); }
    if (feat == "refraction")           { return setBool(&RenderQuality::refractionEnabled,             desired); }
    if (feat == "volumetric-clouds" || feat == "clouds") { return setBool(&RenderQuality::volumetricCloudsEnabled, desired); }
    if (feat == "volumetric-fog" || feat == "froxel-fog") { return setBool(&RenderQuality::clusteredVolumetricFogEnabled, desired); }
    if (feat == "vignette") { return setBool(&RenderQuality::vignetteEnabled, desired); }

    return Error::UnknownKey;
}

} // namespace

namespace {

const char* parseErrorReason(RenderQualityParseError error) {
    switch (error) {
        case RenderQualityParseError::None: return "no error";
        case RenderQualityParseError::IoError: return "could not read file";
        case RenderQualityParseError::UnknownKey: return "unknown key";
        case RenderQualityParseError::InvalidValue: return "invalid or missing value";
        case RenderQualityParseError::ProhibitedOption: return "option is prohibited in production";
        case RenderQualityParseError::InvalidSyntax: return "invalid argument syntax";
    }
    return "parse error";
}

void describeDiagnostic(RenderQualityParseDiagnostic& d) {
    std::ostringstream out;
    out << d.source;
    if (d.lineNumber) out << ':' << d.lineNumber;
    if (d.argvIndex) out << " (argv[" << d.argvIndex << "])";
    out << ": " << parseErrorReason(d.error);
    if (!d.key.empty()) out << " for '" << d.key << "'";
    if (!d.value.empty()) out << " (value '" << d.value << "')";
    d.message = out.str();
}

RenderQualityParseResult failure(RenderQualityParseError error,
                                 std::string source, std::size_t line,
                                 std::size_t index, std::string_view key = {},
                                 std::string_view value = {}) {
    RenderQualityParseResult result;
    result.success = false;
    auto& d = result.diagnostic;
    d.error = error;
    d.source = std::move(source);
    d.lineNumber = line;
    d.argvIndex = index;
    d.key = std::string(key);
    d.value = std::string(value);
    describeDiagnostic(d);
    return result;
}

} // namespace

RenderQualityParseResult RenderQuality::parseFromArgvDetailed(int argc, const char* const* argv) {
    if (argc < 0 || (argc > 0 && !argv))
        return failure(RenderQualityParseError::InvalidSyntax, "argv", 0, 0);
    for (int i = 0; i < argc; ++i) {
        if (!argv[i])
            return failure(RenderQualityParseError::InvalidSyntax, "argv", 0,
                           static_cast<std::size_t>(i));
        if (i > 0 && std::string_view(argv[i]) == "--") break;
    }

    RenderQuality candidate = *this;
    RenderQualityParseResult result;
    // Files precede every explicit option, with files applied left to right.
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--") break;
        if (arg != "--config" && arg.substr(0, 9) != "--config=") continue;
        const std::string_view path = arg == "--config" ? std::string_view{} : arg.substr(9);
        if (path.empty())
            return failure(RenderQualityParseError::InvalidValue, "argv", 0,
                           static_cast<std::size_t>(i), "config", path);
        const std::string pathString(path);
        auto fileResult = candidate.loadFromFileDetailed(pathString.c_str());
        if (!fileResult.success) {
            fileResult.diagnostic.argvIndex = static_cast<std::size_t>(i);
            describeDiagnostic(fileResult.diagnostic);
            return fileResult;
        }
        result.consumed = true;
    }
    for (int i = 1; i < argc; ++i) {
        std::string_view arg(argv[i]);
        if (arg == "--") break;
        if (arg.size() < 3 || arg.substr(0, 2) != "--") continue;
        arg.remove_prefix(2);
        const auto eqPos = arg.find('=');
        const bool hasValue = eqPos != std::string_view::npos;
        const auto key = hasValue ? arg.substr(0, eqPos) : arg;
        const auto val = hasValue ? arg.substr(eqPos + 1) : std::string_view{};
        if (key == "config") continue;
        const auto error = applyOne(candidate, key, val, hasValue);
        if (error == RenderQualityParseError::UnknownKey) continue;
        if (error != RenderQualityParseError::None)
            return failure(error, "argv", 0, static_cast<std::size_t>(i), key, val);
        result.consumed = true;
    }
    *this = candidate;
    return result;
}

bool RenderQuality::parseFromArgv(int argc, const char* const* argv) {
    const auto result = parseFromArgvDetailed(argc, argv);
    return result.success && result.consumed;
}

RenderQualityParseResult RenderQuality::loadFromFileDetailed(const char* path) {
    if (!path || !*path)
        return failure(RenderQualityParseError::IoError, path ? path : "<null path>", 0, 0);
    std::ifstream in(path);
    if (!in.is_open()) return failure(RenderQualityParseError::IoError, path, 0, 0);

    RenderQuality candidate = *this;
    RenderQualityParseResult result;
    std::string line;
    std::size_t lineNumber = 0;
    while (std::getline(in, line)) {
        ++lineNumber;
        const auto hashPos = line.find('#');
        if (hashPos != std::string::npos) line.resize(hashPos);
        const std::string_view text = trim(line);
        if (text.empty()) continue;
        const auto eqPos = text.find('=');
        const bool hasValue = eqPos != std::string_view::npos;
        const auto key = trim(hasValue ? text.substr(0, eqPos) : text);
        const auto val = hasValue ? trim(text.substr(eqPos + 1)) : std::string_view{};
        const auto error = applyOne(candidate, key, val, hasValue);
        if (error != RenderQualityParseError::None)
            return failure(error, path, lineNumber, 0, key, val);
        result.consumed = true;
    }
    if (in.bad()) return failure(RenderQualityParseError::IoError, path, lineNumber, 0);
    *this = candidate;
    return result;
}

bool RenderQuality::loadFromFile(const char* path) {
    return loadFromFileDetailed(path).success;
}

std::string RenderQuality::summary() const {
    std::ostringstream s;
    s << "RenderQuality{tier=" << qualityTierName(tier)
      << ", shadows="     << (shadowsEnabled       ? "on" : "off")
      << ", atlas="       << (shadowAtlasEnabled   ? "on" : "off")
      << ", bloom="       << (bloomEnabled         ? "on" : "off")
      << ", translucent=" << (translucentEnabled   ? "on" : "off")
      << ", tonemap="     << (tonemapEnabled       ? "on" : "off")
      << ", atmoIBL="     << (atmosphereIBLEnabled ? "on" : "off")
      << ", envIBL="      << (envIBLEnabled        ? "on" : "off")
      << ", text="        << (textOverlayEnabled   ? "on" : "off")
      << ", ao="          << (ambientOcclusionEnabled       ? "on" : "off")
      << ", aoMode="      << aoModeName(ambientOcclusionMode)
      << ", shadowFilter=" << shadowFilterModeName(shadowFilterMode)
      << ", ssr="         << (screenSpaceReflectionsEnabled ? "on" : "off")
      << ", vol="         << (volumetricLightingEnabled     ? "on" : "off")
      << ", vignette="    << (vignetteEnabled               ? "on" : "off")
      << ", fxaa="        << (antialiasingFXAA              ? "on" : "off")
      << ", composedFxaa=" << (composedImageFXAA            ? "on" : "off")
      << ", taa="         << (antialiasingTAA               ? "on" : "off")
      << ", chroma="      << (chromaticAberrationEnabled    ? "on" : "off")
      << ", flares="      << (lensFlaresEnabled             ? "on" : "off")
      << ", dof="         << (depthOfFieldEnabled           ? "on" : "off")
      << ", godRays="     << (godRaysEnabled                ? "on" : "off")
      << ", clouds="      << (volumetricCloudsEnabled       ? "on" : "off")
      << ", outlines="    << (stylizedOutlinesEnabled       ? "on" : "off")
      << ", retroCrt="    << (retroCrtEnabled               ? "on" : "off")
      << ", mblur="       << (motionBlurEnabled             ? "on" : "off")
      << ", kuwahara="    << (kuwaharaFilterEnabled         ? "on" : "off")
      << ", nvg="         << (nightVisionEnabled            ? "on" : "off")
      << ", ssgi="        << (screenSpaceGlobalIlluminationEnabled ? "on" : "off")
      << ", scanner="     << (scannerVisionEnabled          ? "on" : "off")
      << ", sscs="        << (contactShadowsEnabled         ? "on" : "off")
      << ", vrs="         << (variableRateShadingEnabled    ? "on" : "off")
      << ", clusterFog="  << (clusteredVolumetricFogEnabled ? "on" : "off")
      << ", halation="    << (cinematicHalationEnabled      ? "on" : "off")
      << ", cdl="         << (colorGradingEnabled           ? "on" : "off")
      << ", sharpen="     << (sharpeningEnabled             ? "on" : "off")
      << ", droplets="    << (lensDropletsEnabled           ? "on" : "off")
      << ", caustics="    << (causticsEnabled               ? "on" : "off")
      << ", thermal="     << (thermalVisionEnabled          ? "on" : "off")
      << ", glitch="      << (digitalGlitchEnabled          ? "on" : "off")
      << ", vhs="         << (vhsDistortionEnabled          ? "on" : "off")
      << ", halftone="    << (halftoneEnabled               ? "on" : "off")
      << ", pixelation="  << (pixelationEnabled             ? "on" : "off")
      << ", ascii="       << (asciiArtEnabled               ? "on" : "off")
      << ", radialBlur="  << (radialBlurEnabled             ? "on" : "off")
      << ", kaleidoscope="<< (kaleidoscopeEnabled           ? "on" : "off")
      << ", speedLines="  << (speedLinesEnabled             ? "on" : "off")
      << ", lensFrost="   << (lensFrostEnabled              ? "on" : "off")
      << ", filmDamage="  << (filmDamageEnabled             ? "on" : "off")
      << ", hologram="    << (hologramEnabled               ? "on" : "off")
      << ", colorBlind="  << (colorBlindnessEnabled         ? "on" : "off")
      << ", colorVisionImplementation="
      << (colorVisionImplementation == ColorVisionImplementation::LinearRgbMatrix ? "linear-rgb-matrix"
          : colorVisionImplementation == ColorVisionImplementation::DisplayRgbMatrix ? "display-rgb-matrix" : "invalid")
      << ", blueprint="   << (blueprintEnabled              ? "on" : "off")
      << ", dithering="   << (ditheringEnabled              ? "on" : "off")
      << ", selective_color="<< (selectiveColorEnabled         ? "on" : "off")
      << ", synthwave="   << (synthwaveEnabled              ? "on" : "off")
      << ", fisheye="     << (fisheyeEnabled                ? "on" : "off")
      << ", tvStatic="    << (tvStaticEnabled               ? "on" : "off")
      << ", tiltShift="   << (tiltShiftEnabled              ? "on" : "off")
      << ", stainedGlass="<< (stainedGlassEnabled           ? "on" : "off")
      << ", matrixRain="  << (matrixRainEnabled             ? "on" : "off")
      << ", pointillism=" << (pointillismEnabled            ? "on" : "off")
      << ", gameboy="     << (gameboyEnabled                ? "on" : "off")
      << ", cel-shading=" << (celShadingEnabled             ? "on" : "off")
      << ", popArt="<< (popArtEnabled                 ? "on" : "off")
      << ", pencilSketch="<< (pencilSketchEnabled           ? "on" : "off")
      << ", filmBurn="<< (filmBurnEnabled                   ? "on" : "off")
      << ", swirl="<< (swirlEnabled                         ? "on" : "off")
      << ", colorInvert=" << (colorInvertEnabled        ? "on" : "off")
      << ", colorInvertImplementation="
      << (colorInvertImplementation == ColorInvertImplementation::LinearRgb ? "linear-rgb"
          : colorInvertImplementation == ColorInvertImplementation::DisplayRgb ? "display-rgb" : "invalid")
      << ", duotone="     << (duotoneEnabled            ? "on" : "off")
      << ", duotoneImplementation="
      << (duotoneImplementation == DuotoneImplementation::ExperimentalSmoothstep ? "experimental-smoothstep"
          : duotoneImplementation == DuotoneImplementation::LinearLuminance ? "linear-luminance" : "invalid")
      << ", emboss="      << (embossEnabled             ? "on" : "off")
      << ", sobel="       << (sobelEnabled              ? "on" : "off")
      << ", orton="       << (ortonEnabled              ? "on" : "off")
      << ", bleachBypass="<< (bleachBypassEnabled       ? "on" : "off")
      << ", bleachBypassImplementation="
      << (bleachBypassImplementation == BleachBypassImplementation::ExperimentalOverlay ? "experimental-overlay"
          : bleachBypassImplementation == BleachBypassImplementation::LumaChromaContrast ? "luma-chroma-contrast" : "invalid")
      << ", phosphorMask="<< (phosphorMaskEnabled       ? "on" : "off")
      << ", infrared="    << (infraredEnabled           ? "on" : "off")
      << ", technicolor=" << (technicolorEnabled        ? "on" : "off")
      << ", drunkVision=" << (drunkVisionEnabled        ? "on" : "off")
      << ", droste="      << (drosteEnabled             ? "on" : "off")
      << ", pixelSort="   << (pixelSortEnabled          ? "on" : "off")
      << ", sepia="       << (sepiaEnabled              ? "on" : "off")
      << ", solarize="    << (solarizeEnabled           ? "on" : "off")
      << ", underwater="  << (underwaterEnabled         ? "on" : "off")
      << ", cctv="        << (cctvEnabled               ? "on" : "off")
      << ", black-hole="  << (blackHoleEnabled          ? "on" : "off")
      << ", harmonic-field=" << (harmonicFieldEnabled   ? "on" : "off")
      << ", shadowMap="   << shadowMapSize
      << ", bloomMips="   << bloomMipCount
      << ", presentation=" << presentationPathName(presentationPath)
      << ", directMsaa="  << directForwardSamples
      << ", compositeMsaa=" << compositeSamples
      << ", renderMode=" << compositeRenderModeName(compositeRenderMode)
      << "}";
    return s.str();
}

bool RenderQuality::hasReservedFeatures() const noexcept {
    // Phase 3.7+ closed §7.4: refraction is now real (post-opaque
    // vkCmdCopyImage + mesh.frag screen-space refraction sample). Every
    // §7-roadmap feature that was reserved is now wired — this function
    // returns false unconditionally today. Future advanced toggles plug
    // in here when added.
    return false;
}

std::string RenderQuality::reservedFeaturesSummary() const {
    // No reserved features as of Phase 3.7+. See `hasReservedFeatures()`.
    return {};
}

} // namespace mgfx

// mgfx/src/scene/usd/USDMaterialExtractor.cpp — UsdPreviewSurface → MaterialDef.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// One UsdShadeMaterial per geometry prim becomes one MaterialDef + zero or
// more new TextureSource entries appended to outScene.textures. The flow:
//
//   prim
//    └─ UsdShadeMaterialBindingAPI::ComputeBoundMaterial()      (resolved bind)
//         └─ surface output → UsdShadeShader (must be UsdPreviewSurface)
//              └─ inputs: diffuseColor / metallic / roughness / normal /
//                          emissiveColor / occlusion / opacity / ior /
//                          clearcoat / clearcoatRoughness
//                  • scalar  → factor on MaterialDef
//                  • connected to UsdUVTexture → TextureSource + TextureIndex
//
// USDZ TEXTURE PATH — the user's "most efficient optimal way" decision:
//   UsdUVTexture file URIs in USDZ archives carry the form
//     "/abs/foo.usdz[inner/baseColor.png]"
//   The legacy code (src/usd/USDMaterialExtractor.cpp) extracts those bytes
//   to a per-user `/tmp/metadojo-usdz-cache-<uid>/` so stbi_load can read
//   them as ordinary files. mGFX has NO such filesystem detour:
//
//     pxr::ArResolver().OpenAsset(path)  →  raw compressed bytes (in-process)
//                                        →  EmbeddedImageStore::store(...)
//                                        →  TextureSource.uri = "embedded://N"
//                                        →  mgfx::scene::decodeImage() at upload
//                                        →  stbi_load_from_memory
//
//   Zero /tmp files. Zero filesystem cleanup. Zero double-write of the
//   compressed bytes. Bonus: TextureSource carries the original archive
//   inner-path as the mime hint so stbi's diagnostics still locate the
//   image cleanly when something goes wrong.
//
// Texture dedup: keyed by (uri-or-archive-member, sRGB) — the same image
// bound as both baseColor (sRGB) and roughness (linear) becomes two slots,
// since we publish their colour space through the TextureSource flag.
//
// MRAO packing: USDZ-authored content typically packs metallic+roughness
// into a single texture's R/G channels (sometimes with AO in B). We follow
// mainline's policy: the metallic input's connection wins the
// metallicRoughness slot if both are connected; otherwise roughness wins.
// Scalar factors flow through alongside the texture.
// ───────────────────────────────────────────────────────────────────────────

#include "USDInternal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_map>

#include <pxr/base/gf/vec2f.h>
#include <pxr/base/gf/vec3f.h>
#include <pxr/base/tf/token.h>
#include <pxr/usd/ar/asset.h>
#include <pxr/usd/ar/resolvedPath.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/sdf/assetPath.h>
#include <pxr/usd/usdShade/connectableAPI.h>
#include <pxr/usd/usdShade/input.h>
#include <pxr/usd/usdShade/material.h>
#include <pxr/usd/usdShade/materialBindingAPI.h>
#include <pxr/usd/usdShade/shader.h>

#include "mgfx/scene/BoundaryDropLogger.h"
#include "mgfx/scene/EmbeddedImageStore.h"

namespace mgfx::scene::usd {

namespace {

constexpr std::string_view kBoundary = "USDMaterial";

// ─── Tiny helpers for UsdShadeShader scalar/colour reads ─────────────────
bool readShaderFloat(const PXR_NS::UsdShadeShader& shader,
                      const PXR_NS::TfToken& name, float& out) {
    if (!shader) return false;
    const auto in = shader.GetInput(name);
    if (!in) return false;
    return in.Get(&out);
}

bool readShaderColor3(const PXR_NS::UsdShadeShader& shader,
                       const PXR_NS::TfToken& name, PXR_NS::GfVec3f& out) {
    if (!shader) return false;
    const auto in = shader.GetInput(name);
    if (!in) return false;
    return in.Get(&out);
}

bool readShaderToken(const PXR_NS::UsdShadeShader& shader,
                      const PXR_NS::TfToken& name, PXR_NS::TfToken& out) {
    if (!shader) return false;
    const auto in = shader.GetInput(name);
    if (!in) return false;
    return in.Get(&out);
}

// USD UsdUVTexture wrap tokens: "repeat" / "mirror" / "clamp" / "black" /
// "useMetadata". Map onto our 3-mode TextureSource enum. "black" is the
// closest to ClampToEdge (sampling beyond [0,1] reads the boundary, which
// is typically dark for this token's use case); "useMetadata" defaults to
// Repeat (PNG wrap metadata is rarely authored).
TextureSource::Wrap mapUsdWrap(const PXR_NS::TfToken& tok) {
    static const PXR_NS::TfToken kRepeat("repeat");
    static const PXR_NS::TfToken kMirror("mirror");
    static const PXR_NS::TfToken kClamp ("clamp");
    static const PXR_NS::TfToken kBlack ("black");
    if (tok == kMirror) return TextureSource::Wrap::MirrorRepeat;
    if (tok == kClamp)  return TextureSource::Wrap::ClampToEdge;
    if (tok == kBlack)  return TextureSource::Wrap::ClampToEdge;
    return TextureSource::Wrap::Repeat;
}

// Mime sniff from inner-path extension. stbi sniffs magic bytes too; this
// is purely diagnostic for embedded:// surfacing in logs.
std::string mimeFromExt(std::string_view path) {
    auto endsWith = [&](std::string_view suffix) {
        if (path.size() < suffix.size()) return false;
        const auto tail = path.substr(path.size() - suffix.size());
        for (std::size_t i = 0; i < suffix.size(); ++i) {
            const char a = static_cast<char>(std::tolower(static_cast<unsigned char>(tail[i])));
            if (a != suffix[i]) return false;
        }
        return true;
    };
    if (endsWith(".png"))                       return "image/png";
    if (endsWith(".jpg") || endsWith(".jpeg")) return "image/jpeg";
    if (endsWith(".tga"))                       return "image/x-tga";
    if (endsWith(".bmp"))                       return "image/bmp";
    if (endsWith(".hdr"))                       return "image/vnd.radiance";
    if (endsWith(".exr"))                       return "image/x-exr";
    if (endsWith(".webp"))                      return "image/webp";
    return "application/octet-stream";
}

// ─── The USDZ-archive in-memory extraction core ──────────────────────────
// `uri` is whatever UsdUVTexture.file resolved to: either an ordinary
// filesystem path (.png on disk next to the .usda), or a USDZ archive
// member like "/abs/foo.usdz[inner/img.png]". We always feed it through
// pxr::ArGetResolver — it handles both transparently. For archive
// members the resolver hands us the decompressed bytes; we copy them
// into EmbeddedImageStore and rewrite the URI to the embedded:// form.
//
// Returns the URI to put on the TextureSource (embedded:// for archive
// members, untouched for filesystem paths) plus a mime hint.
struct ResolvedTextureBytes {
    std::string uri;        // either original FS path or "embedded://N"
    std::string mimeType;
    bool        ok = false;
};

ResolvedTextureBytes resolveTextureUri(const std::string& uri,
                                        const std::string& assetPath) {
    ResolvedTextureBytes out;
    if (uri.empty()) return out;

    // Filesystem path? No archive bracket → leave untouched. The downstream
    // mgfx::scene::decodeImage() will stbi_load it directly.
    const auto bracket = uri.find('[');
    if (bracket == std::string::npos) {
        out.uri      = uri;
        out.mimeType = mimeFromExt(uri);
        out.ok       = true;
        return out;
    }

    // Archive member — read bytes via ArResolver, store in-memory.
    auto& resolver = PXR_NS::ArGetResolver();
    const PXR_NS::ArResolvedPath resolved(uri);
    std::shared_ptr<PXR_NS::ArAsset> asset = resolver.OpenAsset(resolved);
    if (!asset) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "ArResolver.OpenAsset", assetPath, uri,
            "USDZ member could not be opened — texture slot left empty");
        return out;
    }
    const std::size_t size = asset->GetSize();
    if (size == 0) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "ArAsset.size", assetPath, uri,
            "USDZ member has zero bytes — texture slot left empty");
        return out;
    }
    std::shared_ptr<const char> buf = asset->GetBuffer();
    if (!buf) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "ArAsset.GetBuffer", assetPath, uri,
            "USDZ member buffer is null — texture slot left empty");
        return out;
    }

    // Inner path is what we mime-sniff against; the embedded:// store
    // also keeps the mime around for stbi disambiguation.
    const auto closeBracket = uri.rfind(']');
    std::string inner = (closeBracket != std::string::npos && closeBracket > bracket)
        ? uri.substr(bracket + 1, closeBracket - bracket - 1)
        : std::string{};
    out.mimeType = mimeFromExt(inner);

    out.uri = EmbeddedImageStore::instance().store(out.mimeType, buf.get(), size);
    out.ok  = true;
    return out;
}

// ─── UsdUVTexture binding info ──────────────────────────────────────────
// Per the UsdPreviewSurface schema, every textured input on the surface
// shader connects to a UsdUVTexture node, whose `st` input may further
// connect to a UsdTransform2d (translation/rotation/scale on UVs). The
// runtime Material has no per-slot UV transform today — authored UV
// transforms are reported as boundary drops and the raw UVs flow through.
struct UsdTextureBinding {
    std::string             fileUri;        // resolved (filesystem or archive form)
    std::string             mimeType;
    TextureSource::Wrap     wrapS = TextureSource::Wrap::Repeat;
    TextureSource::Wrap     wrapT = TextureSource::Wrap::Repeat;
    bool                    hasTransform = false;
};

bool readUvTextureBinding(const PXR_NS::UsdShadeShader& texShader,
                            const std::string& assetPath,
                            UsdTextureBinding& out) {
    out = {};
    if (!texShader) return false;
    PXR_NS::TfToken shaderId;
    texShader.GetIdAttr().Get(&shaderId);
    static const PXR_NS::TfToken kUsdUVTexture("UsdUVTexture");
    if (shaderId != kUsdUVTexture) return false;

    // file (required)
    const auto fileInput = texShader.GetInput(PXR_NS::TfToken("file"));
    if (!fileInput) return false;
    PXR_NS::SdfAssetPath ap;
    if (!fileInput.Get(&ap)) return false;
    std::string raw = ap.GetResolvedPath();
    if (raw.empty()) raw = ap.GetAssetPath();
    if (raw.empty()) return false;

    auto resolved = resolveTextureUri(raw, assetPath);
    if (!resolved.ok) return false;
    out.fileUri  = std::move(resolved.uri);
    out.mimeType = std::move(resolved.mimeType);

    // wrapS / wrapT (optional)
    PXR_NS::TfToken wS, wT;
    if (readShaderToken(texShader, PXR_NS::TfToken("wrapS"), wS)) out.wrapS = mapUsdWrap(wS);
    if (readShaderToken(texShader, PXR_NS::TfToken("wrapT"), wT)) out.wrapT = mapUsdWrap(wT);

    // st → UsdTransform2d? Report as boundary drop (we don't bake UV
    // transforms into vertices today — same as GLTFLoader's
    // KHR_texture_transform handling).
    const auto stInput = texShader.GetInput(PXR_NS::TfToken("st"));
    if (stInput) {
        PXR_NS::UsdShadeConnectableAPI src;
        PXR_NS::TfToken                srcName;
        PXR_NS::UsdShadeAttributeType  srcType;
        if (stInput.GetConnectedSource(&src, &srcName, &srcType)) {
            const PXR_NS::UsdShadeShader t2dShader(src.GetPrim());
            if (t2dShader) {
                PXR_NS::TfToken tId;
                t2dShader.GetIdAttr().Get(&tId);
                static const PXR_NS::TfToken kUsdTransform2d("UsdTransform2d");
                if (tId == kUsdTransform2d) {
                    out.hasTransform = true;
                    MGFX_REPORT_BOUNDARY_DROP(
                        kBoundary, "UsdTransform2d", assetPath, out.fileUri,
                        "UV transform not baked into vertex stream — dropped");
                }
            }
        }
    }
    return true;
}

// Follow a UsdPreviewSurface input → UsdUVTexture (one connection hop).
// Returns false if the input is unconnected, the source isn't a
// UsdUVTexture, or the texture has no usable file.
bool readConnectedTexture(const PXR_NS::UsdShadeShader& surfaceShader,
                            const PXR_NS::TfToken& inputName,
                            const std::string& assetPath,
                            UsdTextureBinding& out) {
    if (!surfaceShader) return false;
    const auto input = surfaceShader.GetInput(inputName);
    if (!input) return false;
    PXR_NS::UsdShadeConnectableAPI src;
    PXR_NS::TfToken                srcName;
    PXR_NS::UsdShadeAttributeType  srcType;
    if (!input.GetConnectedSource(&src, &srcName, &srcType)) return false;
    return readUvTextureBinding(PXR_NS::UsdShadeShader(src.GetPrim()), assetPath, out);
}

// ─── Per-load texture cache (dedup keyed by URI + sRGB) ──────────────────
// We can't reach back into the loader's cache across calls — the per-prim
// extract function is invoked from the prim traversal loop. So we use a
// thread_local cache keyed on the uri+srgb pair, valid for the whole
// stage traversal. The cache is cleared on each load() entry — the Loader
// arranges this by calling extractMaterialResetCache() (declared below).
//
// Cache key: "<uri>|<srgb>". URI is unique per archive member
// (EmbeddedImageStore mints monotonic IDs) and per filesystem path; the
// sRGB flag splits same-image-different-colour-space bindings.
struct TextureCacheEntry {
    TextureIndex          index;
    TextureSource::Wrap   wrapS;
    TextureSource::Wrap   wrapT;
};

thread_local std::unordered_map<std::string, TextureCacheEntry> tlsTextureCache;

void resetTextureCache() { tlsTextureCache.clear(); }

// Look up or insert a TextureSource into outScene.textures. Returns the
// index. The first call for a given (uri, sRGB) pair seeds wrap modes;
// subsequent calls re-use the same TextureSource even if their wrap
// modes differ — there's only one VkSampler per (uri, sRGB) tuple in
// the renderer, and the legacy code makes the same first-wins choice.
TextureIndex insertTexture(Scene& scene,
                             const UsdTextureBinding& bind,
                             bool sRGB, std::mutex& outMutex) {
    if (bind.fileUri.empty()) return kNoTexture;
    std::string key = bind.fileUri;
    key.push_back('|');
    key.push_back(sRGB ? '1' : '0');

    auto it = tlsTextureCache.find(key);
    if (it != tlsTextureCache.end()) return it->second.index;

    TextureSource ts;
    ts.uri      = bind.fileUri;
    ts.mimeType = bind.mimeType.empty() ? "image/png" : bind.mimeType;
    ts.sRGB     = sRGB;
    ts.wrapU    = bind.wrapS;
    ts.wrapV    = bind.wrapT;
    ts.mag      = TextureSource::Filter::Linear;
    ts.min      = TextureSource::Filter::Linear;

    std::scoped_lock lock(outMutex);
    const auto idx = static_cast<TextureIndex>(scene.textures.size());
    scene.textures.push_back(std::move(ts));
    tlsTextureCache.emplace(std::move(key), TextureCacheEntry{idx, bind.wrapS, bind.wrapT});
    return idx;
}

// ─── The four "unsupported but seen" UsdPreviewSurface inputs ────────────
// We report each once per asset for parity with GLTFMaterialExtractor's
// KHR_materials_* drop log. The S1 task tracked the legacy code's
// asymmetric coverage of these — the mGFX side closes it from day 1.
void reportUnsupportedInputs(const PXR_NS::UsdShadeShader& s,
                              const std::string& assetPath) {
    const struct { const char* name; const char* reason; } drops[] = {
        {"specularColor",      "specular workflow not supported — use MR workflow"},
        {"useSpecularWorkflow","specular workflow not supported — MR is the only path"},
        {"displacement",       "no displacement mapping — surface stays flat"},
    };
    for (const auto& d : drops) {
        const auto in = s.GetInput(PXR_NS::TfToken(d.name));
        if (!in) continue;
        // Only report if authored (default-only doesn't deserve a line).
        PXR_NS::UsdShadeConnectableAPI src;
        PXR_NS::TfToken                srcName;
        PXR_NS::UsdShadeAttributeType  srcType;
        const bool connected = in.GetConnectedSource(&src, &srcName, &srcType);
        if (!connected && !in.GetAttr().IsAuthored()) continue;
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, d.name, assetPath, std::string(d.name),
            d.reason);
    }
}

}  // anonymous namespace

// Forward-declared from USDInternal.h. The function appends a MaterialDef
// (and 0..N TextureSource entries) to outScene and returns the new
// material's index. Returns kInvalidIndex if the prim has no usable
// UsdPreviewSurface binding — caller's choice to fall back to displayColor.
MaterialIndex extractMaterial(const PxrPrim& prim, Scene& outScene,
                                 AssetCapabilityReport& caps, std::mutex& outMutex) {
    if (!prim) return kInvalidIndex;

    // ─── Resolve the bound material ──────────────────────────────────────
    PXR_NS::UsdShadeMaterialBindingAPI bindingAPI(prim);
    const auto bound = bindingAPI.ComputeBoundMaterial();
    if (!bound.GetPrim().IsValid()) return kInvalidIndex;

    const auto surfaceOutput = bound.GetSurfaceOutput();
    if (!surfaceOutput) return kInvalidIndex;

    PXR_NS::UsdShadeConnectableAPI surfaceSrc;
    PXR_NS::TfToken                surfaceName;
    PXR_NS::UsdShadeAttributeType  surfaceType;
    if (!surfaceOutput.GetConnectedSource(&surfaceSrc, &surfaceName, &surfaceType)) {
        return kInvalidIndex;
    }
    const PXR_NS::UsdShadeShader surfaceShader(surfaceSrc.GetPrim());
    if (!surfaceShader) return kInvalidIndex;

    PXR_NS::TfToken shaderId;
    surfaceShader.GetIdAttr().Get(&shaderId);
    static const PXR_NS::TfToken kUsdPreviewSurface("UsdPreviewSurface");
    if (shaderId != kUsdPreviewSurface) {
        MGFX_REPORT_BOUNDARY_DROP(
            kBoundary, "surfaceShaderId", outScene.sourcePath,
            shaderId.GetString(),
            "only UsdPreviewSurface is translated — using displayColor fallback");
        return kInvalidIndex;
    }

    const std::string assetPath = outScene.sourcePath;

    MaterialDef md;
    md.name         = bound.GetPrim().GetPath().GetString();
    md.sourceFormat = "USD";

    // ─── diffuseColor → baseColor texture or factor ─────────────────────
    {
        UsdTextureBinding b;
        if (readConnectedTexture(surfaceShader, PXR_NS::TfToken("diffuseColor"),
                                   assetPath, b)) {
            md.baseColor = insertTexture(outScene, b, /*sRGB*/true, outMutex);
            if (md.baseColor != kNoTexture) {
                caps.hasBaseColorTexture = true;
                if (b.fileUri.rfind("embedded://", 0) == 0) caps.hasEmbeddedTextures = true;
            }
        } else {
            PXR_NS::GfVec3f c;
            if (readShaderColor3(surfaceShader, PXR_NS::TfToken("diffuseColor"), c)) {
                md.baseColorFactor = math::vec4(c[0], c[1], c[2], 1.0f);
            }
        }
        caps.hasPBRMetallicRoughness = true;
    }

    // ─── normal → normalTexture (no scalar fallback per UsdPreviewSurface) ─
    {
        UsdTextureBinding b;
        if (readConnectedTexture(surfaceShader, PXR_NS::TfToken("normal"),
                                   assetPath, b)) {
            md.normal = insertTexture(outScene, b, /*sRGB*/false, outMutex);
            if (md.normal != kNoTexture) {
                caps.hasNormalTexture = true;
                if (b.fileUri.rfind("embedded://", 0) == 0) caps.hasEmbeddedTextures = true;
            }
        }
    }

    // ─── metallic + roughness → metallicRoughness slot (MRAO packing) ───
    // Mainline policy: metallic's connection wins the MR slot if present;
    // else roughness wins. Scalar factors flow through alongside.
    {
        UsdTextureBinding metalB, roughB;
        const bool hasMetal = readConnectedTexture(
            surfaceShader, PXR_NS::TfToken("metallic"),  assetPath, metalB);
        const bool hasRough = readConnectedTexture(
            surfaceShader, PXR_NS::TfToken("roughness"), assetPath, roughB);

        const UsdTextureBinding* mrB = hasMetal ? &metalB : (hasRough ? &roughB : nullptr);
        if (mrB) {
            md.metallicRoughness = insertTexture(outScene, *mrB, /*sRGB*/false, outMutex);
            if (md.metallicRoughness != kNoTexture) {
                caps.hasMetallicRoughnessTexture = true;
                if (mrB->fileUri.rfind("embedded://", 0) == 0) caps.hasEmbeddedTextures = true;
            }
        }
        float metallic = 1.0f, roughness = 1.0f;
        if (readShaderFloat(surfaceShader, PXR_NS::TfToken("metallic"),  metallic)) {
            md.metallicFactor = metallic;
        }
        if (readShaderFloat(surfaceShader, PXR_NS::TfToken("roughness"), roughness)) {
            md.roughnessFactor = roughness;
        }
    }

    // ─── emissiveColor → emissive (texture or factor) ───────────────────
    {
        UsdTextureBinding b;
        if (readConnectedTexture(surfaceShader, PXR_NS::TfToken("emissiveColor"),
                                   assetPath, b)) {
            md.emissive = insertTexture(outScene, b, /*sRGB*/true, outMutex);
            if (md.emissive != kNoTexture) {
                caps.hasEmissive        = true;
                caps.hasEmissiveTexture = true;
                if (b.fileUri.rfind("embedded://", 0) == 0) caps.hasEmbeddedTextures = true;
            }
            // Default emissive factor to white when only a texture is authored
            // (matches the "texture * factor" convention; identity factor lets
            // the texture's colours flow through unmodified).
            md.emissiveFactor = math::vec3(1.0f);
        } else {
            PXR_NS::GfVec3f c;
            if (readShaderColor3(surfaceShader, PXR_NS::TfToken("emissiveColor"), c)) {
                md.emissiveFactor = math::vec3(c[0], c[1], c[2]);
                if (c[0] > 0.0f || c[1] > 0.0f || c[2] > 0.0f) caps.hasEmissive = true;
            }
        }
    }

    // ─── occlusion → occlusionTexture ───────────────────────────────────
    {
        UsdTextureBinding b;
        if (readConnectedTexture(surfaceShader, PXR_NS::TfToken("occlusion"),
                                   assetPath, b)) {
            md.occlusion = insertTexture(outScene, b, /*sRGB*/false, outMutex);
            if (md.occlusion != kNoTexture) {
                caps.hasOcclusionTexture = true;
                if (b.fileUri.rfind("embedded://", 0) == 0) caps.hasEmbeddedTextures = true;
            }
        }
    }

    // ─── opacity + opacityThreshold → AlphaMode + alphaCutoff ───────────
    // UsdPreviewSurface semantics (mirrors mainline + GLTFMaterialExtractor):
    //   - opacity unconnected, ==1.0 (default)         → Opaque
    //   - opacity unconnected, <1.0                    → Blend
    //   - opacity connected to texture, threshold==0   → Blend
    //   - opacity connected to texture, threshold>0    → Mask (cutoff = threshold)
    //   - opacity unconnected, threshold>0             → Mask (cutoff = threshold)
    {
        const auto opacityIn = surfaceShader.GetInput(PXR_NS::TfToken("opacity"));
        bool  connected     = false;
        float scalar        = 1.0f;
        bool  hasScalar     = false;
        if (opacityIn) {
            PXR_NS::UsdShadeConnectableAPI src;
            PXR_NS::TfToken                srcName;
            PXR_NS::UsdShadeAttributeType  srcType;
            connected = opacityIn.GetConnectedSource(&src, &srcName, &srcType);
            hasScalar = opacityIn.Get(&scalar);
        }
        float threshold = 0.0f;
        readShaderFloat(surfaceShader, PXR_NS::TfToken("opacityThreshold"), threshold);

        if (connected) {
            if (threshold > 0.0f) {
                md.alphaMode   = AlphaMode::Mask;
                md.alphaCutoff = threshold;
                caps.hasAlphaMaskCutoff = true;
            } else {
                md.alphaMode = AlphaMode::Blend;
                caps.hasAlphaBlend = true;
            }
        } else if (hasScalar && scalar < 0.999f) {
            md.alphaMode = AlphaMode::Blend;
            md.baseColorFactor.w = scalar;     // bake scalar opacity into baseColor.a
            caps.hasAlphaBlend = true;
        } else if (threshold > 0.0f) {
            md.alphaMode   = AlphaMode::Mask;
            md.alphaCutoff = threshold;
            caps.hasAlphaMaskCutoff = true;
        }
    }

    // ─── ior (KHR-equivalent input on UsdPreviewSurface) ────────────────
    {
        float ior = 1.5f;
        if (readShaderFloat(surfaceShader, PXR_NS::TfToken("ior"), ior)) {
            md.ior = ior;
            if (std::abs(ior - 1.5f) > 1e-4f) caps.hasIor = true;
        }
    }

    // ─── clearcoat + clearcoatRoughness ─────────────────────────────────
    {
        float cc = 0.0f;
        if (readShaderFloat(surfaceShader, PXR_NS::TfToken("clearcoat"), cc) && cc > 0.0f) {
            md.clearcoat = cc;
            caps.hasClearcoat = true;
            float ccr = 0.03f;
            if (readShaderFloat(surfaceShader, PXR_NS::TfToken("clearcoatRoughness"), ccr)) {
                md.clearcoatRoughness = ccr;
            }
        }
    }

    // ─── Drop-detection for inputs we deliberately don't translate ──────
    reportUnsupportedInputs(surfaceShader, assetPath);

    std::scoped_lock lock(outMutex);
    const auto idx = static_cast<MaterialIndex>(outScene.materials.size());
    outScene.materials.push_back(std::move(md));
    return idx;
}

// ─── Cache-reset hook ────────────────────────────────────────────────────
// USDLoader::load calls this on entry so two consecutive loads in the
// same thread don't share a stale cache (the cache keys are URIs, which
// are unique per process — so the only real risk is the dangling
// kNoTexture entry from a previous failed insert. Resetting keeps the
// invariant simple). Declared with a unique linkage name so we don't
// pollute USDInternal.h's API surface; USDLoader.cpp forward-declares.
void resetMaterialExtractorCache() { resetTextureCache(); }

}  // namespace mgfx::scene::usd

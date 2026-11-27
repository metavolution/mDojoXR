#pragma once
//
// mgfx/scene/IAssetFormatLoader.h — Bridge interface for asset formats.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// Each concrete loader (GLTFLoader, USDLoader, ProceduralLoader, ...) is a
// thin adapter from a *file format* to the engine's *canonical Scene*.
// UniversalAssetLoader keeps a registry of these and dispatches to whichever
// claims the file via `canHandle`.
//
// The interface is deliberately minimal:
//
//   1. `formatName()`         — short tag for logs ("GLTF", "USD")
//   2. `extensions()`         — file-extension hints for fast pre-sniff
//                                (".glb", ".gltf"). Optional — canHandle
//                                is the source of truth.
//   3. `canHandle(header)`    — given the first 16 bytes of the file, do
//                                you claim it? Magic-number / curly-brace
//                                / USDC version sniff.
//   4. `staticCapabilities()` — what features this loader CAN extract from
//                                ANY file. Compared against extracted-caps
//                                by AssetCapabilityGate.
//   5. `load(path, out)`      — do the actual work. NEVER throws across
//                                this boundary; failures populate
//                                `outResult.diagnostics` and return false.
//
// Why a 16-byte sniff?
//   Every format we care about discloses its identity in the first few
//   bytes:
//
//     glTF binary  : "glTF" + uint32 version + uint32 length      (12 B)
//     glTF ASCII   : "{"  (whitespace allowed, but the curly is in B0..B15)
//     USDA         : "#usda 1.0"                                  (10 B)
//     USDC         : "PXR-USDC"                                   ( 8 B)
//     USDZ         : "PK\x03\x04"  +  zip member name "*.usdc"   (~50 B)
//
// 16 bytes covers the magic for everything we'll ever care about, and a
// header read of 16 bytes from disk is essentially free. Loaders may also
// inspect the file path's extension via `extensions()` for cheap
// pre-filtering, but extensions are advisory — `canHandle` decides.
// ───────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "mgfx/scene/AssetCapabilityReport.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::scene {

// ─── Header sniff slice ──────────────────────────────────────────────────
// 16 bytes is the canonical sniff width. UniversalAssetLoader reads the
// first 16 bytes of the file (or fewer for smaller files) and hands the
// slice to canHandle().
inline constexpr std::size_t kHeaderSniffBytes = 16;

struct AssetHeaderView {
    std::span<const std::uint8_t> bytes;          // up to kHeaderSniffBytes
    std::string_view              path;            // the file path on disk
    std::string_view              extensionLower;  // ".glb" / ".usdz" / "" — already lowercased

    bool startsWith(std::string_view magic) const noexcept {
        if (bytes.size() < magic.size()) return false;
        for (std::size_t i = 0; i < magic.size(); ++i) {
            if (static_cast<char>(bytes[i]) != magic[i]) return false;
        }
        return true;
    }

    bool extensionIs(std::string_view ext) const noexcept {
        return extensionLower == ext;
    }
};

// ─── Diagnostic line ─────────────────────────────────────────────────────
struct LoadDiagnostic {
    enum class Severity : std::int32_t { Info = 0, Warning = 1, Error = 2 };
    Severity    severity = Severity::Info;
    std::string message;
};

// ─── What the loader returns ─────────────────────────────────────────────
// `success == true` means the Scene is renderable, even if `diagnostics`
// has warnings. `success == false` means the engine should NOT adopt the
// scene (catastrophic parse / missing required data).
struct FormatLoadOutcome {
    bool                          success = false;
    Scene                         scene;
    AssetCapabilityReport         extractedCapabilities;
    std::vector<LoadDiagnostic>   diagnostics;
};

// ─── The Bridge interface ────────────────────────────────────────────────
class IAssetFormatLoader {
public:
    virtual ~IAssetFormatLoader() = default;

    // Short stable tag — appears in logs and BoundaryDropLogger entries.
    virtual std::string_view formatName() const noexcept = 0;

    // Optional extension hints (lowercased, includes the dot, e.g. ".glb").
    virtual std::span<const std::string_view> extensions() const noexcept = 0;

    // The authoritative dispatch test.
    virtual bool canHandle(const AssetHeaderView& header) const noexcept = 0;

    // Static feature claim. Conservative is fine — under-claim is what the
    // CapabilityGate watches for; over-claim is harmless.
    virtual AssetCapabilityReport staticCapabilities() const noexcept = 0;

    // Ordinary parse/content failures return false with diagnostics. Allocation
    // failure may propagate: the registry preserves bad_alloc and rolls back
    // published sources. Other escaped exceptions are handled defensively as
    // failed content; do not use them for normal format policy.
    virtual bool load(std::string_view path, FormatLoadOutcome& outResult) = 0;
};

}  // namespace mgfx::scene

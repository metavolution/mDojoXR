#pragma once
//
// mgfx/scene/usd/USDLoader.h — OpenUSD asset loader (USD/USDA/USDC/USDZ).
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// One-shot loader: open the stage, traverse it once, fill in a Scene, hand
// it back. We deliberately do NOT retain the UsdStage after `load` returns
// — runtime variant/sublayer mutation is a separate authoring workflow that
// can be added later without breaking the IAssetFormatLoader contract.
//
// Compile-time gate:
//   When OpenUSD is not detected at configure time (`MGFX_HAS_USD`
//   undefined), this loader's CPP is excluded from the build entirely
//   alongside its three implementation siblings (USDMeshUploader,
//   USDMaterialExtractor, USDLightExtractor). Callers that want to handle
//   the OFF case do so at the registration site:
//
//       #if MGFX_HAS_USD
//           orchestrator.registerFormatLoader(
//               std::make_unique<scene::usd::USDLoader>());
//       #endif
//
//   This keeps the header pxr-free — it does not include any
//   `pxr/usd/...` types — so test code that pulls in `mgfx/scene/...` for
//   GLB-only paths compiles even when USD is not installed.
//
// USDZ in-memory path (the "most efficient optimal" decision):
//   USDZ is a zip archive of `.usdc` + textures. Mainline writes archive
//   members to a per-user `/tmp/metadojo-usdz-cache-<uid>/` so the legacy
//   stbi_load (filesystem-only) can read them. mGFX has no such constraint
//   — `EmbeddedImageStore` keys on `embedded://N` URIs and the texture
//   decoder reads from in-memory bytes via stbi_load_from_memory. So our
//   USDMaterialExtractor extracts archive bytes via `pxr::ArResolver`
//   directly into an `EmbeddedImageStore::store()` call; no /tmp files,
//   no filesystem cleanup, fully in-process.
// ───────────────────────────────────────────────────────────────────────────

#include <span>
#include <string_view>

#include "mgfx/scene/IAssetFormatLoader.h"

namespace mgfx::scene::usd {

class USDLoader final : public IAssetFormatLoader {
public:
    USDLoader();
    ~USDLoader() override;
    USDLoader(const USDLoader&)            = delete;
    USDLoader& operator=(const USDLoader&) = delete;

    // ─── IAssetFormatLoader ──────────────────────────────────────────────
    std::string_view formatName() const noexcept override { return "USD"; }

    std::span<const std::string_view> extensions() const noexcept override;

    // Detection probes:
    //   .usda          → ASCII USD; first non-whitespace bytes "#usda".
    //   .usdc          → binary USD; magic "PXR-USDC".
    //   .usdz          → zip archive; magic "PK\x03\x04" + extension probe.
    //   .usd           → ambiguous (could be either ASCII or binary); accept
    //                    on extension and let pxr decide.
    bool canHandle(const AssetHeaderView& header) const noexcept override;

    AssetCapabilityReport staticCapabilities() const noexcept override;

    // Open the stage (one-shot — released before this returns), traverse,
    // populate `outResult`. Catches every pxr exception across the
    // boundary; failures populate `diagnostics` and return false.
    bool load(std::string_view path, FormatLoadOutcome& outResult) override;
};

}  // namespace mgfx::scene::usd

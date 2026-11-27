#pragma once
//
// mgfx/scene/BoundaryDropLogger.h — silent-data-loss visibility.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// At every translation boundary (glTF → Scene, USD → Scene, Scene → engine),
// some authoring features may be silently dropped because the engine has no
// representation for them: KHR_materials_sheen, USD subdivision schemes,
// glTF animation channels, etc. *Visibility* of those drops is the
// prerequisite for prioritising which gaps to close — without it, drops
// stay invisible until someone notices "the asset doesn't look right."
//
// The logger:
//
//   * Dedups by (boundary, field, asset) triple — one line per unique drop
//     per session, regardless of how many materials in one file drop the
//     same field. Prevents log spam.
//
//   * Emits LOG_INFO not WARN — most drops are intentional non-support; a
//     warning would cry wolf. The summary line at end-of-load *does*
//     escalate ("12 boundary drop(s)") so the operator notices.
//
//   * Compile-gated by MGFX_BOUNDARY_LOGGING (default ON in Debug, OFF in
//     Release). The macro compiles to ((void)0) when off — zero runtime
//     cost in shipping builds.
//
// Usage from a loader:
//
//     MGFX_REPORT_BOUNDARY_DROP(
//         "GLTFMaterial",                         // boundary tag
//         "KHR_materials_sheen",                  // field
//         scene.sourcePath,                       // asset
//         "(0.8, 0.6, 0.4)",                      // value (stringified)
//         "engine has no sheen lobe yet");        // reason
//
// At end of load:
//
//     mgfx::scene::BoundaryDropLogger::instance().summarizeAsset(
//         scene.sourcePath);
//
// Output (unique drops only):
//
//     [mgfx INFO ] BOUNDARY     | drop in GLTFMaterial.KHR_materials_sheen
//                                  for cube.glb : (0.8, 0.6, 0.4) — engine has
//                                  no sheen lobe yet
// ───────────────────────────────────────────────────────────────────────────

#include <mutex>
#include <string>
#include <string_view>
#include <unordered_set>

#ifndef MGFX_BOUNDARY_LOGGING
#  if defined(NDEBUG)
#    define MGFX_BOUNDARY_LOGGING 0
#  else
#    define MGFX_BOUNDARY_LOGGING 1
#  endif
#endif

namespace mgfx::scene {

struct FieldDrop {
    std::string_view boundary;        // "GLTFMaterial" / "USDMaterial" / "Scene"
    std::string_view fieldName;       // authoring-format terminology
    std::string      assetPath;       // for dedup
    std::string      valueAuthored;   // stringified authored value
    std::string_view reason;          // one-line explanation
};

class BoundaryDropLogger {
public:
    static BoundaryDropLogger& instance() noexcept;

    // Idempotent emit: first occurrence of (boundary, field, asset) goes
    // to LOG_INFO; subsequent identical triples are silently dropped.
    void report(const FieldDrop& drop);

    // End-of-asset summary line. Always emits, even if 0 drops.
    void summarizeAsset(std::string_view assetPath);

    // Reset dedup set (tests / scene reload).
    void reset();

    // Total unique drops this process. Useful for tests.
    std::size_t distinctDropCount() const noexcept;

private:
    BoundaryDropLogger() = default;

    mutable std::mutex             m_mutex;
    std::unordered_set<std::string> m_seen;
    std::size_t                     m_distinctTotal = 0;

    // Per-asset counter — reset implicitly by summarizeAsset.
    std::unordered_set<std::string> m_thisAsset;
};

}  // namespace mgfx::scene

// ─── Convenience macro — compile-gated ──────────────────────────────────
#if MGFX_BOUNDARY_LOGGING
#  define MGFX_REPORT_BOUNDARY_DROP(BOUNDARY, FIELD, ASSET, VALUE, REASON)   \
      ::mgfx::scene::BoundaryDropLogger::instance().report(                  \
          ::mgfx::scene::FieldDrop{                                          \
              .boundary      = (BOUNDARY),                                   \
              .fieldName     = (FIELD),                                      \
              .assetPath     = (ASSET),                                      \
              .valueAuthored = (VALUE),                                      \
              .reason        = (REASON),                                     \
          })
#else
#  define MGFX_REPORT_BOUNDARY_DROP(B, F, A, V, R) ((void)0)
#endif

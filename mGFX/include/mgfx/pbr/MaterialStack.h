#pragma once
//
// mgfx/pbr/MaterialStack.h — signal-driven ordered layer compositor
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — the third reactive PBR primitive
// ─────────────────────────────────────────────────────────────────────────────
//
// The morph family covers *time-driven* composition:
//
//   MaterialMorph    — two endpoints, one clock  (rain over 6 s)
//   MaterialTimeline — N keyframes, one clock     (forge: cool → heat → glow)
//
// But many real effects are *signal-driven*: multiple overlaid surfaces
// weighted independently by game state, physics, or sensor data — all
// at the same instant, not sequenced through time.
//
//   Forest floor: rock + snow(snowDepth) + mud(wetness)
//   Shield:       chrome + rust(exposure) + ice(temperature)
//   Decal system: base + decal[n](decal.alpha)
//
// `MaterialStack` is the *layer compositor* that fills this gap.
// It holds a base Material and an ordered list of MaterialLayer overlays.
// Each layer has its own weight, MixMask, and EaseCurve. `evaluate()`
// composites them bottom-to-top — the Photoshop/layer-blend mental model.
//
//   MaterialStack terrain;
//   terrain.setBase(preset::rock());
//   terrain.push(preset::snow(), 0.0f, MixMask::Surface | MixMask::Coats);
//   terrain.push(preset::mud(),  0.0f, MixMask::Surface | MixMask::Volume);
//
//   // Per-frame (signals from physics/weather):
//   terrain.setWeight(0, snowDepth);   // 0 = bare rock; 1 = fully snowed
//   terrain.setWeight(1, wetness);
//   engine.setMaterial(terrainId, terrain.evaluate());
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT (test-pinnable invariants)
// ─────────────────────────────────────────────────────────────────────────────
//
//   1. Sentinel discipline (P1)
//      weight = 0.0 → layer contributes nothing; evaluate() skips it.
//      weight = 1.0 → layer fully replaces the masked fields from below.
//
//   2. Empty-stack identity
//      evaluate() on a zero-layer stack returns base_ unchanged.
//
//   3. Single full-weight identity
//      A single layer with weight=1, mask=All, curve=Linear produces
//      mix(base, overlay, 1, All) == overlay (modulo Texture stepHalf).
//
//   4. Mask isolation (forwarded from MaterialMix)
//      A layer's mask limits which fields it can modify.
//      Surface-only layers never touch Emission or Textures.
//
//   5. Order matters
//      Layers are applied in insertion order. Layer[1] composites on
//      top of the result of Layer[0] — later entries win at equal masks.
//
//   6. EaseCurve shapes weight, not time
//      The curve is applied to `weight` at evaluate() — the caller sets
//      raw [0,1] signals, and the curve determines how that maps to blend
//      fraction. SmoothStep on a linear wetness sensor produces natural
//      transitions without the caller needing to shape the signal.
//
// ─────────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <string>
#include <vector>

#include "mgfx/pbr/MaterialMorph.h"  // EaseCurve, detail::applyEase; includes MaterialMix.h

namespace mgfx::pbr {

// ─── MaterialLayer ────────────────────────────────────────────────────────────
//
// One overlay entry in a MaterialStack. weight=0 is the sentinel (P1):
// the slot stays allocated for O(1) per-frame weight updates without
// paying a mix() cost on inactive layers.
//
// `curve` shapes `weight` before it is forwarded to mix() — a SmoothStep
// curve on a linear physics signal produces more natural visual transitions
// without requiring the caller to pre-shape the raw value.
//
struct MaterialLayer {
    Material    overlay{};                     // surface composited on top
    float       weight  = 0.0f;               // [0,1]; 0 = transparent (P1)
    MixMask     mask    = MixMask::All;       // which fields this layer may touch
    EaseCurve   curve   = EaseCurve::Linear;  // applied to weight before blend
    std::string name{};                        // debug / preset bookkeeping only
};

// ─── MaterialStack ────────────────────────────────────────────────────────────
//
// Pure value type — copy/move freely, store in std::vector, embed in
// scene node payloads. No virtual methods, no opaque heap state.
// One per animated surface; evaluate() per frame, pass result to engine.
//
class MaterialStack {
public:
    MaterialStack() = default;

    explicit MaterialStack(const Material& base) : base_(base) {}

    // ── Base surface ─────────────────────────────────────────────────────

    void            setBase(const Material& m) noexcept { base_ = m; }
    const Material& base()                     const noexcept { return base_; }

    // ── Layer authoring ──────────────────────────────────────────────────

    // Append a fully-specified layer at the top of the stack.
    void push(MaterialLayer layer) { layers_.push_back(std::move(layer)); }

    // Convenience: build and append inline — the common authoring call.
    void push(const Material& overlay,
              float           weight,
              MixMask         mask   = MixMask::All,
              EaseCurve       curve  = EaseCurve::Linear,
              std::string     name   = {}) {
        layers_.push_back(MaterialLayer{overlay, weight, mask, curve, std::move(name)});
    }

    // Update the weight of layer[idx] in-place. Primary per-frame call.
    // Out-of-range idx is silently ignored — this is noexcept and must
    // remain total so a stale index never corrupts a hot update path.
    void setWeight(std::size_t idx, float w) noexcept {
        if (idx < layers_.size())
            layers_[idx].weight = w;
    }

    // Replace the full descriptor of layer[idx] (e.g. hot-swap the overlay).
    void setLayer(std::size_t idx, MaterialLayer layer) {
        if (idx < layers_.size())
            layers_[idx] = std::move(layer);
    }

    void clear() noexcept { layers_.clear(); }

    // ── Accessors ────────────────────────────────────────────────────────

    std::size_t size()  const noexcept { return layers_.size(); }
    bool        empty() const noexcept { return layers_.empty(); }
    const std::vector<MaterialLayer>& layers() const noexcept { return layers_; }

    // Per-slot weight read-back — useful for lerping toward a target weight.
    float weight(std::size_t idx) const noexcept {
        return idx < layers_.size() ? layers_[idx].weight : 0.0f;
    }

    // ── evaluate() ───────────────────────────────────────────────────────
    //
    // Composite all layers onto base_, bottom-to-top (insertion order).
    // Pure, total, noexcept. O(N) — one mix() per non-zero-weight layer.
    //
    // ALGORITHM
    //   1. Start from base_.
    //   2. For each layer in order:
    //        a. Clamp weight to [0,1].
    //        b. P1 early-out: skip if w == 0 (zero contribution).
    //        c. Apply EaseCurve to produce blend fraction u.
    //        d. result = mix(result, layer.overlay, u, layer.mask).
    //   3. Return final composited Material.
    //
    // A typical terrain stack with 8 layers where only 2 are active at
    // any frame costs 2 mix() calls, not 8 — the early-out is free.
    //
    Material evaluate() const noexcept {
        Material result = base_;
        for (const auto& layer : layers_) {
            const float w = detail::clamp01(layer.weight);
            if (w == 0.0f) continue;  // P1 sentinel: no contribution
            const float u = detail::applyEase(layer.curve, w);
            result = mix(result, layer.overlay, u, layer.mask);
        }
        return result;
    }

private:
    Material                   base_{};
    std::vector<MaterialLayer> layers_;
};

// ─── blendStacks ──────────────────────────────────────────────────────────────
//
// Evaluate two independently-weighted stacks and crossfade their results.
// Useful for LOD transitions (near-stack ↔ far-stack) or A/B surface tests.
//
//   Material out = blendStacks(detailStack, coarseStack, lodFactor);
//
// The two evaluate() calls are independent: each stack's layers contribute
// according to their own weights; `t` then blends the two final Materials.
//
inline Material blendStacks(const MaterialStack& a,
                             const MaterialStack& b,
                             float                t,
                             MixMask              mask = MixMask::All) noexcept {
    return mix(a.evaluate(), b.evaluate(), detail::clamp01(t), mask);
}

}  // namespace mgfx::pbr

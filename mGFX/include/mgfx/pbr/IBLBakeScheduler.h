#pragma once
//
// mgfx/pbr/IBLBakeScheduler.h — temporally-amortized environment IBL bake plan
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — why amortize the IBL bake at all
// ─────────────────────────────────────────────────────────────────────────────
//
// `Engine::bakeEnvCubes` (src/Engine_IBL.cpp) renders the analytical
// atmosphere into two cubes — irradiance (32² × 6 faces, single mip) and
// radiance (128² × 6 faces, 6 mips). The CPU work is ~32k texels for
// irradiance and ~131k texels across all radiance mips, each one a
// Monte-Carlo integral with 32–64 samples. That's a measurable stall —
// fine when the sky is *static*, brutal when the sun moves smoothly.
//
// The split-sum recipe doesn't care whether the cube converged in one
// frame or sixty: each texel is independent, irradiance is band-limited
// (low-frequency sky integral), radiance is roughness-blurred. So we
// can decompose the bake into tile-sized work units and dribble them
// out across frames under a per-tick budget. The shader keeps sampling
// the *front* (last-fully-converged) cube; we write the *back* cube
// progressively, then atomically flip when it's done.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
// This header lives in `pbr/` (P2: layered architecture) — it depends
// only on `math/` and `pbr/Atmosphere.h`. It owns NO Vulkan resources.
//
// **Most callers should use `pbr::IBLBakeDriver`** (IBLBakeDriver.h),
// which wraps this scheduler with the per-frame Cold/Warm/Idle cadence
// policy plus a one-shot synchronous helper. The raw scheduler API
// below is the underlying primitive — the driver implementation, tests,
// and any caller that needs manual control over tile cadence are the
// legitimate direct consumers. Engine_IBL.cpp goes through the driver.
//
// Raw scheduler-driven loop (advanced; prefer IBLBakeDriver in engine code):
//
//     scheduler.update(atmos);                       // detects drift
//     IBLBakeTile tiles[16];
//     size_t n = scheduler.popBatch(tiles, 16);
//     for (size_t i = 0; i < n; ++i) {
//         bakeTileToBackCube(tiles[i]);              // engine-side, GPU upload
//         scheduler.commit(tiles[i]);
//     }
//     if (scheduler.swapReady()) {
//         flipBackToFront();                         // engine-side, descriptor write
//         scheduler.consumeSwap();
//     }
//
// Determinism (P11: tests are cheap and many): given the same sequence
// of `update()` calls the scheduler emits the same tile order — tested
// in tests/test_ibl_scheduler.cpp.
//
// ─────────────────────────────────────────────────────────────────────────────
// SENTINEL DISCIPLINE (P1)
// ─────────────────────────────────────────────────────────────────────────────
//
// Default-constructed `IBLBakeSchedulerConfig{}` produces the same total
// work that the legacy single-shot bake produces — same sample counts,
// same cube dimensions. The amortization knob (`maxTilesPerFrame`) only
// changes *when* the work happens, never *what* the work is. A consumer
// that wants the legacy "one big stall" behavior sets
// `maxTilesPerFrame = std::numeric_limits<uint16_t>::max()` and gets a
// bit-identical bake in a single tick.
//
#include <cstddef>
#include <cstdint>
#include <vector>

#include "../math/Types.h"
#include "Atmosphere.h"
#include "RenderSchema.h"   // kEnvIrradianceSize / kEnvRadianceSize / kEnvRadianceMips

namespace mgfx::pbr {

// ─── Tile descriptor ────────────────────────────────────────────────────────
//
// One unit of bake work: a square (or edge-clipped) sub-rectangle of one
// face of one mip of one cube. The scheduler emits these in a stable
// order so unit tests can assert tile-by-tile reproducibility.
//
struct IBLBakeTile {
    enum class Cube : std::uint8_t {
        Irradiance = 0,
        Radiance   = 1,
    };
    Cube           cube;
    std::uint8_t   mip;        // 0 for irradiance; [0, kEnvRadianceMips) for radiance
    std::uint8_t   face;       // [0, 6)
    std::uint8_t   _pad{0};    // explicit pad keeps sizeof stable across compilers
    std::uint16_t  x0, y0;     // tile origin in pixels (face-local)
    std::uint16_t  x1, y1;     // tile end exclusive (clamped to face edge)
    std::uint16_t  samples;    // sample count this tile should use
    std::uint16_t  edge;       // face edge in pixels at this mip (for callers that
                               // would otherwise have to recompute it)
    float          roughness;  // 0.0f for irradiance; [0,1] across radiance mips
};

static_assert(sizeof(IBLBakeTile) == 20,
              "IBLBakeTile is in the hot path; layout must be reviewed if it grows");

// ─── Atmosphere fingerprint ─────────────────────────────────────────────────
//
// Compact 64-bit FNV-1a hash over a *quantized* view of `Atmosphere`.
// Quantization steps are deliberately coarse so floating-point noise
// (e.g. a sun-direction recompute that drifts the LSB) does not trigger
// a re-bake. The drift policy in `update()` interprets the difference:
//
//   * identical hash         → no work
//   * differs, |Δtints| tiny → soft drift: keep current plan, refresh tile
//                              roughness sampling against new atmosphere
//   * differs significantly  → hard drift: scrap pending plan, start fresh
//
struct IBLAtmosphereFingerprint {
    std::uint64_t hash = 0;

    bool operator==(const IBLAtmosphereFingerprint&) const noexcept = default;
};

// Quantized lighting inputs only: vignette does not affect sampleAtmosphere.
// This key deliberately treats sub-bucket input changes as equivalent.
IBLAtmosphereFingerprint fingerprint(const Atmosphere& a) noexcept;

// ─── Scheduler config ───────────────────────────────────────────────────────
//
// Tier knob: `maxTilesPerFrame` is the only field a quality preset
// should care about. The sample counts mirror the existing
// `kIrradianceSamples` / `kRadianceSamples` defaults in Engine_IBL.cpp —
// they are repeated here so the scheduler is self-contained for tests.
//
struct IBLBakeSchedulerConfig {
    std::uint16_t tilePixels        = 16;   // tile edge; small mips get a single tile
    std::uint16_t maxTilesPerFrame  = 8;    // 0 = pause; UINT16_MAX = drain in one tick
    std::uint16_t irradianceSamples = 64;
    std::uint16_t radianceSamples   = 32;

    // Soft-drift threshold: max-component absolute difference on any of
    // {horizonTint, zenithTint, groundTint} below which we treat the
    // atmosphere as "drifting" rather than "changed". Drifting plans are
    // continued (the in-flight tiles bake against the new atmosphere);
    // changed plans are restarted from the head of the work queue.
    float softDriftEpsilon = 0.02f;
};

// ─── Scheduler ──────────────────────────────────────────────────────────────
//
// State machine:
//
//   Idle       : no plan, no pending tiles. A new `update()` may transition
//                here → Baking if drift is detected.
//   Baking     : pending tiles in m_pending; popBatch emits them; commit
//                advances the done-counter.
//   SwapReady  : all tiles committed; engine should flip descriptors and
//                call consumeSwap() → returns to Idle.
//
// Concurrency: single-threaded. The engine ticks it once per frame.
//
class IBLBakeScheduler {
public:
    explicit IBLBakeScheduler(const IBLBakeSchedulerConfig& cfg = {}) noexcept;

    // Notify the scheduler of the current atmosphere. Returns true if a
    // new plan was started OR an existing plan was reseated against a
    // soft-drift atmosphere. Returns false if the call was a no-op.
    bool update(const Atmosphere& atmos) noexcept;

    // Pull up to min(maxTilesPerFrame, maxOut) tiles into `out`. Returns
    // the number of tiles written. The engine is responsible for baking
    // each tile and calling `commit()` when done — partial commits are
    // legal (you can pop 8 and commit 5; the remaining 3 stay pending).
    std::size_t popBatch(IBLBakeTile* out, std::size_t maxOut) noexcept;

    // Mark a previously-popped tile as completed. Idempotent on duplicate
    // commits (asserts in debug, ignored in release) so a retry from a
    // GPU-throttled frame doesn't double-advance the plan.
    void commit(const IBLBakeTile& tile) noexcept;

    // True when the active plan is fully committed. The engine should
    // issue a descriptor-set swap on its next frame and clear with
    // `consumeSwap()`.
    bool swapReady() const noexcept { return m_swapPending; }
    void consumeSwap() noexcept;

    // Cube-id tracking. When the engine swaps, the front cube is whichever
    // image just received the converged data; the *other* one becomes the
    // new write target on the next plan.
    std::uint8_t frontCubeId() const noexcept { return m_frontCube; }
    std::uint8_t backCubeId()  const noexcept { return std::uint8_t(1 - m_frontCube); }

    // Cheap accessor — current atmosphere the active plan was built against.
    // Engine_IBL.cpp's bake helpers should use *this* atmosphere when
    // computing per-pixel radiance, not the live one — soft-drift updates
    // mutate this in place so per-tile sampling stays self-consistent.
    const Atmosphere& planAtmosphere() const noexcept { return m_planAtmosphere; }

    // Diagnostics — printf tests assert on this; production logs may dump it.
    struct Stats {
        std::size_t pendingTiles   = 0;
        std::size_t totalTiles     = 0;
        std::size_t completedTiles = 0;
        std::uint32_t plansStarted = 0;
        std::uint32_t softDrifts   = 0;
        std::uint32_t hardDrifts   = 0;
        std::uint32_t swapsApplied = 0;
    };
    Stats stats() const noexcept {
        Stats s = m_stats;
        s.pendingTiles   = m_pending.size() - m_planCursor;
        s.totalTiles     = m_pending.size();
        s.completedTiles = m_planDone;
        return s;
    }

    // Test/inspection helper — returns the size the next full bake plan
    // would have, given current cube-size constants and `cfg.tilePixels`.
    static std::size_t computePlanSize(std::uint16_t tilePixels) noexcept;

private:
    void buildPlan(const Atmosphere& atmos) noexcept;

    IBLBakeSchedulerConfig    m_cfg{};
    Atmosphere                m_planAtmosphere{};
    IBLAtmosphereFingerprint  m_lastFingerprint{};
    std::vector<IBLBakeTile>  m_pending{};        // current plan's queue
    std::size_t               m_planCursor = 0;   // index of next tile to pop
    std::size_t               m_planDone   = 0;   // # commits since plan start
    bool                      m_swapPending = false;
    std::uint8_t              m_frontCube = 0;    // which physical cube is "live"
    Stats                     m_stats{};
};

}  // namespace mgfx::pbr

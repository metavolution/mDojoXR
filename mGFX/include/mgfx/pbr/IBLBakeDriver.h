#pragma once
//
// mgfx/pbr/IBLBakeDriver.h — per-frame amortization layer over IBLBakeScheduler
//
// ─────────────────────────────────────────────────────────────────────────────
// MENTAL MODEL — what the driver adds on top of the scheduler
// ─────────────────────────────────────────────────────────────────────────────
//
// `IBLBakeScheduler` is intentionally cadence-agnostic: it emits canonical
// tiles up to `maxTilesPerFrame` per pop, and that's the only knob it
// exposes. That knob is too blunt for a real-time renderer:
//
//   * On boot the renderer has *no* IBL — it needs the cube to converge
//     fast. A small fixed budget would render with no reflections for
//     many frames.
//   * Once a cube is live, the renderer is already showing valid
//     results. A subsequent atmosphere drift just needs to refresh the
//     cube progressively — a much smaller budget keeps the frame quiet.
//   * If a cold-start bake somehow drags on (slow CPU, small budget,
//     huge plan) the user should never see an indefinite no-IBL render.
//     The driver guarantees convergence in a bounded number of frames.
//
// `IBLBakeDriver` wraps the scheduler with a tiny phase machine that
// shapes the per-frame tile budget:
//
//                ┌───────────┐  first plan emitted
//   construct ──►│   Idle    │ ─────────────────────────┐
//                └─────▲─────┘                          │
//                      │ all plans consumed              ▼
//                      │                            ┌─────────┐
//                      │                            │  Cold   │  budget = coldBudget
//                      │                            └────┬────┘  (or UINT16_MAX after
//                      │                                 │       coldEscalationFrames)
//                      │           first consumeSwap()    │
//                      │  ┌──────────────────────────────┘
//                      │  ▼
//                      ┌─────────┐
//                      │  Warm   │  budget = warmBudget
//                      └────┬────┘
//                           │ atmosphere drift
//                           └── stays Warm; new plan paced gently
//
// The resource owner calls noteUsableCube after a completed boot upload, or
// consumeSwap after an accepted incremental upload. Later plans use Warm pacing;
// Idle still applies when there is no pending plan.
//
// ─────────────────────────────────────────────────────────────────────────────
// CONTRACT
// ─────────────────────────────────────────────────────────────────────────────
//
//   IBLBakeDriver driver{cfg};
//   // Each engine frame:
//   IBLBakeTile  tiles[64];
//   const auto status = driver.tick(currentAtmos, tiles, 64);
//   for (size_t i = 0; i < status.tilesReleased; ++i) {
//       bakeTileToBackCube(tiles[i]);          // engine-side, GPU upload
//       driver.commit(tiles[i]);
//   }
//   if (status.swapReady) {
//       flipBackToFront();                      // engine-side, descriptor flip
//       driver.consumeSwap();
//   }
//
// The caller MUST commit every released tile this same tick (the scheduler
// is single-threaded). `tick()` never blocks; if the caller hands it a
// `maxOut` smaller than the phase budget, the unreleased tiles roll over
// to the next tick.
//
// ─────────────────────────────────────────────────────────────────────────────
// SENTINEL DISCIPLINE (P1)
// ─────────────────────────────────────────────────────────────────────────────
//
// `IBLBakeDriverConfig{}` is a sane default for an interactive renderer.
// To get the legacy one-shot stall behavior identical to today's
// `Engine::bakeEnvCubes`, set `coldBudget = UINT16_MAX` and
// `warmBudget = UINT16_MAX`; the driver becomes a thin pass-through and
// `tick()` drains the whole plan in one call. This is verified in
// tests/test_ibl_bake_driver.cpp.
//
// Determinism (P11): same Atmosphere sequence + same config + same
// per-tick `maxOut` produces the same tile-emission sequence. The driver
// adds no hidden state beyond what the tests assert.
//
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

#include "Atmosphere.h"
#include "IBLBakeScheduler.h"

namespace mgfx::pbr {

// ─── Driver config ──────────────────────────────────────────────────────────
//
// `coldBudget` / `warmBudget` are the per-tick tile budgets. UINT16_MAX
// means "drain whatever is pending in one tick". `coldEscalationFrames`
// is the cold-start safety net: after that many ticks of Cold-phase
// progress without a swap, the budget is forced to UINT16_MAX so the
// renderer never sits without IBL indefinitely.
//
// `scheduler` is forwarded to the underlying IBLBakeScheduler, with one
// driver-managed override: `scheduler.maxTilesPerFrame` is set to
// UINT16_MAX at construction so the driver alone gates throughput. (If
// you let the scheduler also clamp, two separate budget sources would
// fight — making phase logic hard to reason about.)
//
struct IBLBakeDriverConfig {
    std::uint16_t coldBudget             = 64;
    std::uint16_t warmBudget             = 8;
    std::uint16_t coldEscalationFrames   = 16;
    IBLBakeSchedulerConfig scheduler{};
};

enum class IBLBakeDriverPhase : std::uint8_t {
    Idle = 0,   // No plan in flight; tick() releases zero tiles.
    Cold,       // First plan since construction; no cube has ever been live.
    Warm,       // A cube has been swapped in; current plan is a refresh.
};

// Snapshot returned from each tick. Cheap to copy; carries everything
// the engine needs to decide what to do this frame.
//
// `swapReady` semantics: tick() returns *before* the caller commits this
// frame's released tiles, so the swap flag in tick()'s return reports
// the *start-of-tick* scheduler state — i.e. "the previous frame's bake
// was still pending a swap". After the caller's commit loop, the live
// flag is reflected in `driver.lastStatus().swapReady` (commit() updates
// it). The natural engine flow is therefore:
//
//   const auto s = drv.tick(...);        // start-of-tick snapshot
//   for (...) drv.commit(...);            // bake + commit released tiles
//   if (drv.lastStatus().swapReady) {     // post-commit; plan-just-closed
//       flipDescriptors();
//       drv.consumeSwap();
//   }
//
struct IBLBakeDriverStatus {
    IBLBakeDriverPhase phase           = IBLBakeDriverPhase::Idle;
    std::size_t        tilesReleased   = 0;     // popped this tick
    bool               swapReady       = false; // see semantics note above
    bool               planRetargeted  = false; // scheduler.update() returned true
    std::uint8_t       frontCubeId     = 0;     // which physical cube is "live"
    std::uint16_t      effectiveBudget = 0;     // budget used this tick (post-escalation)
    std::uint32_t      framesInCold    = 0;     // monotonic; resets on first consumeSwap
};

// ─── Driver ─────────────────────────────────────────────────────────────────
//
// Single-threaded; the engine ticks it once per frame.
//
class IBLBakeDriver {
public:
    explicit IBLBakeDriver(IBLBakeDriverConfig cfg = {}) noexcept;

    // Per-frame entry. Applies atmosphere drift through the scheduler,
    // selects a phase + budget, and pops min(budget, maxOut, pending)
    // tiles into `out`. The caller must bake and commit every tile
    // returned this tick.
    IBLBakeDriverStatus tick(const Atmosphere& atmos,
                              IBLBakeTile* out, std::size_t maxOut) noexcept;

    // Mark a previously-released tile as completed. Direct passthrough
    // to the underlying scheduler.
    void commit(const IBLBakeTile& tile) noexcept;

    // Acknowledge the ready candidate after the owner accepts its upload/swap.
    // In-place cube uploads need no descriptor flip. Does nothing if not ready.
    void consumeSwap() noexcept;

    // The resource owner may already have usable lighting from a synchronous
    // boot upload. Availability selects Warm pacing without inventing a swap.
    void noteUsableCube() noexcept;

    // Read-only access for diagnostics / HUD. Do not mutate scheduler
    // state through this handle — the driver owns budget gating.
    const IBLBakeScheduler&    scheduler() const noexcept { return m_sched; }
    const IBLBakeDriverConfig& config()    const noexcept { return m_cfg;   }

    // Last status (zero-cost telemetry between ticks).
    const IBLBakeDriverStatus& lastStatus() const noexcept { return m_lastStatus; }

    // ─── One-shot synchronous bake ─────────────────────────────────────────
    //
    // Drives a full bake plan to completion in a single call. Equivalent
    // to constructing a driver with saturated budgets, ticking once,
    // baking + committing every tile, and consuming the swap. This is
    // the pattern Engine::bakeEnvCubes uses on the boot path — it
    // collapses the ~20-line scheduler ceremony into one call so the
    // engine code reads as "what we bake", not "how we iterate".
    //
    // The caller supplies a `bakeFn` invoked for each tile in canonical
    // plan order (irradiance face-major, then radiance mip-major /
    // face-minor). Signature:
    //
    //     void bakeFn(const IBLBakeTile& tile, const Atmosphere& planAtm);
    //
    // `planAtm` is `scheduler().planAtmosphere()` — use it (not the
    // upstream `atmos`) for per-pixel sampling so soft-drift updates
    // remain self-consistent (irrelevant on this synchronous path, but
    // the contract stays correct if the helper is ever reused
    // mid-amortization).
    //
    // Saturation policy: this call mutates the supplied `schedCfg` to
    // set `maxTilesPerFrame = UINT16_MAX` and forces driver budgets +
    // `coldEscalationFrames = 0` so the entire plan drains in one tick
    // regardless of upstream config — sentinel discipline (P1) makes
    // this a bit-identical replacement for the legacy direct-scheduler
    // loop. Tested in tests/test_ibl_bake_driver.cpp `test_oneshot_helper`.
    //
    template<class BakeFn>
    static void oneShot(const Atmosphere& atmos,
                         IBLBakeSchedulerConfig schedCfg,
                         BakeFn&& bakeFn) {
        // Saturate every budget gate so a single tick drains the plan.
        // The driver and scheduler each have their own cap; both must
        // be open for one-shot semantics.
        constexpr std::uint16_t kMax = std::numeric_limits<std::uint16_t>::max();
        schedCfg.maxTilesPerFrame = kMax;

        IBLBakeDriverConfig dcfg;
        dcfg.scheduler            = schedCfg;
        dcfg.coldBudget           = kMax;
        dcfg.warmBudget           = kMax;   // safe even if a future caller
                                            // reuses the same helper post-swap
        dcfg.coldEscalationFrames = 0;      // force eager from tick #1

        IBLBakeDriver drv{dcfg};
        const std::size_t expected =
            IBLBakeScheduler::computePlanSize(schedCfg.tilePixels);

        std::vector<IBLBakeTile> tiles(expected);
        const auto status = drv.tick(atmos, tiles.data(), tiles.size());
        assert(status.tilesReleased == expected &&
               "oneShot: full plan must drain in one tick (saturated budgets)");

        const Atmosphere& planAtm = drv.scheduler().planAtmosphere();
        for (std::size_t i = 0; i < status.tilesReleased; ++i) {
            std::forward<BakeFn>(bakeFn)(tiles[i], planAtm);
            drv.commit(tiles[i]);
        }
        assert(drv.lastStatus().swapReady &&
               "oneShot: every commit landed → plan must be SwapReady");
        drv.consumeSwap();
    }

private:
    IBLBakeDriverConfig m_cfg{};
    IBLBakeScheduler    m_sched;
    bool                m_haveBakedCube = false;
    std::uint32_t       m_framesInCold  = 0;
    IBLBakeDriverStatus m_lastStatus{};
};

}  // namespace mgfx::pbr

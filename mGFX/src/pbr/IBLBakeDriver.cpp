//
// mgfx/pbr/IBLBakeDriver.cpp — implementation
//
// See IBLBakeDriver.h for the contract and mental model. This TU is
// thin on purpose — all heavy lifting (drift detection, plan layout,
// commit accounting) lives in IBLBakeScheduler. The driver only:
//
//   1. Hardcodes scheduler.maxTilesPerFrame = UINT16_MAX so the driver
//      alone gates throughput (single-source budget).
//   2. Picks a phase (Idle / Cold / Warm) from scheduler state +
//      a single bool: "has the resource owner established usable lighting?"
//   3. Picks a budget for the chosen phase, with cold-start escalation
//      as a hard convergence bound.
//
#include "mgfx/pbr/IBLBakeDriver.h"

#include <algorithm>
#include <limits>

namespace mgfx::pbr {

namespace {

// Force the scheduler to release on demand — the driver's per-tick cap
// (via popBatch's maxOut argument) is the only budget gate.
IBLBakeSchedulerConfig overrideMaxTiles(IBLBakeSchedulerConfig cfg) noexcept {
    cfg.maxTilesPerFrame = std::numeric_limits<std::uint16_t>::max();
    return cfg;
}

std::uint16_t pickBudget(const IBLBakeDriverConfig& cfg,
                          IBLBakeDriverPhase phase,
                          std::uint32_t framesInCold) noexcept {
    switch (phase) {
        case IBLBakeDriverPhase::Idle:
            return 0;
        case IBLBakeDriverPhase::Warm:
            return cfg.warmBudget;
        case IBLBakeDriverPhase::Cold:
            // Cold-start safety net: once we've spent the configured
            // ramp window without converging, force a one-tick drain.
            // Using `>=` so coldEscalationFrames=0 means "always drain
            // immediately" — useful for an explicit eager mode.
            if (framesInCold >= cfg.coldEscalationFrames) {
                return std::numeric_limits<std::uint16_t>::max();
            }
            return cfg.coldBudget;
    }
    return 0;
}

}  // namespace

IBLBakeDriver::IBLBakeDriver(IBLBakeDriverConfig cfg) noexcept
    : m_cfg(cfg),
      m_sched(overrideMaxTiles(cfg.scheduler)) {
    // Keep the *visible* config faithful to what the user passed — the
    // driver-managed override only affects the scheduler instance.
    // Diagnostic readers of `config().scheduler.maxTilesPerFrame` see
    // the user's intent, not our internal tweak.
}

IBLBakeDriverStatus IBLBakeDriver::tick(const Atmosphere& atmos,
                                          IBLBakeTile* out,
                                          std::size_t maxOut) noexcept {
    IBLBakeDriverStatus status{};

    // 1. Apply drift / start a new plan. `update` returns true on a real
    //    change (start, soft drift, or hard drift); false on a no-op.
    status.planRetargeted = m_sched.update(atmos);

    // 2. Decide phase. A plan is "in flight" when there are pending
    //    tiles to pop OR a swap is queued. Otherwise → Idle.
    const auto sstats = m_sched.stats();
    const bool planInFlight = sstats.pendingTiles > 0 || m_sched.swapReady();
    IBLBakeDriverPhase phase;
    if (!planInFlight) {
        phase = IBLBakeDriverPhase::Idle;
    } else {
        phase = m_haveBakedCube ? IBLBakeDriverPhase::Warm
                                 : IBLBakeDriverPhase::Cold;
    }

    // 3. Track cold-frame age. We only count ticks where we're actively
    //    in Cold AND there's still pending work — once we're SwapReady
    //    the caller is one consumeSwap() away from Warm and there's no
    //    point escalating further.
    if (phase == IBLBakeDriverPhase::Cold && sstats.pendingTiles > 0) {
        ++m_framesInCold;
    }

    // 4. Pick the per-tick budget and pop tiles up to min(budget, maxOut).
    const std::uint16_t budget = pickBudget(m_cfg, phase, m_framesInCold);
    const std::size_t cap = std::min(static_cast<std::size_t>(budget), maxOut);
    const std::size_t n = (cap > 0 && out != nullptr) ? m_sched.popBatch(out, cap)
                                                       : 0;

    status.phase           = phase;
    status.tilesReleased   = n;
    status.swapReady       = m_sched.swapReady();
    status.frontCubeId     = m_sched.frontCubeId();
    status.effectiveBudget = budget;
    status.framesInCold    = m_framesInCold;

    m_lastStatus = status;
    return status;
}

void IBLBakeDriver::commit(const IBLBakeTile& tile) noexcept {
    m_sched.commit(tile);
    // Keep lastStatus.swapReady current. The status returned from tick()
    // is captured *before* the caller commits this frame's tiles, so it
    // can't observe the final commit closing out the plan. After the
    // caller's commit loop, `lastStatus().swapReady` accurately reports
    // "you should consumeSwap before the next tick."
    m_lastStatus.swapReady = m_sched.swapReady();
}

void IBLBakeDriver::consumeSwap() noexcept {
    if (!m_sched.swapReady()) return;
    m_sched.consumeSwap();
    noteUsableCube();
    m_lastStatus.swapReady = false;
    m_lastStatus.frontCubeId = m_sched.frontCubeId();
}

void IBLBakeDriver::noteUsableCube() noexcept {
    m_haveBakedCube = true;
    m_framesInCold  = 0;
}

}  // namespace mgfx::pbr

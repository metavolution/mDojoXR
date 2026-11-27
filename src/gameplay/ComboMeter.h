#pragma once

// ComboMeter — the shared "flow combo" timer.
//
// A flow combo rewards sustained clean play: every scoring beat (a target cut, a
// bolt deflection, a drone kill) extends the chain and refills a countdown;
// letting the countdown lapse — or taking a hit — breaks it. It is *derived
// feedback*, not recorder truth, so it deliberately lives outside CombatArena.
// Both game systems keep one — BasicGameSystem (free-play) and the MeTaImmOrTaL
// campaign — which is what makes this a genuine universal component (two real
// consumers) rather than a speculative abstraction.
//
// The mechanic is a tiny state machine over three numbers:
//
//     extend()  ─▶  combo += by,  timer = kTimeoutSeconds
//     tick(dt)  ─▶  timer -= dt;  timer ≤ 0 ⇒ combo = 0   (chain lapses)
//     break()   ─▶  combo = 0,    timer = 0               (chain snapped)
//
// `best` only ever ratchets upward, so a session's peak chain survives a lapse.
//
// Determinism: pure integer/float state advanced by dt, so a tracking replay
// reproduces the same chain — no RNG, no wall-clock.

#include <algorithm>
#include <cstdint>

namespace mdojo {

class ComboMeter {
public:
    // A chain lapses after this many seconds without a scoring beat.
    static constexpr float kTimeoutSeconds = 3.0f;

    // Advance the lapse countdown once per frame, *before* scoring. A chain that
    // runs out of time drops to zero; the best-ever chain is never lost.
    void tick(float dt) {
        if (m_combo == 0) return;
        m_timer -= dt;
        if (m_timer <= 0.0f) {
            m_combo = 0;
            m_timer = 0.0f;
        }
    }

    // Register `by` scoring beats: grow the chain and refill the countdown. If
    // the timer already lapsed this frame (tick zeroed it, or a beat landed on
    // the exact expiry), the chain restarts cleanly from these beats.
    void extend(uint32_t by = 1) {
        if (m_timer <= 0.0f) m_combo = 0;
        m_combo += by;
        m_best   = std::max(m_best, m_combo);
        m_timer  = kTimeoutSeconds;
    }

    // A hit snaps the chain immediately (best is kept).
    void breakChain() {
        m_combo = 0;
        m_timer = 0.0f;
    }

    uint32_t value() const { return m_combo; }  // current chain length
    uint32_t best() const { return m_best; }    // peak chain this session

private:
    uint32_t m_combo = 0;
    uint32_t m_best  = 0;
    float    m_timer = 0.0f;  // seconds left before the chain lapses
};

}  // namespace mdojo

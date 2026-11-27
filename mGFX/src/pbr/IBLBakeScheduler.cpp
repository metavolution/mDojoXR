//
// mgfx/pbr/IBLBakeScheduler.cpp — implementation
//
// See IBLBakeScheduler.h for the contract and mental model. This TU
// owns three pieces:
//
//   1. fingerprint() — quantize-then-FNV1a hash over Atmosphere fields.
//   2. buildPlan()   — emit the canonical tile order (irradiance face-major,
//                      then radiance mip-major / face-minor — matches
//                      Engine::bakeEnvCubes' staging-buffer layout so an
//                      engine-side bake can reuse the same per-tile math).
//   3. update()      — drift policy: identical / soft / hard.
//
// Educational comments (P8) earn their place where the *why* is non-
// obvious. Anything that's just "loop over faces" gets no comment.
//
#include "mgfx/pbr/IBLBakeScheduler.h"

#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstring>

namespace mgfx::pbr {

namespace {

// FNV-1a 64-bit. Tiny, deterministic, keyless — exactly what a fingerprint
// needs. We only fold quantized integer state in, so hash values are
// platform-independent.
constexpr std::uint64_t kFnvOffset = 0xcbf29ce484222325ULL;
constexpr std::uint64_t kFnvPrime  = 0x00000100000001B3ULL;

inline std::uint64_t fnvFold(std::uint64_t h, std::uint64_t v) noexcept {
    h ^= v;
    h *= kFnvPrime;
    return h;
}

// Quantize a [-bound, bound] float to a signed integer with `step`-sized
// buckets. Coarse on purpose: jitter below `step` in any tint or scalar
// is treated as identical for fingerprinting purposes, while drift policy
// in update() handles the *magnitude* of change directly off the raw
// Atmosphere — fingerprint inequality only signals "look closer".
inline std::int32_t qFloat(float v, float step) noexcept {
    return static_cast<std::int32_t>(std::lround(v / step));
}

inline std::uint64_t bitsOf(std::int32_t v) noexcept {
    // Sign-extend through uint32_t to keep the upper 32 bits zeroed
    // before folding — otherwise negative values pollute the high half
    // of the hash with sign-bits and reduce collision distance.
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(v));
}

// Tile-count math. Irradiance: 6 faces × ceil(edge/T)² tiles, single mip.
// Radiance: same per face/mip but iterated over kEnvRadianceMips, with
// face edge halving each level (clamped to ≥1 so the smallest mips
// produce one trivial tile rather than zero).
std::size_t tilesPerFace(std::uint32_t edge, std::uint16_t tile) noexcept {
    if (tile == 0) return 0;
    const std::uint32_t cols = (edge + tile - 1) / tile;
    return static_cast<std::size_t>(cols) * cols;
}

// Map (mip, mipCount) → roughness in [0, 1]. Mirrors the convention in
// Engine_IBL.cpp::bakeEnvCubes (mip 0 = mirror, mip N-1 = roughest). When
// `mipCount == 1` we keep roughness 0 — the mirror lookup branch in
// `bakeRadianceForDirection` is the right answer.
inline float mipRoughness(std::uint32_t mip, std::uint32_t mipCount) noexcept {
    return (mipCount > 1)
        ? static_cast<float>(mip) / static_cast<float>(mipCount - 1)
        : 0.0f;
}

}  // namespace

// ─── Fingerprint ────────────────────────────────────────────────────────────

IBLAtmosphereFingerprint fingerprint(const Atmosphere& a) noexcept {
    // Quantization steps were picked by eyeball:
    //   * tints: 1/64 unit — perceptually below a JND in linear sRGB
    //   * worldRadiance: 1/16 — picks up exposure changes, ignores noise
    //   * pulse: 1/32 — used by celestial twinkle, low-frequency anyway
    // Vignette is post-processing intent and is not sampled by the integrators.
    // Keep it outside the lighting key so display-only changes cost no bake.
    //   * starDensity, starBrightness, twinkleRate: 1/32
    //   * auroraStrength, auroraBandWidth: 1/32; tints 1/64
    //   * galacticStrength: 1/32; tint 1/64; bandNormal 1/64 per axis
    constexpr float kTintStep    = 1.0f / 64.0f;
    constexpr float kRadStep     = 1.0f / 16.0f;
    constexpr float kSmallStep   = 1.0f / 32.0f;

    std::uint64_t h = kFnvOffset;
    auto foldVec3 = [&](const math::vec3& v, float step) noexcept {
        h = fnvFold(h, bitsOf(qFloat(v.x, step)));
        h = fnvFold(h, bitsOf(qFloat(v.y, step)));
        h = fnvFold(h, bitsOf(qFloat(v.z, step)));
    };
    auto foldFloat = [&](float v, float step) noexcept {
        h = fnvFold(h, bitsOf(qFloat(v, step)));
    };

    foldVec3(a.horizonTint,        kTintStep);
    foldVec3(a.zenithTint,         kTintStep);
    foldVec3(a.groundTint,         kTintStep);
    foldFloat(a.worldRadiance,     kRadStep);
    foldFloat(a.pulse,             kSmallStep);

    foldFloat(a.starDensity,       kSmallStep);
    foldFloat(a.starBrightness,    kSmallStep);
    foldFloat(a.starTwinkleRate,   kSmallStep);

    foldFloat(a.auroraStrength,    kSmallStep);
    foldVec3(a.auroraTint,         kTintStep);
    foldFloat(a.auroraBandWidth,   kSmallStep);

    foldFloat(a.galacticStrength,  kSmallStep);
    foldVec3(a.galacticTint,       kTintStep);
    foldVec3(a.galacticBandNormal, kTintStep);

    return { h };
}

// ─── Plan size (test/inspection helper) ─────────────────────────────────────

std::size_t IBLBakeScheduler::computePlanSize(std::uint16_t tilePixels) noexcept {
    if (tilePixels == 0) return 0;
    std::size_t total = 6 * tilesPerFace(kEnvIrradianceSize, tilePixels);
    for (std::uint32_t mip = 0; mip < kEnvRadianceMips; ++mip) {
        const std::uint32_t edge = std::max(1u, kEnvRadianceSize >> mip);
        total += 6 * tilesPerFace(edge, tilePixels);
    }
    return total;
}

// ─── Scheduler ──────────────────────────────────────────────────────────────

IBLBakeScheduler::IBLBakeScheduler(const IBLBakeSchedulerConfig& cfg) noexcept
    : m_cfg(cfg) {
    // Reserve up front — the worst-case plan size is bounded by
    // computePlanSize(), so we never reallocate mid-bake. Eliminates
    // a class of latency spike from std::vector growth.
    m_pending.reserve(computePlanSize(cfg.tilePixels));
}

void IBLBakeScheduler::buildPlan(const Atmosphere& atmos) noexcept {
    m_pending.clear();
    m_planCursor = 0;
    m_planDone   = 0;
    m_planAtmosphere  = atmos;
    m_lastFingerprint = fingerprint(atmos);

    const std::uint16_t tile = m_cfg.tilePixels;
    if (tile == 0) return;   // pathological config — no work

    // 1. Irradiance: face-major, then row-major within face. Single mip.
    for (std::uint8_t face = 0; face < 6; ++face) {
        for (std::uint32_t y0 = 0; y0 < kEnvIrradianceSize; y0 += tile) {
            const std::uint32_t y1 = std::min<std::uint32_t>(y0 + tile, kEnvIrradianceSize);
            for (std::uint32_t x0 = 0; x0 < kEnvIrradianceSize; x0 += tile) {
                const std::uint32_t x1 = std::min<std::uint32_t>(x0 + tile, kEnvIrradianceSize);
                m_pending.push_back(IBLBakeTile{
                    /*cube*/      IBLBakeTile::Cube::Irradiance,
                    /*mip*/       0,
                    /*face*/      face,
                    /*_pad*/      0,
                    /*x0*/        static_cast<std::uint16_t>(x0),
                    /*y0*/        static_cast<std::uint16_t>(y0),
                    /*x1*/        static_cast<std::uint16_t>(x1),
                    /*y1*/        static_cast<std::uint16_t>(y1),
                    /*samples*/   m_cfg.irradianceSamples,
                    /*edge*/      static_cast<std::uint16_t>(kEnvIrradianceSize),
                    /*roughness*/ 0.0f,
                });
            }
        }
    }

    // 2. Radiance: mip-major / face-major / row-major. Mip-major is
    //    intentional — it lets the engine drop the topmost (mirror) mip
    //    in immediately, which is what reflections care about most. The
    //    rougher mips are visually low-frequency, so finishing them late
    //    is much less perceptible.
    for (std::uint32_t mip = 0; mip < kEnvRadianceMips; ++mip) {
        const std::uint32_t edge = std::max(1u, kEnvRadianceSize >> mip);
        const float        rough = mipRoughness(mip, kEnvRadianceMips);
        for (std::uint8_t face = 0; face < 6; ++face) {
            for (std::uint32_t y0 = 0; y0 < edge; y0 += tile) {
                const std::uint32_t y1 = std::min(y0 + tile, edge);
                for (std::uint32_t x0 = 0; x0 < edge; x0 += tile) {
                    const std::uint32_t x1 = std::min(x0 + tile, edge);
                    m_pending.push_back(IBLBakeTile{
                        /*cube*/      IBLBakeTile::Cube::Radiance,
                        /*mip*/       static_cast<std::uint8_t>(mip),
                        /*face*/      face,
                        /*_pad*/      0,
                        /*x0*/        static_cast<std::uint16_t>(x0),
                        /*y0*/        static_cast<std::uint16_t>(y0),
                        /*x1*/        static_cast<std::uint16_t>(x1),
                        /*y1*/        static_cast<std::uint16_t>(y1),
                        /*samples*/   m_cfg.radianceSamples,
                        /*edge*/      static_cast<std::uint16_t>(edge),
                        /*roughness*/ rough,
                    });
                }
            }
        }
    }

    ++m_stats.plansStarted;
}

bool IBLBakeScheduler::update(const Atmosphere& atmos) noexcept {
    const IBLAtmosphereFingerprint fp = fingerprint(atmos);

    // First-ever update — always builds the initial plan.
    if (m_stats.plansStarted == 0) {
        buildPlan(atmos);
        return true;
    }

    // Identical input does not retarget an active plan either. Its tile queue
    // remains intact and the driver may continue draining it normally.
    if (fp == m_lastFingerprint) {
        return false;
    }

    // Soft drift: fingerprint differs but every tint component is within
    // softDriftEpsilon of the plan-anchored atmosphere. We keep the
    // pending tile list intact (positions, samples, roughness all still
    // valid) and just retarget the per-pixel sky lookup against the new
    // atmosphere by mutating m_planAtmosphere. Cheap and avoids the
    // sawtooth where a slow time-of-day animation forces a full restart
    // every fingerprint quantum.
    auto maxAbsDelta = [](const math::vec3& a, const math::vec3& b) noexcept {
        const math::vec3 d = a - b;
        return std::max({ std::abs(d.x), std::abs(d.y), std::abs(d.z) });
    };
    const float drift = std::max({
        maxAbsDelta(atmos.horizonTint, m_planAtmosphere.horizonTint),
        maxAbsDelta(atmos.zenithTint,  m_planAtmosphere.zenithTint),
        maxAbsDelta(atmos.groundTint,  m_planAtmosphere.groundTint),
    });

    if (!m_pending.empty() && drift <= m_cfg.softDriftEpsilon) {
        // Soft-drift: refresh the working atmosphere; un-popped tiles
        // will sample against the new one. Tiles already popped (in the
        // engine's hands but not yet committed) will use the *previous*
        // atmosphere — slight inconsistency, but bounded to one frame
        // and visually masked by the swap-on-completion model. Better
        // than scrapping work.
        m_planAtmosphere  = atmos;
        m_lastFingerprint = fp;
        ++m_stats.softDrifts;
        return true;
    }

    // Hard drift (or finished plan + new atmosphere): start fresh. If a
    // swap was pending, the engine still gets to apply it on its next
    // frame — the next plan targets the new back cube, so we don't lose
    // the work that just converged.
    ++m_stats.hardDrifts;
    buildPlan(atmos);
    return true;
}

std::size_t IBLBakeScheduler::popBatch(IBLBakeTile* out, std::size_t maxOut) noexcept {
    if (!out || maxOut == 0) return 0;
    if (m_swapPending) return 0;   // no new tiles until the engine swaps

    const std::size_t budget    = std::min<std::size_t>(maxOut, m_cfg.maxTilesPerFrame);
    const std::size_t available = m_pending.size() - m_planCursor;
    const std::size_t n         = std::min(budget, available);

    if (n == 0) return 0;

    std::memcpy(out, m_pending.data() + m_planCursor, n * sizeof(IBLBakeTile));
    m_planCursor += n;
    return n;
}

void IBLBakeScheduler::commit(const IBLBakeTile& tile) noexcept {
    (void)tile;   // Identity is by position in the queue (FIFO, single-threaded).
                  // We could verify tile.cube/mip/face match what we expect at
                  // m_planDone, but that adds an O(1) compare per commit and
                  // a same-tile retry pattern (engine throttles, replays the
                  // same tile) is uncommon enough that asserting is the wrong
                  // posture. If it ever matters, a debug-only verifier can be
                  // added without changing the contract.
    if (m_planDone >= m_pending.size()) {
        // Over-commit guard. In a correctly-driven engine this is unreachable;
        // in a misdriven one we'd rather no-op than overflow counters.
        return;
    }
    ++m_planDone;
    if (m_planDone == m_pending.size()) {
        m_swapPending = true;
    }
}

void IBLBakeScheduler::consumeSwap() noexcept {
    if (!m_swapPending) return;
    m_swapPending = false;
    m_frontCube   = std::uint8_t(1 - m_frontCube);
    ++m_stats.swapsApplied;
    // Plan is fully consumed; clear the queue so the next update() that
    // detects identity correctly returns "idle no-op" (m_pending empty
    // is part of the identity precondition).
    m_pending.clear();
    m_planCursor = 0;
    m_planDone   = 0;
}

}  // namespace mgfx::pbr

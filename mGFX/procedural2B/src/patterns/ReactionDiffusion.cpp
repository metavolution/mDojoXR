#include "mgfx/procedural2B/patterns/ReactionDiffusion.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <future>
#include <stdexcept>
#include <utility>

namespace mgfx::procedural2B::patterns {

namespace {

void applyPresetRates(GrayScottPreset preset, float& feed, float& kill) noexcept {
    switch (preset) {
        case GrayScottPreset::Coral:
            feed = 0.0545f;
            kill = 0.0620f;
            break;
        case GrayScottPreset::Lichen:
            feed = 0.0370f;
            kill = 0.0600f;
            break;
        case GrayScottPreset::MitosisSpots:
            feed = 0.0367f;
            kill = 0.0649f;
            break;
        case GrayScottPreset::LabyrinthMaze:
            feed = 0.0290f;
            kill = 0.0570f;
            break;
        case GrayScottPreset::BioluminescentVeins:
            feed = 0.0580f;
            kill = 0.0650f;
            break;
        case GrayScottPreset::Custom:
        default:
            break;
    }
}

[[nodiscard]] constexpr std::uint32_t wrapCoord(std::int32_t c, std::uint32_t dim) noexcept {
    const auto d = static_cast<std::int32_t>(dim);
    const std::int32_t m = c % d;
    return static_cast<std::uint32_t>(m < 0 ? m + d : m);
}

} // namespace

ReactionDiffusionSample ReactionDiffusionField::samplePeriodic(const math::vec2& uv) const noexcept {
    ReactionDiffusionSample out{};
    const std::size_t required = static_cast<std::size_t>(width) * height;
    if (width == 0u || height == 0u || v.size() < required || u.size() < required) {
        return out;
    }

    const float uWrap = uv.x - std::floor(uv.x);
    const float vWrap = uv.y - std::floor(uv.y);

    const float fx = uWrap * static_cast<float>(width) - 0.5f;
    const float fy = vWrap * static_cast<float>(height) - 0.5f;
    const auto ix0 = static_cast<std::int32_t>(std::floor(fx));
    const auto iy0 = static_cast<std::int32_t>(std::floor(fy));
    const float tx = fx - static_cast<float>(ix0);
    const float ty = fy - static_cast<float>(iy0);

    const std::uint32_t x0 = wrapCoord(ix0, width);
    const std::uint32_t x1 = wrapCoord(ix0 + 1, width);
    const std::uint32_t y0 = wrapCoord(iy0, height);
    const std::uint32_t y1 = wrapCoord(iy0 + 1, height);

    auto at = [&](std::uint32_t x, std::uint32_t y) noexcept -> std::size_t {
        return static_cast<std::size_t>(y) * width + x;
    };

    const float v00 = v[at(x0, y0)];
    const float v10 = v[at(x1, y0)];
    const float v01 = v[at(x0, y1)];
    const float v11 = v[at(x1, y1)];

    const float u00 = u[at(x0, y0)];
    const float u10 = u[at(x1, y0)];
    const float u01 = u[at(x0, y1)];
    const float u11 = u[at(x1, y1)];

    const float vx0 = v00 + (v10 - v00) * tx;
    const float vx1 = v01 + (v11 - v01) * tx;
    out.vRaw = vx0 + (vx1 - vx0) * ty;
    out.uRaw = (u00 + (u10 - u00) * tx) * (1.0f - ty) +
               (u01 + (u11 - u01) * tx) * ty;

    const float invRange = (vMax - vMin) > 1.0e-6f ? (1.0f / (vMax - vMin)) : 1.0f;
    out.vNormalized = std::clamp((out.vRaw - vMin) * invRange, 0.0f, 1.0f);

    const float dvdx = ((v10 - v00) * (1.0f - ty) + (v11 - v01) * ty) *
                       static_cast<float>(width) * invRange;
    const float dvdy = ((v01 - v00) * (1.0f - tx) + (v11 - v10) * tx) *
                       static_cast<float>(height) * invRange;
    out.gradient = {dvdx, dvdy};
    return out;
}

ReactionDiffusionField solveReactionDiffusion(
    const ReactionDiffusionParams& params,
    const SeedTree& seed,
    core::TaskGraph* optionalTaskGraph) {
    if (params.width > 512 || params.height > 512 || params.steps > 4096 ||
        params.seedPatchCount > 1024 || params.seedPatchRadiusTexels > 64 ||
        static_cast<std::uint64_t>(std::max(8u, params.width)) * std::max(8u, params.height) * params.steps > 268435456ull ||
        !std::isfinite(params.diffU) || !std::isfinite(params.diffV) ||
        !std::isfinite(params.feed) || !std::isfinite(params.kill) || !std::isfinite(params.dt) ||
        params.diffU < 0 || params.diffU > 1 || params.diffV < 0 || params.diffV > 1 ||
        params.feed < 0 || params.feed > 1 || params.kill < 0 || params.kill > 1 ||
        params.dt <= 0 || params.dt > 1)
        throw std::invalid_argument("reaction-diffusion input exceeds bounded solver policy");
    // This is a bounded artistic explicit integrator with concentration clipping,
    // not a claim of convergence or biological fidelity. The fixed 9-point
    // stencil uses unit grid spacing and toroidal boundary conditions.
    ReactionDiffusionField field;
    field.width = std::max(8u, params.width);
    field.height = std::max(8u, params.height);
    const std::size_t count = static_cast<std::size_t>(field.width) * field.height;

    field.u.assign(count, 1.0f);
    field.v.assign(count, 0.0f);

    float feed = params.feed;
    float kill = params.kill;
    applyPresetRates(params.preset, feed, kill);

    // 1. Deterministic periodic nucleation patches:
    SeedStream rng = seed.child("rd_nuclei").stream();
    const auto patchR = static_cast<std::int32_t>(std::max(1u, params.seedPatchRadiusTexels));

    for (std::uint32_t p = 0; p < std::max(1u, params.seedPatchCount); ++p) {
        const auto cx = rng.rangeInt(0, static_cast<std::int32_t>(field.width) - 1);
        const auto cy = rng.rangeInt(0, static_cast<std::int32_t>(field.height) - 1);
        for (std::int32_t dy = -patchR; dy <= patchR; ++dy) {
            for (std::int32_t dx = -patchR; dx <= patchR; ++dx) {
                if (dx * dx + dy * dy > patchR * patchR) continue;
                const std::uint32_t x = wrapCoord(cx + dx, field.width);
                const std::uint32_t y = wrapCoord(cy + dy, field.height);
                const std::size_t idx = static_cast<std::size_t>(y) * field.width + x;
                field.u[idx] = 0.50f + rng.range(-0.04f, 0.04f);
                field.v[idx] = 0.25f + rng.range(-0.04f, 0.04f);
            }
        }
    }

    std::vector<float> nextU(count, 1.0f);
    std::vector<float> nextV(count, 0.0f);

    const std::uint32_t W = field.width;
    const std::uint32_t H = field.height;
    const float Du = params.diffU;
    const float Dv = params.diffV;
    const float dt = params.dt;

    auto stepRowRange = [&](std::uint32_t yBegin, std::uint32_t yEnd) noexcept {
        for (std::uint32_t y = yBegin; y < yEnd; ++y) {
            const std::uint32_t ym = (y == 0u) ? (H - 1u) : (y - 1u);
            const std::uint32_t yp = (y + 1u == H) ? 0u : (y + 1u);
            const std::size_t rowC = static_cast<std::size_t>(y) * W;
            const std::size_t rowM = static_cast<std::size_t>(ym) * W;
            const std::size_t rowP = static_cast<std::size_t>(yp) * W;

            for (std::uint32_t x = 0; x < W; ++x) {
                const std::uint32_t xm = (x == 0u) ? (W - 1u) : (x - 1u);
                const std::uint32_t xp = (x + 1u == W) ? 0u : (x + 1u);

                const float uc = field.u[rowC + x];
                const float vc = field.v[rowC + x];

                // 9-point isotropic Laplacian stencil (0.05 diagonals, 0.20 cardinals, -1.0 center):
                const float lapU =
                    0.20f * (field.u[rowC + xm] + field.u[rowC + xp] + field.u[rowM + x] + field.u[rowP + x]) +
                    0.05f * (field.u[rowM + xm] + field.u[rowM + xp] + field.u[rowP + xm] + field.u[rowP + xp]) -
                    uc;
                const float lapV =
                    0.20f * (field.v[rowC + xm] + field.v[rowC + xp] + field.v[rowM + x] + field.v[rowP + x]) +
                    0.05f * (field.v[rowM + xm] + field.v[rowM + xp] + field.v[rowP + xm] + field.v[rowP + xp]) -
                    vc;

                const float uvv = uc * vc * vc;
                const float uNew = uc + dt * (Du * lapU - uvv + feed * (1.0f - uc));
                const float vNew = vc + dt * (Dv * lapV + uvv - (feed + kill) * vc);

                nextU[rowC + x] = std::clamp(uNew, 0.0f, 1.0f);
                nextV[rowC + x] = std::clamp(vNew, 0.0f, 1.0f);
            }
        }
    };

    // 2. Time-step integration (parallelized across row stripes if TaskGraph provided & grid >= 64 rows):
    const std::uint32_t stripes = (optionalTaskGraph != nullptr && H >= 64u) ? 4u : 1u;
    std::vector<std::future<void>> futures;
    if (stripes > 1u) futures.reserve(stripes);

    for (std::uint32_t s = 0; s < params.steps; ++s) {
        if (stripes == 1u) {
            stepRowRange(0u, H);
        } else {
            futures.clear();
            const std::uint32_t rowsPerStripe = (H + stripes - 1u) / stripes;
            std::exception_ptr failure;
            try {
                for (std::uint32_t k = 0; k < stripes; ++k) {
                    const std::uint32_t y0 = k * rowsPerStripe;
                    const std::uint32_t y1 = std::min(H, y0 + rowsPerStripe);
                    if (y0 >= y1) break;
                    futures.push_back(optionalTaskGraph->enqueue(stepRowRange, y0, y1));
                }
            } catch (...) { failure = std::current_exception(); }
            // Drain accepted jobs before captured field/output arrays unwind.
            for (auto& future : futures) {
                try { future.get(); }
                catch (...) { if (!failure) failure = std::current_exception(); }
            }
            if (failure) std::rethrow_exception(failure);
        }
        std::swap(field.u, nextU);
        std::swap(field.v, nextV);
    }

    // 3. Record dynamic range [vMin, vMax] for full-contrast [0, 1] normalization:
    float lo = 1.0f;
    float hi = 0.0f;
    for (float val : field.v) {
        lo = std::min(lo, val);
        hi = std::max(hi, val);
    }
    field.vMin = lo;
    field.vMax = (hi > lo + 1.0e-5f) ? hi : (lo + 1.0f);
    return field;
}

} // namespace mgfx::procedural2B::patterns

#pragma once

#include "mgfx/nature/ProceduralMaterial.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <stdexcept>
#include <string_view>
#include <system_error>

// Demo-owned recipe authoring; sampling cadence and resource ownership stay with the host.
namespace material_authoring {
namespace nature = mgfx::nature;

// One mode selects which prepared response owns the wetness behavior.
enum class WetnessResponseMode { None, Constant, Curved };
enum class CyclePlayback { Forward, Reverse, PingPong };

struct BakeOptions {
    static constexpr std::size_t kStartupMaterialCount = 4;
    std::uint32_t extent = 512;
    std::uint64_t maxPayloadBytes = 64ull * 1024 * 1024;

    // Admit the four startup outputs and one shared scratch payload. Native
    // allocation alignment and driver data are outside this payload budget.
    void validate() const {
        const auto footprint = nature::materialBakeFootprint(extent);
        if (footprint.totalBytes == 0)
            throw std::invalid_argument("bake extent must be 512 or 1024");
        if (maxPayloadBytes < footprint.scratchBytes ||
            kStartupMaterialCount > (maxPayloadBytes - footprint.scratchBytes) / footprint.outputBytes)
            throw std::invalid_argument("bake payload budget must fit four startup outputs and one scratch buffer");
    }
};

// Own repeated CLI bands until the prepared curve snapshots them.
class WetnessBands {
public:
    using Band = nature::MaterialWetnessResponseBand;

    void append(std::string_view text) {
        if (count_ == bands_.size())
            throw std::invalid_argument("too many --wet-band values");

        std::array<double, 3> values{};
        for (std::size_t i = 0; i < values.size(); ++i) {
            const auto comma = text.find(',');
            if ((i + 1 < values.size() && comma == std::string_view::npos) ||
                (i + 1 == values.size() && comma != std::string_view::npos))
                throw std::invalid_argument("--wet-band requires U,W,D");
            const auto part = text.substr(0, comma);
            if (part.empty()) throw std::invalid_argument("--wet-band requires U,W,D");
            const auto [end, ec] = std::from_chars(part.data(), part.data() + part.size(), values[i]);
            if (ec != std::errc{} || end != part.data() + part.size())
                throw std::invalid_argument("--wet-band requires U,W,D");
            if (comma != std::string_view::npos) text.remove_prefix(comma + 1);
        }
        bands_[count_++] = Band{values[0], values[1], values[2]};
    }

    std::span<const Band> view() const noexcept { return {bands_.data(), count_}; }
    bool empty() const noexcept { return count_ == 0; }

    void validate() const {
        if (!empty())
            (void)nature::PreparedMaterialWetnessCurve(nature::SurfaceMaterialRecipe{}, view());
    }

private:
    std::array<Band, nature::kMaxMaterialWetnessResponseBands> bands_{};
    std::size_t count_ = 0;
};

struct CurveOptions {
    bool live = true;
    bool wetCycle = false;
    bool easedSequence = false;
    bool smootherSequence = false;
    bool sequence = false;
    bool distanceSequence = false;
    bool transition = false;
    bool morph = false;
};

inline nature::SurfaceMaterialRecipe makeTransitionRecipe(const nature::SurfaceMaterialRecipe& base) {
    auto target = base;
    target.hue = 0.65f;
    target.grainMeters = base.tileMeters * 0.125f;
    target.brickAspect = 4.0f;
    target.petrify = 1.0f;
    target.corrosion = 0.85f;
    target.damageUvX = 0.75f;
    target.damageUvY = 0.25f;
    return target;
}

// The prepared sequence owns its stop snapshots for reuse across samples.
inline std::optional<nature::MaterialRecipeSequence> prepareMaterialCurve(
    const nature::SurfaceMaterialRecipe& base, const nature::SurfaceMaterialRecipe& target,
    CurveOptions options) {
    if (!options.live) return std::nullopt;
    if (options.wetCycle) {
        auto wet = base;
        wet.wetness = 1.0f;
        using Interpolation = nature::MaterialRecipeInterpolation;
        const std::array<nature::MaterialRecipeStop, 4> stops{{
            {0.0, base, Interpolation::Smoothstep},
            {0.35, wet, Interpolation::Hold},
            {0.65, wet, Interpolation::Smoothstep},
            {1.0, base}}};
        return nature::MaterialRecipeSequence(stops);
    }
    if (options.easedSequence || options.smootherSequence) {
        auto stoneRecipe = base;
        stoneRecipe.petrify = 1.0f;
        stoneRecipe.hue = 0.4f;
        using Interpolation = nature::MaterialRecipeInterpolation;
        const auto easing = options.smootherSequence
            ? Interpolation::Smootherstep : Interpolation::Smoothstep;
        const std::array<nature::MaterialRecipeStop, 5> stops{{
            {0.0, base, easing},
            {0.3, stoneRecipe, Interpolation::Hold},
            {0.5, target, easing},
            {0.8, base, Interpolation::Hold}, {1.0, base}}};
        return nature::MaterialRecipeSequence(stops);
    }
    if (options.sequence || options.distanceSequence) {
        auto stoneRecipe = base;
        stoneRecipe.petrify = 1.0f;
        stoneRecipe.hue = 0.4f;
        // Repeating the stone recipe creates a hold without another scheduler.
        if (options.distanceSequence) {
            const std::array<nature::MaterialRecipeStop, 4> stops{{
                {0.0, base}, {0.3, stoneRecipe}, {0.5, stoneRecipe},
                {1.0, target}}};
            return nature::MaterialRecipeSequence(stops);
        }
        const std::array<nature::MaterialRecipeStop, 5> stops{{
            {0.0, base}, {0.3, stoneRecipe}, {0.5, stoneRecipe},
            {0.8, target}, {1.0, base}}};
        return nature::MaterialRecipeSequence(stops);
    }
    if (options.transition || options.morph) {
        const std::array<nature::MaterialRecipeStop, 2> stops{{
            {0.0, base}, {1.0, target}}};
        return nature::MaterialRecipeSequence(stops);
    }
    return std::nullopt;
}
struct FramePolicy {
    bool moveSphere = false;
    bool animateRoughness = false;
};

// A sampler owns the prepared CPU recipes and the continuous wet response.
// The host owns when to sample, and all GPU and publication policy.
// CLI and direct preparation share validation at this cold boundary.
struct SamplerOptions {
    bool wear = false;
    bool transition = false;
    bool sequence = false;
    bool easedSequence = false;
    bool smootherSequence = false;
    bool wetCycle = false;
    WetnessResponseMode wetnessResponse = WetnessResponseMode::None;
    double morphSeconds = 0.0;
    double distanceSequenceMeters = 0.0;
    double pingPongDistanceMeters = 0.0;
    std::optional<double> cycleSeconds{};
    CyclePlayback cyclePlayback = CyclePlayback::Forward;
    WetnessBands wetnessBands{};

    // Derive from validated options; no validation or allocation is needed here.
    [[nodiscard]] FramePolicy framePolicy(bool live) const noexcept {
        const bool distanceDriven = wear || distanceSequenceMeters > 0.0 || pingPongDistanceMeters > 0.0;
        return {.moveSphere = live && distanceDriven,
                .animateRoughness = live && !distanceDriven && !easedSequence && !smootherSequence && !wetCycle &&
                    wetnessResponse == WetnessResponseMode::None && morphSeconds == 0.0};
    }

    void validate() const {
        switch (cyclePlayback) {
        case CyclePlayback::Forward:
        case CyclePlayback::Reverse:
        case CyclePlayback::PingPong:
            break;
        default:
            throw std::invalid_argument("invalid cycle playback mode");
        }
        switch (wetnessResponse) {
        case WetnessResponseMode::None:
        case WetnessResponseMode::Constant:
        case WetnessResponseMode::Curved:
            break;
        default:
            throw std::invalid_argument("invalid wetness response mode");
        }
        if (!wetnessBands.empty() && wetnessResponse != WetnessResponseMode::Curved)
            throw std::invalid_argument("wetness bands require curved response mode");
        if (!std::isfinite(morphSeconds) || morphSeconds < 0.0 ||
            !std::isfinite(distanceSequenceMeters) || distanceSequenceMeters < 0.0 ||
            !std::isfinite(pingPongDistanceMeters) || pingPongDistanceMeters < 0.0)
            throw std::invalid_argument("mode durations and distances must be finite and nonnegative");
        if (cycleSeconds && (!std::isfinite(*cycleSeconds) || *cycleSeconds <= 0.0))
            throw std::invalid_argument("cycle duration must be finite and positive");
        if (cycleSeconds && !(sequence || easedSequence || smootherSequence || wetCycle))
            throw std::invalid_argument("cycle duration requires a looping sequence or wet cycle");
        if (cyclePlayback != CyclePlayback::Forward && !(sequence || easedSequence || smootherSequence || wetCycle))
            throw std::invalid_argument("cycle playback requires a looping sequence or wet cycle");
        if (static_cast<unsigned>(wear) + static_cast<unsigned>(transition) +
            static_cast<unsigned>(sequence) + static_cast<unsigned>(easedSequence) + static_cast<unsigned>(smootherSequence) +
            static_cast<unsigned>(wetCycle) + static_cast<unsigned>(wetnessResponse != WetnessResponseMode::None) +
            static_cast<unsigned>(morphSeconds > 0.0) + static_cast<unsigned>(distanceSequenceMeters > 0.0) +
            static_cast<unsigned>(pingPongDistanceMeters > 0.0) > 1)
            throw std::invalid_argument("choose one of --wear, --transition, --sequence, --eased-sequence, --smoother-sequence, --wet-cycle, --wet-response, --wet-response-curved/--wet-band, --morph-seconds, --distance-sequence or --pingpong-distance");
        wetnessBands.validate();
    }
};

class PreparedSampler {
    enum class Mode : std::uint8_t {
        Showcase, Wear, Distance, PingPong, Morph, Loop, Transition, WetnessResponse
    };
public:
    PreparedSampler(const nature::SurfaceMaterialRecipe& base,
                    const nature::MaterialWearProfile& wearProfile, const SamplerOptions& options)
        : base_(base), wetnessState_(base.wetness) {
        options.validate();
        // The admitted modes are mutually exclusive. Resolve the sample path
        // once; prepared owners snapshot authoring data, while this sampler
        // retains only the mode and numeric values needed for sampling.
        if (options.wear) {
            mode_ = Mode::Wear;
            wear_.emplace(base_, wearProfile);
        } else if (options.distanceSequenceMeters > 0.0) {
            mode_ = Mode::Distance;
            distanceMeters_ = options.distanceSequenceMeters;
        } else if (options.pingPongDistanceMeters > 0.0) {
            mode_ = Mode::PingPong;
            distanceMeters_ = options.pingPongDistanceMeters;
        } else if (options.morphSeconds > 0.0) {
            mode_ = Mode::Morph;
            morphSeconds_ = options.morphSeconds;
        } else if (options.sequence || options.easedSequence || options.smootherSequence || options.wetCycle) {
            mode_ = Mode::Loop;
            cycleSeconds_ = options.cycleSeconds.value_or(20.0);
            cyclePlayback_ = options.cyclePlayback;
        } else if (options.transition) {
            mode_ = Mode::Transition;
        } else if (options.wetnessResponse != WetnessResponseMode::None) {
            mode_ = Mode::WetnessResponse;
        }
        if (options.wetnessResponse == WetnessResponseMode::Curved) {
            // Fast initial absorption, slower saturation; damp surfaces
            // retain moisture longer than nearly dry ones.
            constexpr std::array<nature::MaterialWetnessResponseBand, 2> bands{{
                {0.5, 1.0, 2.0}, {1.0, 2.0, 4.0}}};
            if (options.wetnessBands.empty()) wetnessCurve_.emplace(base_, bands);
            else wetnessCurve_.emplace(base_, options.wetnessBands.view());
        } else if (options.wetnessResponse == WetnessResponseMode::Constant) {
            wetness_.emplace(base_, nature::MaterialWetnessResponseProfile{});
        }
        curve_ = prepareMaterialCurve(base_, makeTransitionRecipe(base_),
            {.wetCycle = options.wetCycle, .easedSequence = options.easedSequence,
             .smootherSequence = options.smootherSequence, .sequence = options.sequence,
             .distanceSequence = options.distanceSequenceMeters > 0.0 || options.pingPongDistanceMeters > 0.0,
             .transition = options.transition, .morph = options.morphSeconds > 0.0});
    }

    // Both inputs must be finite and nonnegative. Wet response requires
    // nondecreasing bake time (equal is allowed); other modes allow seeking.
    // Rejected inputs leave the wetness state unchanged.
    nature::SurfaceMaterialRecipe sample(double bakeTime, double accumulatedDistance) {
        if (!std::isfinite(bakeTime) || bakeTime < 0.0 ||
            !std::isfinite(accumulatedDistance) || accumulatedDistance < 0.0)
            throw std::invalid_argument("sample time and distance must be finite and nonnegative");
        if (mode_ == Mode::WetnessResponse && bakeTime < previousWetnessTime_)
            throw std::invalid_argument("wetness response sample time must be nondecreasing");
        nature::SurfaceMaterialRecipe recipe = base_;
        switch (mode_) {
        case Mode::Wear:
            // The prepared original base avoids compounding wear.
            recipe = wear_->sampleDistance(accumulatedDistance);
            break;
        case Mode::Distance:
            // Distance accumulates through reversals; pathZ is only displacement.
            recipe = curve_->sampleDistance(accumulatedDistance, distanceMeters_);
            break;
        case Mode::PingPong:
            recipe = curve_->samplePingPongDistance(accumulatedDistance, distanceMeters_);
            break;
        case Mode::Morph: {
            const double p = bakeTime >= morphSeconds_
                ? 1.0 : std::clamp(bakeTime / morphSeconds_, 0.0, 1.0);
            // Interior rounding must not publish the exact target early.
            const double smooth = bakeTime >= morphSeconds_ ? 1.0 :
                std::min(p * p * (3.0 - 2.0 * p), std::nextafter(1.0, 0.0));
            recipe = curve_->sample(smooth);
            break;
        }
        case Mode::Loop: {
            // The host owns the clock and loop duration. Keep an interior
            // phase below one if floating-point division rounds upward.
            const double phase = std::fmod(bakeTime, cycleSeconds_);
            const double belowOne = std::nextafter(1.0, 0.0);
            const double forward = std::min(phase / cycleSeconds_, belowOne);
            double progress = forward;
            if (cyclePlayback_ == CyclePlayback::Reverse) {
                // Only a period boundary may publish the starting endpoint.
                progress = phase == 0.0 ? 1.0 : std::min(1.0 - forward, belowOne);
            } else if (cyclePlayback_ == CyclePlayback::PingPong) {
                // Distance from the nearest boundary is at most half a period;
                // doubling it avoids overflow even for a maximum-sized period.
                const double remaining = cycleSeconds_ - phase;
                const double distance = std::min(phase, remaining);
                progress = phase == remaining ? 1.0 :
                    std::min((distance + distance) / cycleSeconds_, belowOne);
            }
            recipe = curve_->sample(progress);
            break;
        }
        case Mode::Transition:
            // The host owns time and reversibility. Stable noise identity
            // and 33 recipe levels cooperate with request deduplication.
            // Short holds expose both exact endpoints to the baker.
            recipe = curve_->sample(
                std::clamp(0.5 - 0.6 * std::cos(bakeTime * 0.45), 0.0, 1.0));
            break;
        case Mode::WetnessResponse: {
            // Split skipped ticks at the host's wet-to-dry target switch.
            const double wetSeconds = std::min(bakeTime, 8.0) - std::min(previousWetnessTime_, 8.0);
            const double drySeconds = std::max(bakeTime - 8.0, 0.0) - std::max(previousWetnessTime_ - 8.0, 0.0);
            double nextWetness = wetnessState_;
            if (wetnessCurve_) {
                nextWetness = wetnessCurve_->advance(nextWetness, 1.0, wetSeconds);
                nextWetness = wetnessCurve_->advance(nextWetness, 0.0, drySeconds);
            } else {
                nextWetness = wetness_->advance(nextWetness, 1.0, wetSeconds);
                nextWetness = wetness_->advance(nextWetness, 0.0, drySeconds);
            }
            if (wetnessCurve_) recipe = wetnessCurve_->sample(nextWetness);
            else recipe = wetness_->sample(nextWetness);
            // Commit only after integration and recipe sampling succeed.
            wetnessState_ = nextWetness;
            previousWetnessTime_ = bakeTime;
            break;
        }
        case Mode::Showcase:
            // Default showcase animates texture parameters and the
            // localized corrosion front independently of motion.
            recipe.hue = static_cast<float>(0.5 + 0.45 * std::sin(bakeTime * 0.6));
            recipe.grainMeters = recipe.tileMeters * static_cast<float>(0.15 + 0.1 * std::sin(bakeTime * 0.9));
            recipe.petrify = static_cast<float>(0.5 - 0.5 * std::cos(bakeTime * 0.45));
            recipe.corrosion = static_cast<float>(0.5 - 0.5 * std::cos(bakeTime * 0.7));
            recipe.damageUvX = static_cast<float>(0.5 + 0.25 * std::cos(bakeTime * 0.8));
            recipe.damageUvY = static_cast<float>(0.5 + 0.25 * std::sin(bakeTime * 0.8));
            recipe.seed = base_.seed + static_cast<std::uint32_t>(
                std::fmod(std::floor(bakeTime / 4.0), 4294967296.0));
            break;
        }
        return recipe;
    }

private:
    nature::SurfaceMaterialRecipe base_;
    Mode mode_ = Mode::Showcase;
    double distanceMeters_ = 0.0;
    double morphSeconds_ = 0.0;
    double cycleSeconds_ = 20.0;
    CyclePlayback cyclePlayback_ = CyclePlayback::Forward;
    std::optional<nature::PreparedMaterialWear> wear_;
    std::optional<nature::PreparedMaterialWetness> wetness_;
    std::optional<nature::PreparedMaterialWetnessCurve> wetnessCurve_;
    std::optional<nature::MaterialRecipeSequence> curve_;
    double wetnessState_;
    double previousWetnessTime_ = 0.0;
};
} // namespace material_authoring

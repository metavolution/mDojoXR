#pragma once

#include <expected>
#include <optional>
#include <string>
#include <vector>
#include "mgfx/procedural2B/patterns/EnsoStroke.h"
#include "mgfx/procedural2B/patterns/FlowLines.h"
#include "mgfx/procedural2B/patterns/HarmonicCurves.h"
#include "mgfx/procedural2B/patterns/PolarRosette.h"
#include "mgfx/procedural2B/patterns/StrataContours.h"
#include "mgfx/procedural2B/patterns/WaveInterference.h"
#include "mgfx/procedural2B/surfaces/PatternTextureBaker.h"

namespace mgfx::procedural2B::surfaces {

class SurfaceBakeCache;

// Background plus stroke layer. Colors are linear; widths are pattern-local units.
struct PatternSurfaceStyle {
    math::vec3 backgroundLinear{0.57f, 0.53f, 0.44f};
    math::vec3 strokeLinear{0.035f, 0.045f, 0.04f};
    float backgroundRoughness = 0.82f;
    float strokeRoughness = 0.68f;
    float strokeHeight = 0.001f;
    float edgeSoftness = 0.008f; // Pattern-local units, positive filter transition.
    float strokeMetallic = 0.0f; // [0,1]; e.g. gold maki-e lines on lacquer
};

// Iso-band layer over an analytic field, drawn beneath the strokes. Band
// coverage uses the first-order distance estimate |f - level| / max(|grad f|,
// floor) with the field's analytic gradient, so lines keep an even physical
// width regardless of local slope ("sand gathered on nodal lines"). Near
// critical points the floor bounds the estimate; bands swell slightly at
// nodal crossings. This is a rendering estimate, not a distance certificate.
struct FieldBandStyle {
    math::vec3 bandLinear{0.74f, 0.68f, 0.56f};
    float bandRoughness = 0.95f;
    float bandHeight = 0.0015f;
    float level = 0.0f;          // normalized field units in [-1, 1]
    float halfWidth = 0.018f;    // pattern-local units
    float edgeSoftness = 0.006f; // pattern-local units
    float opacity = 1.0f;        // [0, 1]
    float antinodeShade = 0.12f; // [0, 1]: darkens the background where |f| is large
    float gradientFloor = 0.08f; // fraction of the field's gradient bound, (0, 1]
};

// One composable cold realization: optional field band layer, then strokes.
// Strokes are clamped to the domain; seamless wrap requires a periodic field
// and no strokes. `family` and `semanticSha256` are supplied by the family
// wrapper below and enter both identities.
struct PatternSurfaceInput {
    std::string family;
    std::string semanticSha256;
    math2B::PatternDomain2D domain;
    std::vector<math2B::SampledPath2D> strokes;
    std::optional<patterns::WaveInterferenceField> field;
    PatternSurfaceStyle style;
    FieldBandStyle fieldStyle;
};

struct PatternSurfaceBake {
    BakedTextureSet textures;
    std::string semanticSha256;
    std::string realizationSha256;
    patterns::PatternGenerationStats stats;
};
using EnsoSurfaceBake = PatternSurfaceBake;

// Strokes are rasterized through a texel-aligned uniform segment grid: each
// segment is binned by its AABB expanded by its maximum half-width plus the
// edge softness (and a one-texel safety margin). Coverage is zero beyond that
// reach, so the result equals a brute-force scan over all segments while work
// scales with local segment density. Cells cover whole texels, which makes the
// admitted work exact: sum over cells of texelsPerCell^2 * samples^2 * |bin|,
// plus field term evaluations and mip texels. Admission (work and combined
// path + grid + bake storage) precedes all evaluation, including cache hits.
// Requires a power-of-two bake with base color. Each stroke's widest sample
// and each field band must span at least one texel; field wavelengths at
// least four texels, and bands narrower than an eighth of a wavelength.
// Allocation or worker-runtime failures propagate to the host handler.
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakePatternSurface(PatternSurfaceInput input, const TextureBakeParams& bake,
                   const patterns::PatternGenerationLimits& limits = {},
                   core::TaskGraph* leafWorkers = nullptr,
                   SurfaceBakeCache* cache = nullptr);

// One cold, bounded Enso realization. In addition to the generic admission it
// keeps the Enso-specific body/radius/gap resolvability checks: the middle half
// spans two texels, the inner radius eight and the remaining gap one. Tapered
// tips may remain subpixel. Normal scale is [0,64] and Toksvig strength [0,16].
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakeEnsoSurface(const patterns::EnsoStrokeParams& params, const SeedTree& seed,
                const PatternSurfaceStyle& style, const TextureBakeParams& bake,
                const patterns::PatternGenerationLimits& limits = {},
                core::TaskGraph* leafWorkers = nullptr,
                SurfaceBakeCache* cache = nullptr);

// Field-only band surface. Periodic fields may bake seamless tiles.
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakeWaveSurface(const patterns::WaveInterferenceParams& params, const SeedTree& seed,
                const PatternSurfaceStyle& background, const FieldBandStyle& bands,
                const TextureBakeParams& bake, const patterns::PatternGenerationLimits& limits = {},
                core::TaskGraph* leafWorkers = nullptr, SurfaceBakeCache* cache = nullptr);

// Petal rings, optionally over a faint field band underlay sharing the domain.
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakeRosetteSurface(const patterns::PolarRosetteParams& params, const SeedTree& seed,
                   const PatternSurfaceStyle& style,
                   const std::optional<patterns::WaveInterferenceParams>& underlay,
                   const FieldBandStyle& underlayStyle, const TextureBakeParams& bake,
                   const patterns::PatternGenerationLimits& limits = {},
                   core::TaskGraph* leafWorkers = nullptr, SurfaceBakeCache* cache = nullptr);

// Harmonograph or Lissajous echo strokes.
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakeHarmonicSurface(const patterns::HarmonicCurvesParams& params, const SeedTree& seed,
                    const PatternSurfaceStyle& style, const TextureBakeParams& bake,
                    const patterns::PatternGenerationLimits& limits = {},
                    core::TaskGraph* leafWorkers = nullptr, SurfaceBakeCache* cache = nullptr);

// Streamlines over an optional wave-interference band underlay.
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakeFlowSurface(const patterns::FlowLinesParams& params, const SeedTree& seed,
                const PatternSurfaceStyle& style,
                const std::optional<patterns::WaveInterferenceParams>& underlay,
                const FieldBandStyle& underlayStyle, const TextureBakeParams& bake,
                const patterns::PatternGenerationLimits& limits = {},
                core::TaskGraph* leafWorkers = nullptr, SurfaceBakeCache* cache = nullptr);

// Marching-Squares mineral/topographic iso-contours over an optional wave underlay.
[[nodiscard]] std::expected<PatternSurfaceBake, patterns::PatternGenerationError>
bakeStrataSurface(const patterns::StrataContoursParams& params, const SeedTree& seed,
                  const PatternSurfaceStyle& style,
                  const std::optional<patterns::WaveInterferenceParams>& underlay,
                  const FieldBandStyle& underlayStyle, const TextureBakeParams& bake,
                  const patterns::PatternGenerationLimits& limits = {},
                  core::TaskGraph* leafWorkers = nullptr, SurfaceBakeCache* cache = nullptr);

} // namespace mgfx::procedural2B::surfaces

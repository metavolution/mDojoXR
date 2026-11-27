#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>

#include "mgfx/procedural2B/math/PatternGraph.h"
#include "mgfx/procedural2B/math/SampledPath2D.h"
#include "mgfx/procedural2B/patterns/PatternGenerationPolicy.h"

namespace mgfx::procedural2B::patterns {

struct PathGraphLoweringParams {
    std::uint64_t graphId = 0x2B00CAFEu;
    math2B::PatternGraphUnits units = math2B::PatternGraphUnits::NormalizedSurface;
    std::optional<math2B::PatternAttachmentFrame> attachment;
    bool embedOnXZPlane = false;
    float planeCoord = 0.0f;
    float radiusScale = 1.0f;
    float flowIntensity = 1.0f;
    bool declareNetworkContract = true;
    bool buildSpatialIndex2D = true;
    std::uint32_t spatialGridResolution = 48u;
};

// Lowers 1D `SampledPath2D` strokes/contours (`EnsoStroke`, `PolarRosette`,
// `HarmonicCurves`, `FlowLines`, `StrataContours`) into a `math2B::PatternGraph`
// ready for L1 2.5D chamfered prism relief (`extrudePatternGraphRelief`),
// L2 3D tube sweeping, or O(1) 2D SDF queries (`querySdf2D`).
[[nodiscard]] std::expected<math2B::PatternGraph, PatternGenerationError>
lowerPathsToPatternGraph(std::span<const math2B::SampledPath2D> paths,
                         const PathGraphLoweringParams& params = {},
                         const PatternGenerationLimits& limits = {});

} // namespace mgfx::procedural2B::patterns

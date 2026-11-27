#pragma once
//
// mgfx/scene/GeometryProcessing.h - CPU-side render-geometry repair.
//
// Loaders are the last API-agnostic point before Engine::adopt uploads bytes
// into Vulkan buffers. Keep normal/tangent repair here so every renderer sees
// the same stable vertex invariants.

#include <cstddef>

#include "mgfx/scene/AssetCapabilityReport.h"
#include "mgfx/scene/Scene.h"

namespace mgfx::scene {

struct GeometryProcessingReport {
    std::size_t normalsRepaired = 0;
    std::size_t tangentsGenerated = 0;
    std::size_t fallbackTangents = 0;
    std::size_t mikkTangentMeshes = 0;
    std::size_t mikkSplitVertices = 0;
};

// Normalizes normals and tangents, repairs invalid normals from triangle
// geometry, and generates a tangent frame for meshes whose materials need one.
// MikkTSpace is preferred when source UV0 is available; the older local
// accumulator remains a bounded render-safety fallback for malformed/partial
// inputs. `caps` is optional; when provided, generated tangents are reflected
// in the final capability report consumed by the asset gate and tests.
GeometryProcessingReport prepareSceneGeometryForRendering(
    Scene& scene,
    AssetCapabilityReport* caps = nullptr);

}  // namespace mgfx::scene

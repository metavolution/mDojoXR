#pragma once

#include <cstdint>

#include "mgfx/procedural2B/core/SceneCompiler.h"

namespace mgfx::procedural2B::worlds {

// Two intentionally limited, reusable timber treatments for archive rooms.
// Their seeds, palettes, and bake version are part of the output receipt via
// the prepared texture content, independently of other room generators.
enum class ArchiveWoodTone : std::uint8_t { WarmPanel, DarkFrame };

// Cold-bake one seeded, nonperiodic timber material with immutable mipmapped
// sRGB color, tangent-space normal, and linear ORM payloads. Uses a complete
// 128x128 Low tile or a 256x256 tile when the compiler profile permits it.
// The three channels require at most 262,140 / 1,048,572 texture bytes per
// tone respectively; SceneCompiler enforces the actual per-domain allowance.
// Bake once per tone per compiler and reuse the returned material index.
// Throws on insufficient resolution, memory, or compiler admission limits.
[[nodiscard]] scene::MaterialIndex addArchiveWoodMaterial(
    SceneCompiler& compiler, std::uint64_t seed, ArchiveWoodTone tone);

// Normalize each of the six buildArchitecturalBox faces to [0,1] for the
// nonperiodic clamp-to-edge tile. Apply BEFORE appending or transforming boxes.
// Existing tangents remain valid because both UV axes are scaled positively.
// Rejects non-box, degenerate, or non-finite inputs without partial mutation.
void mapArchiveWoodBoxUV(scene::MeshData& box);

} // namespace mgfx::procedural2B::worlds

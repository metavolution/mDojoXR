#pragma once

#include <optional>

#include "mgfx/procedural2A/CodeRain.h"

namespace mgfx::proc2a {

// Physical size of each wall panel, independent of the rain texture's cells.
// Both values are metres: width 0.1..3.2 and height 0.1..2.4, inclusive.
struct DigitalDojoPanelSize {
    float width = 0.f;
    float height = 0.f;
};

// A separate, source-only room recipe; Room03a's Recipe remains unchanged.
// Quality controls architecture texture resolution; the requested rain is
// never retuned. An incompatible texture edge or other host limit fails.
struct DigitalDojoRecipe {
    Id masterSeed = 0x524f4f4d30334dull;
    Quality quality = Quality::High;
    // Authored-space elevation of the local y=0 floor. Geometry, layout bounds
    // and the play keepout share this frame; valid values are [-10, 10] metres.
    float floorY = 0.f;
    CodeRainRecipe rain{};
    // All four panels use this size, centred on their existing wall positions
    // with their top at local y=3.75. Absence preserves the original geometry
    // and identity; an explicit equivalent size may round differently.
    std::optional<DigitalDojoPanelSize> panelSize = std::nullopt;
    // Opt in to left-to-right UVs as viewed from inside the room. The default
    // retains the original panel geometry, surface frame and recipe identity.
    bool readablePanelUvs = false;
};

struct DigitalDojoEnvironment {
    scene::Scene architecture;
    std::vector<scene::Scene> codeFrames;
    double framesPerSecond = 12;
    Layout layout;
    // uniqueTriangles, instances, dynamicInstances, materials and textureBytes
    // count all resident frames. expandedTriangles counts architecture plus
    // one selected frame, the active draw workload. Output identity covers
    // the entire immutable sequence, independent of the current playback time.
    Report report;
};

[[nodiscard]] std::expected<DigitalDojoEnvironment, Error> compileDigitalDojo(
    const DigitalDojoRecipe&, const Limits&, const bool* cancelled = nullptr);

} // namespace mgfx::proc2a

#include "ExperimentSprinklerControls.h"

#include <cassert>
#include <cmath>
#include <limits>

using Controls = epi_sculpt::ExperimentSprinklerControls;
using Action = Controls::Action;

int main() {
    constexpr VkExtent2D extent{1920U, 1080U};
    Controls controls;

    // A panel press captures the camera input even in an empty region.
    assert(controls.pointerPress({20.0f, 100.0f}, extent));
    assert(!controls.pointerPress({800.0f, 800.0f}, extent));
    assert(controls.takeAction() == Action::None);

    // Press the first track at its midpoint, then drag beyond either end.
    assert(controls.pointerPress({144.0f, 163.0f}, extent));
    assert(std::abs(controls.sunAzimuthDegrees - 180.0f) < 0.01f);
    controls.pointerMove({1000.0f, -100.0f}, extent);
    assert(controls.sunAzimuthDegrees == 360.0f);
    // Vertical motion outside the panel does not select another slider.
    assert(controls.sunElevationDegrees == 35.5f);
    controls.pointerMove({-100.0f, 1500.0f}, extent);
    assert(controls.sunAzimuthDegrees == 0.0f);
    controls.pointerRelease();
    controls.pointerMove({144.0f, 163.0f}, extent);
    assert(controls.sunAzimuthDegrees == 0.0f);

    // Dragging ray steps snaps to multiples of eight, including endpoints.
    assert(controls.pointerPress({114.88f, 569.0f}, extent));
    assert(controls.raySteps == 56.0f);
    controls.pointerMove({1000.0f, 569.0f}, extent);
    assert(controls.raySteps == 128.0f);
    controls.pointerMove({-100.0f, 569.0f}, extent);
    assert(controls.raySteps == 16.0f);
    controls.pointerRelease();

    assert(controls.pointerPress({40.0f, 740.0f}, extent));
    assert(controls.takeAction() == Action::ToggleRainbow);
    assert(controls.takeAction() == Action::None);
    assert(controls.pointerPress({700.0f, 1030.0f}, extent));
    assert(controls.takeAction() == Action::Hero);
    assert(controls.pointerPress({810.0f, 1030.0f}, extent));
    assert(controls.takeAction() == Action::Bow);
    assert(controls.pointerPress({920.0f, 1030.0f}, extent));
    assert(controls.takeAction() == Action::Wide);
    assert(controls.pointerPress({1030.0f, 1030.0f}, extent));
    assert(controls.takeAction() == Action::TogglePause);
    assert(controls.pointerPress({1140.0f, 1030.0f}, extent));
    assert(controls.takeAction() == Action::Reset);

    // Same HUD layout in framebuffer pixels at a 2x height scale.
    constexpr VkExtent2D doubleExtent{3840U, 2160U};
    assert(controls.pointerPress({288.0f, 326.0f}, doubleExtent));
    assert(std::abs(controls.sunAzimuthDegrees - 180.0f) < 0.01f);
    controls.pointerRelease();
    assert(controls.pointerPress({1400.0f, 2060.0f}, doubleExtent));
    assert(controls.takeAction() == Action::Hero);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    assert(!controls.pointerPress({nan, 100.0f}, extent));
    assert(!controls.pointerPress({20.0f, inf}, extent));
    assert(!controls.pointerPress({20.0f, 100.0f}, VkExtent2D{0U, 1080U}));
    assert(!controls.pointerPress({20.0f, 100.0f}, VkExtent2D{1920U, 0U}));
    assert(controls.pointerPress({144.0f, 163.0f}, extent));
    controls.pointerMove({nan, 163.0f}, extent);
    controls.pointerMove({0.0f, inf}, extent);
    controls.pointerMove({0.0f, 163.0f}, VkExtent2D{0U, 1080U});
    assert(std::abs(controls.sunAzimuthDegrees - 180.0f) < 0.01f);
    controls.pointerRelease();
}

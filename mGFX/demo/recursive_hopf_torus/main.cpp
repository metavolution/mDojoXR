// demo/recursive_hopf_torus/main.cpp — Interactive Generative-Art Showcase for the
// Recursive Counter-Winding Hopf Torus (Villarceau Fractal Torus).
//
// Constructs two families of closed Villarceau circles with winding numbers (1,1)
// and (-1,1) on the stereographic Clifford torus
//   P(u,v) = (cos u, sin u, cos v) / (sqrt(2) - sin v),
// identifies their 2m^2 crossing sites and 2m^2 half-step shifted interstitial
// sites, and recursively places similarity-transformed copies of the entire
// structure into those interstitial spaces.

#include "RecursiveHopfTorusOpenCl.h"
#include "RecursiveHopfTorusPersistence.h"
#include "RecursiveHopfTorusRenderBridge.h"
#include "RecursiveHopfExternalGrammar.h"

#include "mgfx/Engine.h"
#include "mgfx/vk/Mesh.h"

#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>

using namespace mgfx;
using namespace epi_sculpt::recursive_hopf;

namespace {

struct HopfTorusPreset {
    const char* name;
    Recipe recipe;
    SiteMarkerMode defaultMarkers;
    bool defaultSubstrate;
    float cameraDistance;
    float cameraPitch;
};

constexpr double kPi = std::numbers::pi_v<double>;

const std::array<HopfTorusPreset, 8> kPresets{{
    // 1. Triskelion Rosette (m=3, D=2)
    {
        .name = "Triskelion Rosette (m=3, D=2, B=18)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 3U,
            .logicalDepth = 2U,
            .plus = {0.0, 0.22},
            .minus = {0.0, -0.22},
            .childScale = 0.14,
            .childTwistRadians = 0.0,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.028,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::CrossingsOnly,
        .defaultSubstrate = false,
        .cameraDistance = 6.8f,
        .cameraPitch = 0.42f,
    },
    // 2. Tetradic Vortex Wheel (m=4, D=2)
    {
        .name = "Tetradic Vortex Wheel (m=4, D=2, B=32)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 4U,
            .logicalDepth = 2U,
            .plus = {0.0, 0.18},
            .minus = {0.0, -0.18},
            .childScale = 0.115,
            .childTwistRadians = 0.0,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.022,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::Off,
        .defaultSubstrate = false,
        .cameraDistance = 6.6f,
        .cameraPitch = 0.48f,
    },
    // 3. Pentagonal Flower of Life (m=5, D=2)
    {
        .name = "Pentagonal Flower Rosette (m=5, D=2, B=50)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 5U,
            .logicalDepth = 2U,
            .plus = {0.0, 0.15},
            .minus = {0.0, -0.15},
            .childScale = 0.095,
            .childTwistRadians = 0.0,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.018,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::Off,
        .defaultSubstrate = false,
        .cameraDistance = 6.5f,
        .cameraPitch = 0.52f,
    },
    // 4. Deep Dyadic Cascade (m=2, D=3)
    {
        .name = "Deep Dyadic Cascade (m=2, D=3, 4 Levels)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 2U,
            .logicalDepth = 3U,
            .plus = {0.0, 0.26},
            .minus = {0.0, -0.26},
            .childScale = 0.21,
            .childTwistRadians = kPi * 0.125,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.034,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::InterstitialsOnly,
        .defaultSubstrate = false,
        .cameraDistance = 6.9f,
        .cameraPitch = 0.38f,
    },
    // 5. Hexagonal Eye Lattice (m=6, D=1)
    {
        .name = "Hexagonal Eye Lattice (m=6, D=1, B=72)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 6U,
            .logicalDepth = 1U,
            .plus = {0.0, 0.16},
            .minus = {0.0, -0.16},
            .childScale = 0.088,
            .childTwistRadians = 0.0,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.017,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::CrossingsAndInterstitials,
        .defaultSubstrate = true,
        .cameraDistance = 6.4f,
        .cameraPitch = 0.45f,
    },
    // 6. Woven Over-Under Crown (m=4, D=1, weaveAmplitude > 0)
    {
        .name = "Woven Over-Under Crown (m=4, D=1, Corrugated Braid)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 4U,
            .logicalDepth = 1U,
            .plus = {0.0, 0.18},
            .minus = {0.0, -0.18},
            .childScale = 0.125,
            .childTwistRadians = 0.0,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.025,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.042,
        },
        .defaultMarkers = SiteMarkerMode::CrossingsOnly,
        .defaultSubstrate = false,
        .cameraDistance = 6.4f,
        .cameraPitch = 0.40f,
    },
    // 7. Conformal Metric Bloom (m=3, D=2, gamma=0.85)
    {
        .name = "Conformal Metric Bloom (m=3, D=2, Stereographic Scale)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 3U,
            .logicalDepth = 2U,
            .plus = {0.0, 0.20},
            .minus = {0.0, -0.14},
            .childScale = 0.11,
            .childTwistRadians = 0.0,
            .childNormalOffset = 0.0,
            .fiberRadius = 0.024,
            .conformalScaleExponent = 0.85,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::InterstitialsOnly,
        .defaultSubstrate = true,
        .cameraDistance = 7.2f,
        .cameraPitch = 0.36f,
    },
    // 8. Twisted Interstitial Helix (m=3, D=2, twist=pi/4, normalOffset=0.06)
    {
        .name = "Twisted Interstitial Crown (m=3, D=2, Twist + Normal Lift)",
        .recipe = Recipe{
            .version = kRecipeVersion,
            .fibersPerFamily = 3U,
            .logicalDepth = 2U,
            .plus = {0.0, 0.24},
            .minus = {0.0, -0.24},
            .childScale = 0.145,
            .childTwistRadians = kPi * 0.25,
            .childNormalOffset = 0.06,
            .fiberRadius = 0.025,
            .conformalScaleExponent = 0.0,
            .weaveAmplitude = 0.0,
        },
        .defaultMarkers = SiteMarkerMode::CrossingsAndInterstitials,
        .defaultSubstrate = false,
        .cameraDistance = 7.0f,
        .cameraPitch = 0.44f,
    },
}};

struct NamedPalette {
    const char* name;
    RecursiveHopfPalette palette;
};

const std::array<NamedPalette, 4> kPalettes{{
    {
        .name = "Solar Gold & Glacial Sapphire",
        .palette = RecursiveHopfPalette{
            .plusPrimary = math::vec3(1.00f, 0.78f, 0.20f),
            .plusDeep = math::vec3(1.00f, 0.34f, 0.10f),
            .minusPrimary = math::vec3(0.12f, 0.82f, 1.00f),
            .minusDeep = math::vec3(0.55f, 0.28f, 1.00f),
            .crossingColor = math::vec3(1.00f, 0.96f, 0.86f),
            .interstitialColor = math::vec3(0.18f, 1.00f, 0.68f),
            .metallic = 0.88f,
            .roughness = 0.17f,
            .baseEmission = 0.38f,
            .depthEmissionBoost = 0.62f,
        },
    },
    {
        .name = "Cyberpunk Synthwave",
        .palette = RecursiveHopfPalette{
            .plusPrimary = math::vec3(0.08f, 0.94f, 1.00f),
            .plusDeep = math::vec3(0.25f, 0.45f, 1.00f),
            .minusPrimary = math::vec3(1.00f, 0.20f, 0.62f),
            .minusDeep = math::vec3(1.00f, 0.68f, 0.15f),
            .crossingColor = math::vec3(1.00f, 1.00f, 1.00f),
            .interstitialColor = math::vec3(0.65f, 1.00f, 0.22f),
            .metallic = 0.82f,
            .roughness = 0.20f,
            .baseEmission = 0.48f,
            .depthEmissionBoost = 0.70f,
        },
    },
    {
        .name = "Emerald Jade & Ruby Crimson",
        .palette = RecursiveHopfPalette{
            .plusPrimary = math::vec3(0.05f, 0.95f, 0.62f),
            .plusDeep = math::vec3(0.12f, 0.75f, 0.95f),
            .minusPrimary = math::vec3(0.98f, 0.18f, 0.30f),
            .minusDeep = math::vec3(1.00f, 0.65f, 0.18f),
            .crossingColor = math::vec3(1.00f, 0.92f, 0.75f),
            .interstitialColor = math::vec3(0.40f, 1.00f, 0.85f),
            .metallic = 0.80f,
            .roughness = 0.19f,
            .baseEmission = 0.36f,
            .depthEmissionBoost = 0.58f,
        },
    },
    {
        .name = "Platinum & Iridescent Violet",
        .palette = RecursiveHopfPalette{
            .plusPrimary = math::vec3(0.94f, 0.96f, 1.00f),
            .plusDeep = math::vec3(0.52f, 0.74f, 1.00f),
            .minusPrimary = math::vec3(0.72f, 0.44f, 1.00f),
            .minusDeep = math::vec3(1.00f, 0.38f, 0.78f),
            .crossingColor = math::vec3(1.00f, 0.86f, 0.35f),
            .interstitialColor = math::vec3(0.28f, 0.94f, 1.00f),
            .metallic = 0.95f,
            .roughness = 0.13f,
            .baseEmission = 0.32f,
            .depthEmissionBoost = 0.55f,
        },
    },
}};

const char* markerModeName(SiteMarkerMode mode) noexcept {
    switch (mode) {
    case SiteMarkerMode::Off: return "Off";
    case SiteMarkerMode::CrossingsOnly: return "Crossings (2m^2)";
    case SiteMarkerMode::InterstitialsOnly: return "Interstitials (2m^2)";
    case SiteMarkerMode::CrossingsAndInterstitials: return "Crossings + Interstitials";
    }
    return "Off";
}

struct AppState {
    int activePreset = 0;
    int activePalette = 0;
    Recipe recipe = kPresets[0].recipe;
    SiteMarkerMode markerMode = kPresets[0].defaultMarkers;
    bool showSubstrate = kPresets[0].defaultSubstrate;
    bool viewCullingEnabled = true;
    bool stereoSideBySide = false;
    bool pendingCapture = false;
    std::uint32_t captureCounter = 0U;
    std::filesystem::path captureOutputRoot = "captures";
    bool paused = false;
    bool autoOrbit = true;
    double domainTime = 0.0;
    double speedMultiplier = 1.0;

    float cameraYaw = 0.35f;
    float cameraPitch = kPresets[0].cameraPitch;
    float cameraDistance = kPresets[0].cameraDistance;
    float targetDistance = kPresets[0].cameraDistance;
    math::vec3 cameraTarget{0.0f, 0.0f, 0.0f};

    bool isOrbitDragging = false;
    bool isPanDragging = false;
    double lastMouseX = 0.0;
    double lastMouseY = 0.0;

    void applyPreset(int index) {
        const int n = static_cast<int>(kPresets.size());
        activePreset = ((index % n) + n) % n;
        const auto& p = kPresets[activePreset];
        recipe = p.recipe;
        markerMode = p.defaultMarkers;
        showSubstrate = p.defaultSubstrate;
        targetDistance = p.cameraDistance;
        cameraPitch = p.cameraPitch;
        cameraTarget = math::vec3(0.0f);
        std::printf("[RecursiveHopf] Preset %d/%d: %s (m=%u, D=%u, s=%.3f)\n",
                    activePreset + 1, n, p.name,
                    recipe.fibersPerFamily, recipe.logicalDepth, recipe.childScale);
    }
};

void onKey(GLFWwindow* window, int key, int /*scancode*/, int action, int /*mods*/) {
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
    auto* app = static_cast<AppState*>(glfwGetWindowUserPointer(window));
    if (!app) return;

    if (key == GLFW_KEY_Q || key == GLFW_KEY_ESCAPE) {
        if (action == GLFW_PRESS) glfwSetWindowShouldClose(window, GLFW_TRUE);
        return;
    }

    if (action == GLFW_PRESS) {
        if (key == GLFW_KEY_RIGHT || key == GLFW_KEY_N) {
            app->applyPreset(app->activePreset + 1);
        } else if (key == GLFW_KEY_LEFT) {
            app->applyPreset(app->activePreset - 1);
        } else if (key == GLFW_KEY_P) {
            app->stereoSideBySide = !app->stereoSideBySide;
            std::printf("[RecursiveHopf] Presentation Mode: %s\n",
                        app->stereoSideBySide ? "Stereoscopic 3D Side-By-Side (SBS)" : "Monoscopic");
        } else if (key >= GLFW_KEY_1 && key <= GLFW_KEY_8) {
            app->applyPreset(key - GLFW_KEY_1);
        } else if (key == GLFW_KEY_SPACE) {
            app->paused = !app->paused;
            std::printf("[RecursiveHopf] Animation: %s\n", app->paused ? "PAUSED" : "RUNNING");
        } else if (key == GLFW_KEY_S) {
            app->pendingCapture = true;
            std::printf("[RecursiveHopf] Capture bundle requested for next confirmed submission.\n");
        } else if (key == GLFW_KEY_L) {
            const auto next = (static_cast<std::uint8_t>(app->recipe.placementMode) + 1U) % 3U;
            app->recipe.placementMode = static_cast<PlacementMode>(next);
            std::printf("[RecursiveHopf] Placement Mode: %s\n",
                        std::string(describePlacementMode(app->recipe.placementMode)).c_str());
        } else if (key == GLFW_KEY_F) {
            app->viewCullingEnabled = !app->viewCullingEnabled;
            std::printf("[RecursiveHopf] Coherent View-Cone & Projected-LOD Culling: %s\n",
                        app->viewCullingEnabled ? "ON" : "OFF");
        } else if (key == GLFW_KEY_C) {
            app->activePalette = (app->activePalette + 1) % static_cast<int>(kPalettes.size());
            std::printf("[RecursiveHopf] Palette: %s\n", kPalettes[app->activePalette].name);
        } else if (key == GLFW_KEY_W) {
            app->recipe.weaveAmplitude = (app->recipe.weaveAmplitude > 0.0) ? 0.0 : 0.038;
            std::printf("[RecursiveHopf] Woven Over/Under Mode: %s (amp=%.3f)\n",
                        app->recipe.weaveAmplitude > 0.0 ? "ON" : "OFF (Exact Circles)",
                        app->recipe.weaveAmplitude);
        } else if (key == GLFW_KEY_K) {
            app->recipe.conformalScaleExponent =
                (app->recipe.conformalScaleExponent > 0.0) ? 0.0 : 0.85;
            std::printf("[RecursiveHopf] Conformal Metric Scaling: %s (gamma=%.2f)\n",
                        app->recipe.conformalScaleExponent > 0.0 ? "ON" : "OFF",
                        app->recipe.conformalScaleExponent);
        } else if (key == GLFW_KEY_X) {
            const auto next = (static_cast<std::uint8_t>(app->markerMode) + 1U) % 4U;
            app->markerMode = static_cast<SiteMarkerMode>(next);
            std::printf("[RecursiveHopf] Site Markers: %s\n", markerModeName(app->markerMode));
        } else if (key == GLFW_KEY_G) {
            app->showSubstrate = !app->showSubstrate;
            std::printf("[RecursiveHopf] Substrate Clifford Torus: %s\n",
                        app->showSubstrate ? "SHOWN" : "HIDDEN");
        } else if (key == GLFW_KEY_O) {
            app->autoOrbit = !app->autoOrbit;
            std::printf("[RecursiveHopf] Auto-Orbit: %s\n", app->autoOrbit ? "ON" : "OFF");
        } else if (key == GLFW_KEY_R) {
            app->applyPreset(app->activePreset);
        } else if (key == GLFW_KEY_UP) {
            app->recipe.fibersPerFamily = std::min(kMaxFibersPerFamily, app->recipe.fibersPerFamily + 1U);
            std::printf("[RecursiveHopf] Fibers per family m = %u (B = %u)\n",
                        app->recipe.fibersPerFamily,
                        2U * app->recipe.fibersPerFamily * app->recipe.fibersPerFamily);
        } else if (key == GLFW_KEY_DOWN) {
            app->recipe.fibersPerFamily = std::max(1U, app->recipe.fibersPerFamily - 1U);
            std::printf("[RecursiveHopf] Fibers per family m = %u (B = %u)\n",
                        app->recipe.fibersPerFamily,
                        2U * app->recipe.fibersPerFamily * app->recipe.fibersPerFamily);
        } else if (key == GLFW_KEY_RIGHT_BRACKET) {
            app->recipe.logicalDepth = std::min(5U, app->recipe.logicalDepth + 1U);
            std::printf("[RecursiveHopf] Logical Depth D = %u\n", app->recipe.logicalDepth);
        } else if (key == GLFW_KEY_LEFT_BRACKET) {
            if (app->recipe.logicalDepth > 0U) --app->recipe.logicalDepth;
            std::printf("[RecursiveHopf] Logical Depth D = %u\n", app->recipe.logicalDepth);
        }
    }

    // Continuous parameter nudges (PRESS or REPEAT)
    if (key == GLFW_KEY_EQUAL) {
        app->recipe.childScale = std::clamp(app->recipe.childScale + 0.01, 0.03, 0.45);
        std::printf("[RecursiveHopf] Child Scale s = %.3f\n", app->recipe.childScale);
    } else if (key == GLFW_KEY_MINUS) {
        app->recipe.childScale = std::clamp(app->recipe.childScale - 0.01, 0.03, 0.45);
        std::printf("[RecursiveHopf] Child Scale s = %.3f\n", app->recipe.childScale);
    } else if (key == GLFW_KEY_APOSTROPHE) {
        app->recipe.childTwistRadians += 0.1;
        std::printf("[RecursiveHopf] Child Twist = %.2f rad\n", app->recipe.childTwistRadians);
    } else if (key == GLFW_KEY_SEMICOLON) {
        app->recipe.childTwistRadians -= 0.1;
        std::printf("[RecursiveHopf] Child Twist = %.2f rad\n", app->recipe.childTwistRadians);
    } else if (key == GLFW_KEY_PERIOD) {
        app->recipe.childNormalOffset = std::clamp(app->recipe.childNormalOffset + 0.01, -0.25, 0.25);
        std::printf("[RecursiveHopf] Normal Offset h = %.3f\n", app->recipe.childNormalOffset);
    } else if (key == GLFW_KEY_COMMA) {
        app->recipe.childNormalOffset = std::clamp(app->recipe.childNormalOffset - 0.01, -0.25, 0.25);
        std::printf("[RecursiveHopf] Normal Offset h = %.3f\n", app->recipe.childNormalOffset);
    }
}

void onMouseButton(GLFWwindow* window, int button, int action, int /*mods*/) {
    auto* app = static_cast<AppState*>(glfwGetWindowUserPointer(window));
    if (!app) return;
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        app->isOrbitDragging = (action == GLFW_PRESS);
        glfwGetCursorPos(window, &app->lastMouseX, &app->lastMouseY);
    } else if (button == GLFW_MOUSE_BUTTON_RIGHT) {
        app->isPanDragging = (action == GLFW_PRESS);
        glfwGetCursorPos(window, &app->lastMouseX, &app->lastMouseY);
    }
}

void onCursorPos(GLFWwindow* window, double xpos, double ypos) {
    auto* app = static_cast<AppState*>(glfwGetWindowUserPointer(window));
    if (!app || (!app->isOrbitDragging && !app->isPanDragging)) return;

    const double dx = xpos - app->lastMouseX;
    const double dy = ypos - app->lastMouseY;
    app->lastMouseX = xpos;
    app->lastMouseY = ypos;

    if (app->isOrbitDragging) {
        app->cameraYaw += static_cast<float>(dx) * 0.006f;
        app->cameraPitch = std::clamp(
            app->cameraPitch + static_cast<float>(dy) * 0.006f, -1.48f, 1.48f);
    } else if (app->isPanDragging) {
        const float panScale = app->cameraDistance * 0.0012f;
        const math::vec3 right(std::cos(app->cameraYaw), 0.0f, -std::sin(app->cameraYaw));
        const math::vec3 up(0.0f, 1.0f, 0.0f);
        app->cameraTarget -= right * static_cast<float>(dx) * panScale;
        app->cameraTarget += up * static_cast<float>(dy) * panScale;
    }
}

void onScroll(GLFWwindow* window, double /*xoffset*/, double yoffset) {
    auto* app = static_cast<AppState*>(glfwGetWindowUserPointer(window));
    if (!app) return;
    const float factor = std::pow(0.88f, static_cast<float>(yoffset));
    app->targetDistance = std::clamp(app->targetDistance * factor, 0.35f, 28.0f);
}

void printHelp(const char* prog) {
    std::printf("Usage: %s [options]\n", prog);
    std::printf("Interactive Recursive Counter-Winding Hopf Torus (Villarceau Fractal) Showcase\n\n");
    std::printf("Options:\n");
    std::printf("  --preset N          Select initial preset 1..8 (default: 1)\n");
    std::printf("  --load-recipe P     Load authored .epihopf recipe file\n");
    std::printf("  --save-recipe P     Save resolved recipe to .epihopf file\n");
    std::printf("  --placement MODE    Placement mode: uniform | conformal | clearance\n");
    std::printf("  --fibers M          Fibers per family m in 1..8\n");
    std::printf("  --depth D           Logical recursion depth D in 0..8\n");
    std::printf("  --scale S           Child contraction scale in (0, 1)\n");
    std::printf("  --twist RAD         Child tangent twist in radians\n");
    std::printf("  --offset H          Child normal offset\n");
    std::printf("  --weave AMP         Normal over/under weave amplitude\n");
    std::printf("  --conformal-exp G   Stereographic conformal metric exponent\n");
    std::printf("  --substrate         Show translucent Clifford torus substrate\n");
    std::printf("  --sbs, --stereo     Enable Stereoscopic 3D Side-By-Side mode\n");
    std::printf("  --capture-dir DIR   Directory for submission-joined capture bundles\n");
    std::printf("  --frames N          Run N frames and exit cleanly\n");
    std::printf("  --headless-check    Verify OpenCL/CPU grammar & render batches without a window\n");
    std::printf("  --help, -h          Show this help\n");
}

} // namespace

int main(int argc, char** argv) try {
    AppState appState{};
    int maxFrames = -1;
    bool headlessCheck = false;
    std::filesystem::path saveRecipePath{};

    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            printHelp(argv[0]);
            return 0;
        } else if (arg == "--headless-check") {
            headlessCheck = true;
        } else if (arg == "--substrate") {
            appState.showSubstrate = true;
        } else if (arg == "--sbs" || arg == "--stereo") {
            appState.stereoSideBySide = true;
        } else if (arg == "--load-recipe" && i + 1 < argc) {
            appState.recipe = loadRecipeFile(std::filesystem::path(argv[++i]));
        } else if (arg == "--save-recipe" && i + 1 < argc) {
            saveRecipePath = std::filesystem::path(argv[++i]);
        } else if (arg == "--placement" && i + 1 < argc) {
            appState.recipe.placementMode = parsePlacementMode(argv[++i]);
        } else if (arg == "--capture-dir" && i + 1 < argc) {
            appState.captureOutputRoot = std::filesystem::path(argv[++i]);
            appState.pendingCapture = true;
        } else if (arg == "--preset" && i + 1 < argc) {
            appState.applyPreset(std::atoi(argv[++i]) - 1);
        } else if (arg == "--fibers" && i + 1 < argc) {
            appState.recipe.fibersPerFamily = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--depth" && i + 1 < argc) {
            appState.recipe.logicalDepth = static_cast<std::uint32_t>(std::atoi(argv[++i]));
        } else if (arg == "--scale" && i + 1 < argc) {
            appState.recipe.childScale = std::atof(argv[++i]);
        } else if (arg == "--twist" && i + 1 < argc) {
            appState.recipe.childTwistRadians = std::atof(argv[++i]);
        } else if (arg == "--offset" && i + 1 < argc) {
            appState.recipe.childNormalOffset = std::atof(argv[++i]);
        } else if (arg == "--weave" && i + 1 < argc) {
            appState.recipe.weaveAmplitude = std::atof(argv[++i]);
        } else if (arg == "--conformal-exp" && i + 1 < argc) {
            appState.recipe.conformalScaleExponent = std::atof(argv[++i]);
        } else if (arg == "--frames" && i + 1 < argc) {
            maxFrames = std::atoi(argv[++i]);
        }
    }

    if (!saveRecipePath.empty()) {
        saveRecipeFile(saveRecipePath, appState.recipe, kPresets[appState.activePreset].name);
    }

    if (headlessCheck) {
        RecursiveHopfOpenClProducer producer{};
        const auto delivery = producer.produce(appState.recipe, 0.25);
        TraversalBudget budget{};
        budget.includeCrossings = true;
        budget.includeInterstitials = true;
        const auto traversal = delivery.grammar.traverse(budget);
        RecursiveHopfRenderOptions renderOpts{};
        renderOpts.budget = budget;
        renderOpts.palette = kPalettes[appState.activePalette].palette;
        const auto batches = RecursiveHopfTorusRenderBridge::buildRenderBatches(
            delivery.grammar, traversal, renderOpts);
        std::printf("[RecursiveHopf Headless Check] Producer=%s | gen=%u | m=%u | D=%u | B=%u | "
                    "placement=%s | visitedNodes=%u | emittedFibers=%u | crossings=%zu | interstitials=%zu\n",
                    producer.deviceDescription().c_str(),
                    delivery.generation,
                    appState.recipe.fibersPerFamily,
                    appState.recipe.logicalDepth,
                    delivery.grammar.counts().childrenPerNode,
                    std::string(describePlacementMode(appState.recipe.placementMode)).c_str(),
                    batches.visitedNodes,
                    batches.emittedFibers,
                    batches.crossingMarkers.size(),
                    batches.interstitialMarkers.size());
        return (batches.emittedFibers > 0U && gpu_abi::isValid(delivery.gpuGrammar)) ? 0 : 1;
    }

    std::filesystem::path shaderDir;
    if (argc > 0 && argv[0] != nullptr) {
        auto candidate = std::filesystem::weakly_canonical(
            std::filesystem::path(argv[0])).parent_path() / "shaders";
        if (std::filesystem::exists(candidate / "mesh.vert.MGFX_MESH_STABLE_BASE_1.spv")) {
            shaderDir = candidate;
        }
    }
    if (shaderDir.empty() && std::filesystem::exists("build/mgfx-launcher/shaders/mesh.vert.MGFX_MESH_STABLE_BASE_1.spv")) {
        shaderDir = "build/mgfx-launcher/shaders";
    }
    if (shaderDir.empty()) {
        shaderDir = "shaders";
    }

    vk::Context ctx(vk::Context::CreateInfo{
        .width = 2560,
        .height = 1440,
        .title = "mGFX / epiC — Recursive Counter-Winding Hopf Torus (Villarceau Fractal)",
        .enableValidation = false,
        .shaderBinaryDirectory = shaderDir,
    });
    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    RecursiveHopfOpenClProducer::Config producerConfig{};
    producerConfig.requiredDeviceUuid = vk::queryPhysicalDeviceUuid(ctx.device().physical());
    RecursiveHopfOpenClProducer producer(producerConfig);

    glfwSetWindowUserPointer(ctx.window().glfw(), &appState);
    glfwSetKeyCallback(ctx.window().glfw(), onKey);
    glfwSetMouseButtonCallback(ctx.window().glfw(), onMouseButton);
    glfwSetCursorPosCallback(ctx.window().glfw(), onCursorPos);
    glfwSetScrollCallback(ctx.window().glfw(), onScroll);

    Engine::Config cfg{};
    cfg.validateShaderContract = true;
    cfg.quality = RenderQuality::basic();
    cfg.quality.bloomEnabled = true;
    cfg.quality.translucentEnabled = true;
    // [EDUCATIONAL NOTE — Consumer-Qualified Refraction Pass Admission]
    // FramePassAdmissionPolicy qualifies `refractionEnabled` by `hasRefractionConsumers`:
    // when the Clifford torus substrate (`G`) is hidden, zero transmissive materials are
    // queued and `OpaqueSceneCopy` is omitted at zero GPU cost; when `G` is toggled on,
    // the substrate's dielectric material (`ior = 1.45, transmissionFactor = 0.78`)
    // automatically activates `OpaqueSceneCopy` and `kFeatureFlagRefraction`.
    cfg.quality.refractionEnabled = true;
#ifdef MGFX_DEMO_SHADER_DIR
    cfg.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
#endif
#ifdef MGFX_DEMO_FONT_PATH
    cfg.text.fontPath = MGFX_DEMO_FONT_PATH;
    cfg.text.fontPixelHeight = 22.0f;
#endif
    Engine engine(ctx, swap, loop, cfg);

    pbr::Atmosphere atmo{};
    atmo.horizonTint = math::vec3(0.0f);
    atmo.zenithTint = math::vec3(0.0f);
    atmo.groundTint = math::vec3(0.0f);
    atmo.worldRadiance = 0.0f;
    engine.setAtmosphere(atmo);

    pbr::LightSourceRegistry reg{};
    reg.slots[0].kind = pbr::LightKind::Directional;
    reg.slots[0].positionOrDirection = glm::normalize(math::vec3(-0.55f, -0.82f, 0.90f));
    reg.slots[0].color = math::vec3(0.88f, 0.94f, 1.00f);
    reg.slots[0].radiance = 4.6f;
    reg.slots[1].kind = pbr::LightKind::Directional;
    reg.slots[1].positionOrDirection = glm::normalize(math::vec3(0.80f, 0.55f, -0.60f));
    reg.slots[1].color = math::vec3(1.00f, 0.84f, 0.62f);
    reg.slots[1].radiance = 2.1f;
    engine.setLights(reg);

    RecursiveHopfExternalGrammarTransport externalGrammar(ctx, producer);
    RecursiveHopfTorusRenderBridge bridge{};

    std::printf("===========================================================================\n");
    std::printf("  Recursive Counter-Winding Hopf Torus — Villarceau Fractal Generator\n");
    std::printf("  Producer: %s\n", producer.deviceDescription().c_str());
    std::printf("  Device selection: %s\n", producer.deviceSelectionDiagnostic().c_str());
    std::printf("  Controls:\n");
    std::printf("    1..8 / Left / Right : Select Mathematical Preset\n");
    std::printf("    Up / Down           : Fibers per family m (1..8), B = 2m^2\n");
    std::printf("    [ / ]               : Recursion depth D (0..5)\n");
    std::printf("    - / =               : Interstitial child scale s\n");
    std::printf("    ; / '               : Child tangent twist angle\n");
    std::printf("    , / .               : Child outward normal offset\n");
    std::printf("    L                   : Cycle Placement Mode (Uniform / Conformal / Strict Clearance)\n");
    std::printf("    F                   : Toggle Coherent View-Cone & Projected-LOD Culling\n");
    std::printf("    P                   : Toggle Stereoscopic 3D Side-By-Side (SBS) Mode\n");
    std::printf("    S                   : Save Submission-Joined Capture Bundle (.epihopf + JSON + receipt)\n");
    std::printf("    W / K / X / G / C   : Weave / Conformal / Markers / Torus Substrate / Palette\n");
    std::printf("    Space / O / R       : Pause / Auto-Orbit / Reset\n");
    std::printf("===========================================================================\n");

    auto lastTime = std::chrono::steady_clock::now();
    int renderedFrames = 0;
    bool captureFailed = false;
    std::optional<epi_sculpt::recursive_hopf::RecursiveHopfDelivery> activeDelivery{};
    Recipe lastProducedRecipe{};

    while (!ctx.shouldClose()) {
        ctx.pollEvents();

        const auto now = std::chrono::steady_clock::now();
        const float dt = std::clamp(
            std::chrono::duration<float>(now - lastTime).count(), 0.0f, 0.1f);
        lastTime = now;

        if (!appState.paused) {
            appState.domainTime += static_cast<double>(dt) * appState.speedMultiplier;
        }
        if (appState.autoOrbit && !appState.isOrbitDragging) {
            appState.cameraYaw += dt * 0.14f;
        }
        appState.cameraDistance += (appState.targetDistance - appState.cameraDistance)
            * std::clamp(dt * 8.0f, 0.0f, 1.0f);

        const float cy = std::cos(appState.cameraPitch);
        const float sy = std::sin(appState.cameraPitch);
        const float cx = std::sin(appState.cameraYaw);
        const float cz = std::cos(appState.cameraYaw);

        const math::vec3 eye = appState.cameraTarget + math::vec3(
            appState.cameraDistance * cy * cx,
            appState.cameraDistance * sy,
            appState.cameraDistance * cy * cz);

        const float fovYRad = math::radians(50.0f);
        Camera cam{
            .eye = eye,
            .target = appState.cameraTarget,
            .fovYRad = fovYRad,
        };

        // Derive parallel-axis stereo eye cameras (64mm IPD) when SBS is enabled
        const math::vec3 viewForward = glm::normalize(appState.cameraTarget - eye);
        const math::vec3 viewRight = glm::normalize(glm::cross(viewForward, math::vec3(0.0f, 1.0f, 0.0f)));
        const math::vec3 halfIpdOffset = viewRight * 0.032f;
        Camera leftEyeCam = cam;
        leftEyeCam.eye = eye - halfIpdOffset;
        leftEyeCam.target = appState.cameraTarget - halfIpdOffset;
        Camera rightEyeCam = cam;
        rightEyeCam.eye = eye + halfIpdOffset;
        rightEyeCam.target = appState.cameraTarget + halfIpdOffset;

        RecursiveHopfRenderOptions renderOpts{};
        renderOpts.palette = kPalettes[appState.activePalette].palette;
        renderOpts.siteMarkerMode = appState.markerMode;
        renderOpts.showSubstrateTorus = appState.showSubstrate;
        renderOpts.budget.maxDepth = appState.recipe.logicalDepth;
        renderOpts.budget.maxNodes = 4096U;
        renderOpts.budget.maxFibers = 32768U;
        renderOpts.budget.minWorldScale = 4.0e-4;
        renderOpts.budget.enableViewCulling = appState.viewCullingEnabled;
        renderOpts.budget.minProjectedRadiusPixels = 0.85;

        // [EDUCATIONAL NOTE — Domain Publication vs Presentation Derivation]
        // Mathematical Concept: A paused session (`appState.paused`) with an unchanged recipe
        // represents a stationary point in the domain parameter space (Recipe, t).
        // Logical Invariant: Only advance `delivery.generation` when domain time advances or
        // when interactive recipe edits require a zero-dt preview re-evaluation.
        // Publish the small OpenCL grammar, never a host-read-back instance array.
        // Vulkan derives eligible instance streams locally; camera/culling/palette
        // changes belong to the bridge and do not consume domain generations.
        const bool needsProduction =
            !activeDelivery.has_value()
            || !appState.paused
            || !(appState.recipe == lastProducedRecipe);
        if (needsProduction) {
            activeDelivery = producer.produce(appState.recipe, appState.domainTime);
            lastProducedRecipe = appState.recipe;
        }
        const auto& delivery = *activeDelivery;
        const bool externalEligible = RecursiveHopfTorusRenderBridge::acceptsDeviceLocalDelivery(delivery, renderOpts);
        if (externalEligible) static_cast<void>(externalGrammar.publish(delivery));

        RecursiveHopfRenderBatches lastStats{};
        auto drawCallback = [&](Drawable& draw) {
            // Target admission may retain a previous scale, split odd SBS widths,
            // or select XR views. Derive from the exact family used by rasterization,
            // after admission but without advancing domain production/cadence.
            const auto& views = draw.frameViews();
            renderOpts.budget.eyeCount = renderOpts.budget.enableViewCulling ? views.count : 0U;
            for (std::uint32_t eyeIndex = 0; eyeIndex < renderOpts.budget.eyeCount; ++eyeIndex) {
                renderOpts.budget.eyes[eyeIndex] =
                    RecursiveHopfTorusRenderBridge::makeObservationEye(views.views[eyeIndex]);
            }
            if (views.count > 0U) {
                auto nativeGrammar = externalGrammar.prepare(draw.engine(), externalEligible ? &delivery : nullptr);
                lastStats = bridge.drawDelivery(draw, delivery, renderOpts, std::move(nativeGrammar));
            } else {
                lastStats.submissionDeferred = true;
            }

            char hud1[360];
            std::snprintf(
                hud1, sizeof(hud1),
                "PRESET [%d/%zu]: %s  |  m=%u  B=%u  D=%u (obs=%u)  |  s=%.3f  |  %s",
                appState.activePreset + 1,
                kPresets.size(),
                kPresets[appState.activePreset].name,
                appState.recipe.fibersPerFamily,
                delivery.grammar.counts().childrenPerNode,
                appState.recipe.logicalDepth,
                lastStats.deepestObservedDepth,
                appState.recipe.childScale,
                std::string(describePlacementMode(appState.recipe.placementMode)).c_str());

            char hud2[360];
            std::snprintf(
                hud2, sizeof(hud2),
                "NODES: %u (cull:%u lod:%u)  |  FIBERS: %u  |  %s  |  %s (%.2f ms) / %s",
                lastStats.visitedNodes,
                lastStats.frustumCulledNodes,
                lastStats.lodCulledNodes,
                lastStats.emittedFibers,
                appState.stereoSideBySide ? "SBS-3D" : "MONO",
                delivery.producedByOpenCl ? "OpenCL" : "CPU-Oracle",
                delivery.evaluationMilliseconds,
                lastStats.submissionDeferred ? "Geometry deferred"
                    : (lastStats.externalGrammar ? "External grammar / device instances"
                        : (lastStats.deviceLocalInstanceStream ? "Host grammar / device instances" : "CPU instances")));

            char hud3[360];
            std::snprintf(
                hud3, sizeof(hud3),
                "KEYS: 1-8:Preset | Up/Down:m | [/]:Depth | L:Placement | F:Cull | P:SBS | S:Capture | W:Weave | K:Conf | X:Markers | G:Torus");

            draw.drawText(hud1, math::vec2(26.0f, 26.0f), 20.5f);
            draw.drawText(hud2, math::vec2(26.0f, 53.0f), 17.0f);
            draw.drawText(hud3, math::vec2(26.0f, 78.0f), 15.5f);
        };

        const vk::FrameOutcome outcome = appState.stereoSideBySide
            ? engine.runStereoFrame(leftEyeCam, rightEyeCam, drawCallback)
            : engine.runFrame(cam, drawCallback);

        if (appState.pendingCapture && vk::frameOutcomeSubmitted(outcome)) {
            appState.pendingCapture = false;
            ++appState.captureCounter;
            char bundleName[128];
            std::snprintf(
                bundleName, sizeof(bundleName),
                "recursive_hopf_%03u_gen%u",
                appState.captureCounter,
                delivery.generation);
            const auto bundleDir = appState.captureOutputRoot / bundleName;
            const auto traversal = delivery.grammar.traverse(renderOpts.budget);
            CaptureObservationMetadata meta{
                .generation = delivery.generation,
                .producerDevice = producer.deviceDescription(),
                .producedByOpenCl = delivery.producedByOpenCl,
                .evaluationMilliseconds = delivery.evaluationMilliseconds,
                .stereoSideBySide = appState.stereoSideBySide,
                .presentationConfirmed = vk::frameOutcomePresentationConfirmed(outcome),
                .submissionSerial = loop.lastSubmittedSerial(),
                .presetName = kPresets[appState.activePreset].name,
                .paletteName = kPalettes[appState.activePalette].name,
                .instanceStream = lastStats.submissionDeferred ? "deferred"
                    : (lastStats.externalGrammar ? "external-grammar-device-instances"
                        : (lastStats.deviceLocalInstanceStream ? "device-local-grammar-expansion" : "cpu-frame-arena")),
                .submittedInstanceCount = lastStats.submissionDeferred ? 0U : lastStats.emittedFibers,
                .submittedNodeCount = lastStats.submissionDeferred ? 0U : lastStats.visitedNodes,
                .geometrySubmissionDeferred = lastStats.submissionDeferred,
                .openClMatchesPresentationDevice = producer.requiredDeviceUuidMatched(),
                .externalGrammarAllocation = lastStats.externalGrammar
                    ? std::optional<std::uint64_t>(lastStats.externalGrammarAllocation) : std::nullopt,
                .externalGrammarHandoff = lastStats.externalGrammar
                    ? std::optional<std::uint64_t>(lastStats.externalGrammarHandoff) : std::nullopt,
            };
            try {
                writeCaptureBundle(bundleDir, delivery.grammar, renderOpts.budget, traversal, meta);
                std::printf("[RecursiveHopf] Wrote submission-joined metadata bundle: %s\n",
                            bundleDir.string().c_str());
            } catch (const std::exception& error) {
                captureFailed = true;
                std::fprintf(stderr, "[RecursiveHopf] Capture publication failed for %s: %s\n",
                             bundleDir.string().c_str(), error.what());
            }
        }

        ++renderedFrames;
        if (maxFrames > 0 && renderedFrames >= maxFrames) {
            break;
        }
    }

    engine.waitIdle();
    return captureFailed ? 1 : 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx_demo_recursive_hopf_torus] fatal: %s\n", e.what());
    return 1;
}

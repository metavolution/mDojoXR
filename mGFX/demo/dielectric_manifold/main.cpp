// demo/dielectric_manifold/main.cpp — Dielectric Manifold 3D Volumetric Raymarching Demo
//
// Inspired by:
//   f z,d
//   @(40)
//   {
//     f3 p = z * nor(2*C.rgb - R.xyy), t=p
//     d=3; @(6) d+=d,
//     p += sin(p.zxy*d+z-T) / d
//     z += abs(1-len(p.xy))/3;
//     O += .002*(1+cos(9/z-T))/abs(f4(t.xy,-t)-1)
//   }
//   O = tanh(O+.1*len(O));
//
// Implemented via Vulkan 1.3 Dynamic Rendering with real-time interactive parameter
// modulation, camera orbital navigation, and high-performance fullscreen volumetric raymarching.

#include <cmath>
#include <cstdio>
#include <vector>
#include <string>
#include <algorithm>
#include <GLFW/glfw3.h>

#include "mgfx/vk/Context.h"
#include "mgfx/vk/Swapchain.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/math/Types.h"

using namespace mgfx;

namespace {

struct DielectricPushConstants {
    math::vec4 resolutionTime; // xy = resolution, z = time, w = timeScale
    math::vec4 camPos;         // xyz = camera origin, w = unused
    math::vec4 camTarget;      // xyz = camera target, w = fovY radians
    math::vec4 paletteControl; // x = freqMul (9.0), y = stepScale (1/3), z = accumGain (0.002), w = glowPower (1.0)
    math::vec4 modulation;     // x = inner freq d (3.0), y = outerSteps (40.0), z = innerSteps (6.0), w = colorRotate (1.0)
};

static_assert(sizeof(DielectricPushConstants) == 80, "DielectricPushConstants must be 80 bytes (fits in 128B push constant range)");

struct DemoState {
    float timeScale = 1.0f;
    float camDistance = 0.0f;
    float camYaw = 0.0f;
    float camPitch = 0.0f;
    bool paused = false;
    float customTime = 0.0f;
    
    // Mathematical parameters
    float freqMultiplier = 9.0f;
    float stepScale = 1.0f / 3.0f;
    float accumGain = 0.002f;
    float glowPower = 1.0f;
    float innerFreqD = 3.0f;
    float outerSteps = 40.0f;
    float innerSteps = 6.0f;
    float colorRotateSpeed = 1.0f;
    
    // Mouse dragging
    bool mousePressed = false;
    double lastMouseX = 0.0;
    double lastMouseY = 0.0;
} g_state;

void onKey(GLFWwindow* window, int key, int scancode, int action, int mods) {
    (void)scancode;
    (void)mods;
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return;

    switch (key) {
        case GLFW_KEY_ESCAPE:
        case GLFW_KEY_Q:
            glfwSetWindowShouldClose(window, GLFW_TRUE);
            break;
        case GLFW_KEY_SPACE:
            g_state.paused = !g_state.paused;
            std::printf("[Dielectric] Paused: %s\n", g_state.paused ? "YES" : "NO");
            break;
        case GLFW_KEY_KP_MULTIPLY:
        case GLFW_KEY_P:
            g_state.paused = !g_state.paused;
            std::printf("[Dielectric] Pause toggled: %s\n", g_state.paused ? "PAUSED" : "RUNNING");
            break;
        case GLFW_KEY_KP_ADD:
        case GLFW_KEY_EQUAL:
            g_state.timeScale = std::min(g_state.timeScale * 1.25f, 10.0f);
            std::printf("[Dielectric] Speed: %.2fx\n", g_state.timeScale);
            break;
        case GLFW_KEY_KP_SUBTRACT:
        case GLFW_KEY_MINUS:
            g_state.timeScale = std::max(g_state.timeScale * 0.8f, 0.05f);
            std::printf("[Dielectric] Speed: %.2fx\n", g_state.timeScale);
            break;
        case GLFW_KEY_1:
            // Preset 1: Default canonical Dielectric Manifold
            g_state.freqMultiplier = 9.0f;
            g_state.stepScale = 1.0f / 3.0f;
            g_state.innerFreqD = 3.0f;
            g_state.outerSteps = 40.0f;
            g_state.innerSteps = 6.0f;
            g_state.accumGain = 0.002f;
            g_state.glowPower = 1.0f;
            std::printf("[Dielectric Preset 1] Canonical Form (d=3, outer=40, inner=6, freq=9)\n");
            break;
        case GLFW_KEY_2:
            // Preset 2: High-Density Crystalline Resonance
            g_state.freqMultiplier = 14.0f;
            g_state.stepScale = 0.22f;
            g_state.innerFreqD = 4.0f;
            g_state.outerSteps = 50.0f;
            g_state.innerSteps = 7.0f;
            g_state.accumGain = 0.0016f;
            g_state.glowPower = 1.3f;
            std::printf("[Dielectric Preset 2] High-Density Crystalline (d=4, outer=50, inner=7, freq=14)\n");
            break;
        case GLFW_KEY_3:
            // Preset 3: Deep Hyperbolic Filament Swirl
            g_state.freqMultiplier = 6.0f;
            g_state.stepScale = 0.45f;
            g_state.innerFreqD = 2.0f;
            g_state.outerSteps = 35.0f;
            g_state.innerSteps = 5.0f;
            g_state.accumGain = 0.003f;
            g_state.glowPower = 1.1f;
            std::printf("[Dielectric Preset 3] Deep Hyperbolic Filament (d=2, outer=35, inner=5, freq=6)\n");
            break;
        case GLFW_KEY_4:
            // Preset 4: Ultra-Fine Quantum Lattice
            g_state.freqMultiplier = 18.0f;
            g_state.stepScale = 0.18f;
            g_state.innerFreqD = 5.0f;
            g_state.outerSteps = 60.0f;
            g_state.innerSteps = 8.0f;
            g_state.accumGain = 0.0012f;
            g_state.glowPower = 1.5f;
            std::printf("[Dielectric Preset 4] Ultra-Fine Quantum Lattice (d=5, outer=60, inner=8, freq=18)\n");
            break;
        case GLFW_KEY_R:
            g_state.camYaw = 0.0f;
            g_state.camPitch = 0.0f;
            g_state.camDistance = 0.0f;
            g_state.customTime = 0.0f;
            std::printf("[Dielectric] Reset camera and timeline\n");
            break;
        default:
            break;
    }
}

void onMouseButton(GLFWwindow* window, int button, int action, int mods) {
    (void)mods;
    if (button == GLFW_MOUSE_BUTTON_LEFT) {
        if (action == GLFW_PRESS) {
            g_state.mousePressed = true;
            glfwGetCursorPos(window, &g_state.lastMouseX, &g_state.lastMouseY);
        } else if (action == GLFW_RELEASE) {
            g_state.mousePressed = false;
        }
    }
}

void onCursorPos(GLFWwindow* window, double xpos, double ypos) {
    (void)window;
    if (g_state.mousePressed) {
        double dx = xpos - g_state.lastMouseX;
        double dy = ypos - g_state.lastMouseY;
        g_state.lastMouseX = xpos;
        g_state.lastMouseY = ypos;

        g_state.camYaw += static_cast<float>(dx) * 0.008f;
        g_state.camPitch += static_cast<float>(dy) * 0.008f;
        g_state.camPitch = std::clamp(g_state.camPitch, -1.45f, 1.45f);
    }
}

void onScroll(GLFWwindow* window, double xoffset, double yoffset) {
    (void)window;
    (void)xoffset;
    g_state.camDistance -= static_cast<float>(yoffset) * 0.15f;
    g_state.camDistance = std::clamp(g_state.camDistance, -4.0f, 4.0f);
}

} // namespace

int main(int argc, char** argv) try {
    (void)argc;
    (void)argv;

    std::printf("===================================================================\n");
    std::printf("  mGFX — Dielectric Manifold 3D Volumetric Raymarching Demo\n");
    std::printf("  Controls:\n");
    std::printf("    Left Mouse Drag : Orbit Camera (Yaw / Pitch)\n");
    std::printf("    Mouse Scroll    : Zoom (Distance)\n");
    std::printf("    1 / 2 / 3 / 4   : Mathematical Presets\n");
    std::printf("    +/- or Numpad   : Speed Up / Slow Down Simulation\n");
    std::printf("    Space / P / *   : Pause / Resume Timeline\n");
    std::printf("    R               : Reset Camera & Time\n");
    std::printf("    Q / ESC         : Quit\n");
    std::printf("===================================================================\n");

    vk::Context ctx(vk::Context::CreateInfo{
        .width = 2560,
        .height = 1440,
        .title = "mGFX — Dielectric Manifold 3D Volumetric Demo",
        .enableValidation = false,
        .desktopFullscreenWindowed = true,
    });

    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);

    // Attach GLFW callbacks
    if (ctx.hasWindow() && ctx.window().glfw()) {
        GLFWwindow* win = ctx.window().glfw();
        glfwSetKeyCallback(win, onKey);
        glfwSetMouseButtonCallback(win, onMouseButton);
        glfwSetCursorPosCallback(win, onCursorPos);
        glfwSetScrollCallback(win, onScroll);
    }

    // Determine shader path
    std::string vertSpv = "shaders/post.vert.spv";
    std::string fragSpv = "shaders/dielectric_manifold.frag.spv";
    
    // Check if shaders exist in current build directory
    FILE* fTest = std::fopen(fragSpv.c_str(), "rb");
    if (!fTest) {
        fragSpv = "mGFX/build/shaders/dielectric_manifold.frag.spv";
        vertSpv = "mGFX/build/shaders/post.vert.spv";
        fTest = std::fopen(fragSpv.c_str(), "rb");
        if (!fTest) {
            fragSpv = "../shaders/dielectric_manifold.frag.spv";
            vertSpv = "../shaders/post.vert.spv";
        } else {
            std::fclose(fTest);
        }
    } else {
        std::fclose(fTest);
    }

    // Pipeline configuration: Dynamic rendering to swapchain, no vertex input (uses gl_VertexIndex)
    vk::Pipeline::CreateInfo pipeInfo{};
    pipeInfo.vertexShaderPath = vertSpv;
    pipeInfo.fragmentShaderPath = fragSpv;
    pipeInfo.vertexInput = vk::VertexInputDescription{}; // Empty for fullscreen triangle
    pipeInfo.colorFormat = swap.colorFormat();
    pipeInfo.depthFormat = VK_FORMAT_UNDEFINED;
    pipeInfo.depthTest = false;
    pipeInfo.depthWrite = false;
    pipeInfo.cullMode = VK_CULL_MODE_NONE;
    pipeInfo.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    pipeInfo.pushConstantSize = sizeof(DielectricPushConstants);
    pipeInfo.pushConstantStages = VK_SHADER_STAGE_FRAGMENT_BIT;

    vk::Pipeline pipeline(ctx, pipeInfo);

    double lastTime = glfwGetTime();

    while (!ctx.window().shouldClose()) {
        ctx.window().pollEvents();

        double currentTime = glfwGetTime();
        float dt = static_cast<float>(currentTime - lastTime);
        lastTime = currentTime;
        dt = std::clamp(dt, 0.0f, 0.1f);

        if (!g_state.paused) {
            g_state.customTime += dt * g_state.timeScale;
        }

        // Automatic slow drift when not interacting
        float currentYaw = g_state.camYaw;
        if (!g_state.mousePressed) {
            currentYaw += g_state.customTime * 0.08f;
        }

        loop.drawFrame([&](const vk::FrameContext& fc) {
            DielectricPushConstants pc{};
            pc.resolutionTime = math::vec4(
                static_cast<float>(fc.extent.width),
                static_cast<float>(fc.extent.height),
                g_state.customTime,
                1.0f
            );
            pc.camPos = math::vec4(0.0f, 0.0f, g_state.camDistance, 0.0f);
            pc.camTarget = math::vec4(currentYaw, g_state.camPitch, 0.0f, math::radians(60.0f));
            pc.paletteControl = math::vec4(
                g_state.freqMultiplier,
                g_state.stepScale,
                g_state.accumGain,
                g_state.glowPower
            );
            pc.modulation = math::vec4(
                g_state.innerFreqD,
                g_state.outerSteps,
                g_state.innerSteps,
                g_state.colorRotateSpeed
            );

            // Dynamic rendering to swapchain
            VkRenderingAttachmentInfo colorAtt{};
            colorAtt.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            colorAtt.imageView = fc.swapchainImageView;
            colorAtt.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            colorAtt.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            colorAtt.clearValue.color = { { 0.0f, 0.0f, 0.0f, 1.0f } };

            VkRenderingInfo renderInfo{};
            renderInfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            renderInfo.renderArea.offset = {0, 0};
            renderInfo.renderArea.extent = fc.extent;
            renderInfo.layerCount = 1;
            renderInfo.colorAttachmentCount = 1;
            renderInfo.pColorAttachments = &colorAtt;
            renderInfo.pDepthAttachment = nullptr;

            vkCmdBeginRendering(fc.cmd, &renderInfo);

            pipeline.bindAndSetViewport(fc.cmd, fc.extent);

            vkCmdPushConstants(
                fc.cmd,
                pipeline.layout(),
                VK_SHADER_STAGE_FRAGMENT_BIT,
                0,
                sizeof(pc),
                &pc
            );

            // Draw full-screen triangle (3 vertices, 0 instances)
            vkCmdDraw(fc.cmd, 3, 1, 0, 0);

            vkCmdEndRendering(fc.cmd);
        });
    }

    loop.waitIdle();
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[dielectric_manifold_demo] fatal: %s\n", e.what());
    return 1;
}

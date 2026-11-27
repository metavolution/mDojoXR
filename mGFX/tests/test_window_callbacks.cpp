// Native regression: application input data must survive Window callbacks.
#include "mgfx/vk/Window.h"
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <stdexcept>
#include <thread>

int main() try {
    mgfx::vk::Window window({.width = 320, .height = 240,
                            .title = "Window callback ownership regression",
                            .visible = false});
    std::array<unsigned char, 128> appState;
    appState.fill(0xA5);
    const auto expected = appState;
    glfwSetWindowUserPointer(window.glfw(), appState.data());
    (void)window.consumeResizedFlag();
    window.requestResize(401, 301);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    bool observed = false;
    do {
        window.pollEvents();
        int width = 0, height = 0, logicalWidth = 0, logicalHeight = 0;
        glfwGetFramebufferSize(window.glfw(), &width, &height);
        glfwGetWindowSize(window.glfw(), &logicalWidth, &logicalHeight);
        if (window.consumeResizedFlag() && logicalWidth == 401 && logicalHeight == 301
            && width > 0 && height > 0
            && window.framebufferSize() == std::pair{width, height}) {
            observed = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < deadline);
    if (!observed) throw std::runtime_error("native framebuffer resize was not observed");
    if (appState != expected || glfwGetWindowUserPointer(window.glfw()) != appState.data())
        throw std::runtime_error("native callback modified application user data");
    std::puts("Window callbacks: native resize updated owner without modifying application user data");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}

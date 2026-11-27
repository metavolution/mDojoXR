// mgfx/vk/AndroidWindow.cpp — Android native app window + Vulkan surface creation.

#ifdef ANDROID

#include "mgfx/vk/AndroidWindow.h"
#include "mgfx/vk/Common.h"

#include <android_native_app_glue.h>
#include <android/log.h>
#include <vulkan/vulkan_android.h>

#include <stdexcept>
#include <string>

namespace mgfx::vk {

AndroidWindow::AndroidWindow(android_app* app) : m_app(app) {
    if (!m_app) {
        throw std::runtime_error("AndroidWindow requires a valid android_app pointer");
    }
    m_app->userData = this;
    m_app->onAppCmd = AndroidWindow::onAppCmd;

    // Block until the window is initialized
    while (!m_app->window && !m_app->destroyRequested) {
        pollEvents();
    }
}

AndroidWindow::~AndroidWindow() {
    if (m_app) {
        m_app->userData = nullptr;
        m_app->onAppCmd = nullptr;
    }
}

bool AndroidWindow::shouldClose() const {
    return m_app->destroyRequested || m_shouldClose;
}

void AndroidWindow::pollEvents() const {
    int events;
    android_poll_source* source;
    while (ALooper_pollOnce(0, nullptr, &events, (void**)&source) >= 0) {
        if (source) {
            source->process(m_app, source);
        }
        if (m_app->destroyRequested) {
            m_shouldClose = true;
            return;
        }
    }
}

void AndroidWindow::waitEvents() const {
    int events;
    android_poll_source* source;
    if (ALooper_pollOnce(-1, nullptr, &events, (void**)&source) >= 0) {
        if (source) {
            source->process(m_app, source);
        }
    }
}

std::pair<int, int> AndroidWindow::framebufferSize() const {
    return {m_width, m_height};
}

bool AndroidWindow::consumeResizedFlag() noexcept {
    bool was = m_resized;
    m_resized = false;
    return was;
}

std::vector<const char*> AndroidWindow::requiredInstanceExtensions() {
    return { "VK_KHR_surface", "VK_KHR_android_surface" };
}

VkSurfaceKHR AndroidWindow::createSurface(VkInstance instance) const {
    if (!m_app->window) {
        throw std::runtime_error("AndroidWindow::createSurface: ANativeWindow is null");
    }
    VkAndroidSurfaceCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    info.window = m_app->window;

    VkSurfaceKHR surface = VK_NULL_HANDLE;
    auto func = (PFN_vkCreateAndroidSurfaceKHR)vkGetInstanceProcAddr(instance, "vkCreateAndroidSurfaceKHR");
    if (!func) {
        throw std::runtime_error("vkCreateAndroidSurfaceKHR extension not present");
    }
    VK_CHECK(func(instance, &info, nullptr, &surface));
    return surface;
}

void AndroidWindow::onAppCmd(android_app* app, int32_t cmd) {
    auto* self = static_cast<AndroidWindow*>(app->userData);
    if (!self) return;

    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (app->window) {
                self->m_width = ANativeWindow_getWidth(app->window);
                self->m_height = ANativeWindow_getHeight(app->window);
                self->m_resized = true;
            }
            break;
        case APP_CMD_TERM_WINDOW:
            self->m_shouldClose = true;
            break;
        case APP_CMD_WINDOW_RESIZED:
            if (app->window) {
                self->m_width = ANativeWindow_getWidth(app->window);
                self->m_height = ANativeWindow_getHeight(app->window);
                self->m_resized = true;
            }
            break;
        case APP_CMD_DESTROY:
            self->m_shouldClose = true;
            break;
        default:
            break;
    }
}

}  // namespace mgfx::vk

#endif // ANDROID

#pragma once

#ifdef __ANDROID__

#include <android_native_app_glue.h>

#include "app/QuestHostLifecycle.h"

namespace mdojo::android {

// Thin adapter over native_app_glue. It owns no renderer/XR objects and does
// not reinterpret Android state as gameplay state; it only pumps lifecycle
// commands and publishes the terminal activity-destroy fact to QuestRunLoop.
class QuestAndroidHost final : public QuestHostLifecycle {
public:
    explicit QuestAndroidHost(android_app& app) noexcept;

    void pollEvents(int timeoutMs) override;
    [[nodiscard]] bool exitRequested() const noexcept override;

    [[nodiscard]] android_app& app() noexcept { return m_app; }
    [[nodiscard]] bool resumed() const noexcept { return m_resumed; }

private:
    static void onAppCommand(android_app* app, int32_t command);
    void observeCommand(int32_t command) noexcept;

    android_app& m_app;
    bool m_resumed = false;
    bool m_exitRequested = false;
};

}  // namespace mdojo::android

#endif  // __ANDROID__

#include "platform/android/QuestAndroidHost.h"

#ifdef __ANDROID__

#include <algorithm>

#include <android/looper.h>

namespace mdojo::android {

QuestAndroidHost::QuestAndroidHost(android_app& app) noexcept : m_app(app) {
    m_app.userData = this;
    m_app.onAppCmd = &QuestAndroidHost::onAppCommand;
    if (m_app.destroyRequested != 0) m_exitRequested = true;
}

void QuestAndroidHost::pollEvents(int timeoutMs) {
    int timeout = std::max(0, timeoutMs);
    for (;;) {
        int events = 0;
        android_poll_source* source = nullptr;
        const int ident = ALooper_pollOnce(timeout, nullptr, &events,
                                           reinterpret_cast<void**>(&source));
        if (ident < 0) break;
        if (source != nullptr) source->process(&m_app, source);
        if (m_app.destroyRequested != 0) {
            m_exitRequested = true;
            break;
        }
        // Only the first iteration is allowed to block. Drain any additional
        // lifecycle/input commands without turning one app poll into an
        // unbounded wait.
        timeout = 0;
    }
}

bool QuestAndroidHost::exitRequested() const noexcept {
    return m_exitRequested || m_app.destroyRequested != 0;
}

void QuestAndroidHost::onAppCommand(android_app* app, int32_t command) {
    if (app == nullptr || app->userData == nullptr) return;
    static_cast<QuestAndroidHost*>(app->userData)->observeCommand(command);
}

void QuestAndroidHost::observeCommand(int32_t command) noexcept {
    switch (command) {
        case APP_CMD_RESUME:
            m_resumed = true;
            break;
        case APP_CMD_PAUSE:
        case APP_CMD_STOP:
            m_resumed = false;
            break;
        case APP_CMD_DESTROY:
            m_exitRequested = true;
            break;
        default:
            break;
    }
}

}  // namespace mdojo::android

#endif  // __ANDROID__

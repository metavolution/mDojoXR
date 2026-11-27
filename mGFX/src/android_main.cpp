#ifdef ANDROID

#include "mgfx/vk/AndroidWindow.h"
#include "mgfx/Engine.h"
#include "mgfx/Config.h"
#include "mgfx/vk/XRContext.h"

#include <android_native_app_glue.h>
#include <android/log.h>
#include <jni.h>

#define LOGI(...) ((void)__android_log_print(ANDROID_LOG_INFO, "epiC", __VA_ARGS__))
#define LOGW(...) ((void)__android_log_print(ANDROID_LOG_WARN, "epiC", __VA_ARGS__))

extern "C" {

void android_main(struct android_app* state) {
    LOGI("Starting epiC Android OpenXR Shell");

    // Initialize the Android Window
    auto window = std::make_shared<mgfx::vk::AndroidWindow>(state);

    mgfx::Config config{};
    config.applicationName = "epiC";
    config.enableValidationLayers = false; // Disable validation for standalone device performance
    config.useXR = true;
    config.stereoRequested = true;

    // Optional OpenXR Loader Initialization Handled inside XRContext if needed
    // Usually requires the Java VM and Activity context, which we pass via the XRContext configuration.
    config.androidVm = state->activity->vm;
    config.androidActivity = state->activity->clazz;

    try {
        mgfx::Engine engine(config, window);

        LOGI("epiC Engine Initialized. Entering Frame Loop.");
        engine.run();
        LOGI("epiC Engine Frame Loop Exited Cleanly.");
    } catch (const std::exception& e) {
        LOGW("epiC Engine Exception: %s", e.what());
    }
}

} // extern "C"
#endif // ANDROID

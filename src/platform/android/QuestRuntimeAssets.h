#pragma once

#ifdef __ANDROID__

#include <string>

struct android_app;

namespace mdojo::android {

struct QuestRuntimePaths {
    std::string root;
    std::string assetDir;
    std::string sessionDir;
    std::string roomAsset;
    std::string room01sAsset;
    
    
    std::string saberAsset;
    std::string hudFont;
};

// Materialize immutable APK assets into app-private storage because the current
// mGFX shader and glTF loaders intentionally consume ordinary filesystem paths.
// The APK carries a generated manifest; extraction is atomic per file and a
// admitted manifest fingerprint is verified against cached bytes before reuse.
[[nodiscard]] QuestRuntimePaths prepareQuestRuntimeAssets(android_app& app);

}  // namespace mdojo::android

#endif  // __ANDROID__

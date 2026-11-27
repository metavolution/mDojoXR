#pragma once

#include <string_view>
#include "app/AppOptions.h"

namespace mdojo {

[[nodiscard]] constexpr bool isNamedRoom01sVariant(std::string_view name) noexcept {
    return name == "room01s1" || name == "room01s2" || name == "room01s3";
}

// Named room recipes share the same GLB and runtime. room01s1 pins the old
// palette; room01s2 owns the reference-guided paint; room01s3 owns new renderer
// experiments over the same current paint. The frozen APK remains exact rollback.
inline void applyRoom01sVariant(AppOptions& options, std::string_view name) {
    if (!isNamedRoom01sVariant(name)) return;
    options.room01sContent = name == "room01s1" ? Room01sContent::Lean8 : Room01sContent::Lean;
    options.room01sPrototype3 = name == "room01s3";
    options.room01sGeometry = Room01sGeometry::Imported;
    options.room01sRenderRecipe = Room01sRenderRecipe::Direct2;
    options.graphicsProfile = "mobile";
    options.graphicsDetail = "high";
    options.sceneTheme = SceneTheme::Off;
    options.questEyeResolution = QuestEyeResolution::Quest3Panel;
    options.questEyeRenderScale = options.sceneRenderScale = 1.0f;
    options.questFoveation = QuestFoveationMode::Off;
    options.directDitherEnabled = true;
}

} // namespace mdojo

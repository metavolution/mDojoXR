// Independent L01 room: rooml0201. Original room: room02s1.
#pragma once

#include "app/AppOptions.h"
#include "render/procedural/RoomL0201Recipe.h"

namespace mdojo {

inline void applyRoomL0201Variant(AppOptions& options, std::string_view name) {
    if (!procedural::isNamedRoomL0201(name)) return;
    const bool second = name == "room02s2";
    options.roomAsset = second ? procedural::kRoom02s2Uri : procedural::kRoomL0201Uri;
    options.proceduralRoom = options.forestRoom = options.forestAstraRoom = false;
    options.room01sContent = Room01sContent::Reference;
    options.room01sPrototype3 = false;
    options.room01sGeometry = Room01sGeometry::Imported;
    options.room01sRenderRecipe = second ? Room01sRenderRecipe::Direct4 : Room01sRenderRecipe::Direct2;
    options.graphicsProfile = "mobile";
    options.graphicsDetail = "high";
    options.sceneTheme = SceneTheme::Off;
    options.questEyeResolution = QuestEyeResolution::Quest3Panel;
    options.questEyeRenderScale = options.sceneRenderScale = 1.0f;
    options.questFoveation = QuestFoveationMode::Off;
    options.directDitherEnabled = true;
    options.visualGlow = true;
    options.visualLed = options.visualStars = options.animatedDojo = false;
}

inline void applyRoom02sVariant(AppOptions& options, std::string_view name) {
    applyRoomL0201Variant(options, name == "room02s1" ? "rooml0201" : name);
}

} // namespace mdojo

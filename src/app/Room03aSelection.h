#pragma once
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>
#include "app/AppOptions.h"
#include "app/Room03mSelection.h"
#include "app/Room03s2Selection.h"
#include "app/Room03xSelection.h"
#include "app/Room04x1Selection.h"
#include "app/Room04a1Selection.h"

namespace mdojo {
inline constexpr std::string_view kRoom03aUri="procedural2a://room03a/zen-v1";
inline bool isRoom03a(std::string_view s) noexcept {
    return s=="room03a"||(s.starts_with("procedural2a://") && !isRoom03m(s) && !isRoom03s2(s) && !isRoom03x(s) && !isRoom03x2(s) && !isRoom04x1(s) && !isRoom04a1(s));
}
inline constexpr std::array<std::string_view,16> kRoom03aVariants{"core-v1","zen-v1","zen-breathe-v1","circuit-study-v1",
        "branch-study-v1","density-low-v1","density-med-v1","density-high-v1",
        "quality-low-v1","quality-med-v1","hangar-v1","forest-v1",
        "mycelium-study-v1","cells-study-v1","lichen-study-v1","hex-relief-v1"};
inline std::string resolveRoom03a(std::string_view s) {
    if(s=="room03a")return std::string(kRoom03aUri);
    constexpr std::string_view prefix="procedural2a://room03a/";
    if(s.starts_with(prefix))for(auto n:kRoom03aVariants)if(s.substr(prefix.size())==n)return std::string(s);
    throw std::invalid_argument("unknown Procedural 2A fixed Room03a recipe");
}
inline void applyRoom03aSelection(AppOptions&o,std::string_view uri) {
    o.roomAsset=resolveRoom03a(uri);
    o.proceduralRoom=o.forestRoom=o.forestAstraRoom=false;
    o.room01sContent=Room01sContent::Reference;o.room01sGeometry=Room01sGeometry::Imported;o.room01sPrototype3=false;
    o.room01sRenderRecipe=Room01sRenderRecipe::Direct4;
    o.graphicsProfile="mobile";o.graphicsDetail="high";o.sceneTheme=SceneTheme::Off;
    o.questEyeResolution=QuestEyeResolution::Quest3Panel;o.questEyeRenderScale=o.sceneRenderScale=1;
    o.questFoveation=QuestFoveationMode::Off;o.directDitherEnabled=true;
    o.visualGlow=true;o.visualLed=o.visualStars=o.animatedDojo=false;
}
inline void validateRoom03aSelection(const AppOptions&o) {
    if(!isRoom03a(o.roomAsset))return;
    (void)resolveRoom03a(o.roomAsset);
    if(o.graphicsProfile!="mobile"||o.graphicsDetail!="high"||o.room01sRenderRecipe!=Room01sRenderRecipe::Direct4||
       o.sceneTheme!=SceneTheme::Off||o.sceneRenderScale!=1||o.questEyeRenderScale!=1||
       o.questEyeResolution!=QuestEyeResolution::Quest3Panel||o.questFoveation!=QuestFoveationMode::Off||
       o.room01sContent!=Room01sContent::Reference||o.room01sGeometry!=Room01sGeometry::Imported||
       o.room01sPrototype3||o.animatedDojo||!o.visualGlow||o.visualStars||o.visualLed)
        throw std::invalid_argument("Room03a requires its fixed Mobile High/Direct4/native-panel render policy; use a named quality variant for geometry detail");
}
} // namespace mdojo

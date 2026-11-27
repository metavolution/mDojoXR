#pragma once
#include "app/Room03aSelection.h"
#include "mgfx/procedural2A/Types.h"
#include "render/DojoFloor.h"
namespace mdojo {
inline mgfx::proc2a::Recipe room03aRecipe(std::string_view uri) {
    using namespace mgfx::proc2a;
    const auto selected=resolveRoom03a(uri);
    const auto variant=std::string_view(selected).substr(std::string_view("procedural2a://room03a/").size());
    Recipe r;r.name="room03a-"+std::string(variant);r.floorY=kDojoDeckY;
    r.keepouts={{{-3,kDojoDeckY,-6},{3,kDojoDeckY+3.5f,3}}};
    if(variant=="core-v1"){r.coreOnly=true;r.botany=false;}
    if(variant=="zen-breathe-v1")r.breathe=true;
    if(variant=="circuit-study-v1"){r.pattern=Pattern::Circuit;r.representation=Representation::Ribbon;}
    if(variant=="branch-study-v1"){r.pattern=Pattern::Branch;r.representation=Representation::Tube;}
    if(variant=="mycelium-study-v1"){r.pattern=Pattern::Mycelium;r.representation=Representation::Ribbon;}
    if(variant=="hex-relief-v1")r.representation=Representation::Ribbon;
    if(variant=="cells-study-v1")r.pattern=Pattern::Cells;
    if(variant=="lichen-study-v1")r.reactionDiffusion=true;
    if(variant=="density-low-v1")r.density=.4f;
    if(variant=="density-high-v1")r.density=1.6f;
    if(variant=="quality-low-v1")r.quality=Quality::Low;
    if(variant=="quality-med-v1")r.quality=Quality::Med;
    if(variant=="hangar-v1"){r.world=WorldKind::Hangar;r.halfWidth=9;r.halfDepth=14;r.height=7;r.starfield=true;r.pattern=Pattern::Circuit;r.representation=Representation::Ribbon;}
    if(variant=="forest-v1"){r.world=WorldKind::Forest;r.halfWidth=12;r.halfDepth=16;}
    r.groundKeepouts={{{-7.5f,kDojoDeckY-.1f,-12.5f},{7.5f,kDojoDeckY+.1f,8.5f}}};
    return r;
}
} // namespace mdojo

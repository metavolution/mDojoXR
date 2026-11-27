#pragma once
#include "mgfx/procedural2A/Geometry.h"
namespace mgfx::proc2a::detail {
// Private cold generators dispatched through the public PlantKind/plant seam.
Plant leafyBush(Id, Quality, WorkBudget&);
Plant flowerCluster(Id, Quality, WorkBudget&);
}

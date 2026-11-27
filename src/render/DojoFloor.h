#pragma once

namespace mdojo {

// Authored presentation anchor shared by the room placement, procedural deck,
// and optional target grounding. It is not a measured physical floor height.
inline constexpr float kDojoRoomFloorLift = 2.24f;
inline constexpr float kDojoDeckY = kDojoRoomFloorLift - 1.64f;

} // namespace mdojo

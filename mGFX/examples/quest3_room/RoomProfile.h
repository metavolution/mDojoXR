#pragma once

#include <iosfwd>

#include "mgfx/Engine.h"

namespace mgfx::vk { class Context; }

namespace quest3_room {

enum class RoomProfile { Mapping, QuestHigh };
enum class RoomVisibility { Reference, Adaptive, Off };

[[nodiscard]] const char* roomVisibilityName(RoomVisibility visibility) noexcept;
[[nodiscard]] mgfx::Engine::Config makeRoomConfig(
    RoomProfile profile, RoomVisibility visibility = RoomVisibility::Reference);

// Snapshot of the currently exposed renderer state for capture provenance.
void writeRoomProfileReceipt(std::ostream& out, const mgfx::Engine& engine,
                             const mgfx::vk::Context& context, RoomProfile profile,
                             bool screenEnabled);

} // namespace quest3_room

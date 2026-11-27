#pragma once

// Product-only cold selection. Resolve which source owns the floor before
// environment members allocate it; logical Room01s identity stays unchanged.
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "assets/DojoAssetIdentity.h"
#include "render/Room01sGeometry.h"

namespace mdojo {

struct Room01sEnvironmentSelection {
    Room01sGeometry geometry = Room01sGeometry::Imported;
    std::string sourcePath;
    bool suppliesFloor = false;
};

[[nodiscard]] inline Room01sEnvironmentSelection resolveRoom01sEnvironmentSelection(
    std::string_view logicalRoomPath, Room01sGeometry geometry) {
    switch (geometry) {
        case Room01sGeometry::Imported:
            return {geometry, std::string(logicalRoomPath), false};
        case Room01sGeometry::ShellV1: {
            if (!dojoRoomIsRoom01s(logicalRoomPath))
                throw std::invalid_argument("shell-v1 geometry requires logical built-in Room01s");
            std::string source(logicalRoomPath.substr(
                0, logicalRoomPath.size() - kDojoRoom01sAssetPath.size()));
            source.append(kDojoRoom01sShellAssetPath);
            return {geometry, std::move(source), true};
        }
    }
    throw std::invalid_argument("invalid Room01s geometry selection");
}

} // namespace mdojo

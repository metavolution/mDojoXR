#pragma once

// Geometry selection is independent of the imported Reference/Lean treatment.
// Shell facts describe the private decoded candidate, never a source-file hash
// or a per-eye draw/visibility observation.
#include <array>
#include <cstdint>
#include <string_view>

namespace mdojo {

enum class Room01sGeometry : std::uint8_t { Imported, ShellV1 };

[[nodiscard]] constexpr std::string_view room01sGeometryName(Room01sGeometry value) noexcept {
    switch (value) {
        case Room01sGeometry::Imported: return "imported";
        case Room01sGeometry::ShellV1: return "shell-v1";
    }
    return "invalid";
}

[[nodiscard]] inline bool parseRoom01sGeometry(
    std::string_view text, Room01sGeometry& result) noexcept {
    if (text == "imported") result = Room01sGeometry::Imported;
    else if (text == "shell-v1") result = Room01sGeometry::ShellV1;
    else return false;
    return true;
}

struct Room01sShellGeometryFacts {
    std::uint32_t revision = 0;
    std::uint32_t meshCount = 0;
    std::uint32_t vertexCount = 0;
    std::uint32_t triangleCount = 0;
    std::uint32_t materialCount = 0;
    std::array<std::uint8_t, 32> preparedGeometrySha256{};
    bool operator==(const Room01sShellGeometryFacts&) const = default;

    [[nodiscard]] bool valid() const noexcept {
        bool hasDigest = false;
        for (const auto byte : preparedGeometrySha256) hasDigest |= byte != 0;
        return revision == 1 && meshCount == 12 && vertexCount == 2072 &&
            triangleCount == 1036 && materialCount == 5 && hasDigest;
    }
};

} // namespace mdojo

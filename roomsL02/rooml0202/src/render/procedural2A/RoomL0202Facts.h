// Independent L01 room: rooml0202. Original room: room03s2.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace mdojo {
inline constexpr std::uint32_t kRoomL0202ReplayItemLimit = 128;
// Post-generation inventory limits, not allocator telemetry or a pre-generation
// shell cap: six fixed bays use bounded loops and ten shell material groups;
// the high-quality garden independently enforces 32k/96k triangles and 768
// instances while generating. Allow headroom for shell geometry and one deck.
inline constexpr std::uint64_t kRoomL0202UniqueTrianglesLimit = 200'000;
inline constexpr std::uint64_t kRoomL0202ExpandedTrianglesLimit = 400'000;
inline constexpr std::uint64_t kRoomL0202InstancesLimit = 1024;
inline constexpr std::uint64_t kRoomL0202MaterialsLimit = 64;
inline constexpr std::uint64_t kRoomL0202TextureBytesLimit = 8'388'608;
inline constexpr std::uint64_t kRoomL0202MeshesLimit = 128;
inline constexpr std::uint64_t kRoomL0202VerticesLimit = 600'000;
inline constexpr std::uint64_t kRoomL0202IndicesLimit = 600'000;
inline constexpr std::uint64_t kRoomL0202ObjectsLimit = 128;
inline constexpr std::string_view kRoomL0202BudgetPreimage =
    "rooml0202/budget/v1\nuniqueTriangles=200000\nexpandedTriangles=400000\n"
    "instances=1024\nmaterials=64\ntextureBytes=8388608\nmeshes=128\n"
    "vertices=600000\nindices=600000\nobjects=128\nreplayItems=128\n"
    "gardenUniqueTriangles=32000\ngardenExpandedTriangles=96000\ngardenInstances=768\n"
    "gardenMaterials=16\ngardenTextureBytes=8388608\ngardenTransientBytes=100663296\n"
    "gardenNodes=8192\ngardenEdges=16384\ngardenWork=8000000\n"
    "gardenTextureEdge=512\ngardenAnimationChannels=12\ngardenDynamicInstances=96\n"
    "gardenDrawCommands=128\n";
inline std::string rooml0202OutputPreimage(std::string_view architecture,
                                        std::string_view garden,
                                        std::string_view floor) {
    std::string result="rooml0202/output/v1\n";
    result.append(architecture); result+='\n';
    result.append(garden); result+='\n';
    result.append(floor); result+='\n';
    return result;
}
// Counts cover the three CPU scenes. Native replay counts are published only
// after native adoption; garden work and transient bytes belong to 2A alone.
struct RoomL0202Facts {
    std::string uri, recipeSha256, modulesSha256, budgetSha256, layoutSha256;
    std::string outputSha256, animationSha256, architectureSha256, gardenSha256, floorSha256;
    std::vector<std::string> textureSha256;
    std::uint64_t uniqueTriangles=0, expandedTriangles=0, instances=0, textureBytes=0;
    std::uint64_t gardenWork=0, gardenTransientBytes=0;
    std::uint32_t materials=0, staticBatches=0, replayItems=0;
    std::uint32_t replayItemLimit=kRoomL0202ReplayItemLimit;
};

using Room03s2Facts = RoomL0202Facts;
} // namespace mdojo

#pragma once

#include "mgfx/IndirectDrawBatches.h"
#include "mgfx/vk/Common.h"

#include <stdexcept>

namespace mgfx {

enum class MeshBufferShape { Invalid, Indexed, NonIndexedIndirect };

// GPU-authored non-indexed streams have no mesh/index buffer. All other mesh
// draws require a topology, even when their vertex buffer is overridden.
[[nodiscard]] constexpr MeshBufferShape meshBufferShape(
    bool hasMesh, bool hasDynamicVertexBuffer, bool indirect, bool nonIndexed) noexcept {
    if (nonIndexed)
        return indirect && hasDynamicVertexBuffer ? MeshBufferShape::NonIndexedIndirect
                                                   : MeshBufferShape::Invalid;
    return hasMesh ? MeshBufferShape::Indexed : MeshBufferShape::Invalid;
}

// Validate and partition the complete interval before recording its first
// native command. The callback receives the exact Vulkan command kind.
template<class Record>
void recordMeshIndirectBatches(VkBuffer buffer, VkDeviceSize offset,
    std::uint32_t count, std::uint32_t stride, bool indexed,
    std::uint32_t perCallLimit, std::uint32_t maxCalls, Record&& record) {
    const auto commandBytes = static_cast<std::uint32_t>(indexed
        ? sizeof(VkDrawIndexedIndirectCommand) : sizeof(VkDrawIndirectCommand));
    auto batches = IndirectDrawBatches::make(offset, count, stride, commandBytes, perCallLimit);
    if (!batches || (count != 0U && buffer == VK_NULL_HANDLE))
        throw std::invalid_argument("invalid indirect interval or unavailable device capacity");
    if (batches->remainingBatchCount() > maxCalls)
        throw std::length_error("indirect batch exceeds recording policy");
    while (const auto batch = batches->next()) record(indexed, *batch);
}

} // namespace mgfx

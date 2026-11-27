#include "../src/MeshIndirectDraw.h"

#include <array>
#include <cassert>
#include <stdexcept>

int main() {
    using namespace mgfx;
    assert(meshBufferShape(false, true, true, true) == MeshBufferShape::NonIndexedIndirect);
    assert(meshBufferShape(false, true, false, true) == MeshBufferShape::Invalid);
    assert(meshBufferShape(false, false, true, true) == MeshBufferShape::Invalid);
    assert(meshBufferShape(false, true, true, false) == MeshBufferShape::Invalid);
    assert(meshBufferShape(true, false, true, false) == MeshBufferShape::Indexed);

    const auto buffer = reinterpret_cast<VkBuffer>(static_cast<std::uintptr_t>(1));
    std::array<IndirectDrawBatches::Batch, 2> recorded{};
    std::size_t calls = 0;
    recordMeshIndirectBatches(buffer, 16, 3, sizeof(VkDrawIndirectCommand), false, 2, 2,
        [&](bool indexed, const auto& batch) {
            assert(!indexed);
            recorded[calls++] = batch;
        });
    assert(calls == 2 && recorded[0].offset == 16 && recorded[0].drawCount == 2 &&
           recorded[1].offset == 48 && recorded[1].drawCount == 1 &&
           recorded[1].stride == sizeof(VkDrawIndirectCommand));
    calls = 0;
    recordMeshIndirectBatches(buffer, 0, 1, sizeof(VkDrawIndexedIndirectCommand), true, 1, 1,
        [&](bool indexed, const auto& batch) {
            assert(indexed && batch.drawCount == 1 && batch.stride == sizeof(VkDrawIndexedIndirectCommand));
            ++calls;
        });
    assert(calls == 1);
    calls = 0;
    try {
        recordMeshIndirectBatches(buffer, 0, 3, sizeof(VkDrawIndirectCommand), false, 1, 2,
            [&](bool, const auto&) { ++calls; });
        return 1;
    } catch (const std::length_error&) {}
    assert(calls == 0);
    return 0;
}

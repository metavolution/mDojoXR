// Exercise the real SceneHandle owner with device-free resource boundaries.
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Mesh.h"

#include <array>
#include <cstdint>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>

namespace {
struct ReleaseEvent {
    const mgfx::MaterialLibrary* library = nullptr;
    mgfx::MaterialHandle material = 0;
};
std::array<ReleaseEvent, 32> releases{};
std::size_t releaseCount = 0;
bool releaseOverflow = false;
std::array<unsigned, 64> bufferDestructions{};
const mgfx::MaterialLibrary* watchedLibrary = nullptr;
const std::weak_ptr<mgfx::vk::Buffer>* watchedBuffer = nullptr;
bool releasedAfterBufferRetirement = false;

void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
}

namespace mgfx::vk {
Buffer::Buffer(Context& ctx, VkDeviceSize size, VkBufferUsageFlags usage, BufferLocation location, bool)
    : m_ctx(&ctx), m_size(size), m_usage(usage), m_location(location) {}
Buffer::~Buffer() {
    if (m_size < bufferDestructions.size()) ++bufferDestructions[static_cast<std::size_t>(m_size)];
}
Image::~Image() = default;
Mesh::Mesh(Context&, std::shared_ptr<Buffer> vbo, std::shared_ptr<Buffer> ibo,
           std::uint32_t vertices, std::uint32_t indices, const math::BoundingSphere& bounds,
           MeshVertexFormat format)
    : m_vbo(std::move(vbo)), m_ibo(std::move(ibo)), m_vertexCount(vertices),
      m_indexCount(indices), m_bounds(bounds), m_vertexFormat(format) {}
}

namespace mgfx {
MaterialLibrary::MaterialLibrary(vk::Context*, vk::DescriptorAllocator*, const MaterialLibraryConfig&) {}
MaterialLibrary::~MaterialLibrary() = default;
void MaterialLibrary::releaseMaterial(MaterialHandle material) noexcept {
    if (releaseCount < releases.size()) releases[releaseCount++] = {this, material};
    else releaseOverflow = true;
    if (this == watchedLibrary && watchedBuffer && watchedBuffer->expired())
        releasedAfterBufferRetirement = true;
}
}

namespace {
using namespace mgfx;
struct BufferObservers {
    std::weak_ptr<vk::Buffer> vertices;
    std::weak_ptr<vk::Buffer> indices;
};

BufferObservers attachMesh(scene::SceneHandle& handle, vk::Context& context,
                           VkDeviceSize vertexTag, VkDeviceSize indexTag) {
    auto vertices = std::make_shared<vk::Buffer>(context, vertexTag,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    auto indices = std::make_shared<vk::Buffer>(context, indexTag,
        VK_BUFFER_USAGE_INDEX_BUFFER_BIT, vk::BufferLocation::HostVisible);
    BufferObservers observers{vertices, indices};
    handle.meshes.push_back(std::make_unique<vk::Mesh>(context, std::move(vertices),
        std::move(indices), 3, 3, math::BoundingSphere{math::vec3(0), 1}));
    return observers;
}

void resetObservations() {
    releaseCount = 0;
    releaseOverflow = false;
    bufferDestructions.fill(0);
    watchedLibrary = nullptr;
    watchedBuffer = nullptr;
    releasedAfterBufferRetirement = false;
}

void moveConstruction() {
    resetObservations();
    vk::Context context;
    MaterialLibrary library{&context, nullptr, {}};
    { scene::SceneHandle empty; }
    check(releaseCount == 0 && !releaseOverflow, "empty handle released materials");

    BufferObservers buffers;
    std::unique_ptr<scene::SceneHandle> destination;
    {
        scene::SceneHandle source;
        source.m_matLib = &library;
        source.materials = {4, 4, 5};
        buffers = attachMesh(source, context, 11, 12);
        destination = std::make_unique<scene::SceneHandle>(std::move(source));
        check(releaseCount == 0 && !buffers.vertices.expired() && !buffers.indices.expired(),
              "move construction released resources early");
    }
    check(releaseCount == 0 && !buffers.vertices.expired() && !buffers.indices.expired() &&
          bufferDestructions[11] == 0 && bufferDestructions[12] == 0,
          "moved-from destruction released transferred resources");
    destination.reset();
    check(!releaseOverflow && releaseCount == 3 &&
          releases[0].library == &library && releases[0].material == 4 &&
          releases[1].library == &library && releases[1].material == 4 &&
          releases[2].library == &library && releases[2].material == 5,
          "move construction final material releases differ");
    check(buffers.vertices.expired() && buffers.indices.expired() &&
          bufferDestructions[11] == 1 && bufferDestructions[12] == 1,
          "move-constructed owner did not retire its mesh buffers once");
}

void moveAssignment() {
    resetObservations();
    vk::Context context;
    MaterialLibrary oldLibrary{&context, nullptr, {}};
    MaterialLibrary newLibrary{&context, nullptr, {}};
    BufferObservers oldBuffers;
    BufferObservers newBuffers;
    {
        scene::SceneHandle destination;
        destination.m_matLib = &oldLibrary;
        destination.materials = {11, 11, 12};
        oldBuffers = attachMesh(destination, context, 21, 22);
        {
            scene::SceneHandle source;
            source.m_matLib = &newLibrary;
            source.materials = {31, 31, 32};
            newBuffers = attachMesh(source, context, 31, 32);
            watchedLibrary = &oldLibrary;
            watchedBuffer = &oldBuffers.vertices;
            destination = std::move(source);
            watchedLibrary = nullptr;
            watchedBuffer = nullptr;
            check(!releaseOverflow && releaseCount == 3 &&
                  releases[0].library == &oldLibrary && releases[0].material == 11 &&
                  releases[1].library == &oldLibrary && releases[1].material == 11 &&
                  releases[2].library == &oldLibrary && releases[2].material == 12,
                  "move assignment did not release destination materials");
            check(!releasedAfterBufferRetirement && oldBuffers.vertices.expired() &&
                  oldBuffers.indices.expired() && bufferDestructions[21] == 1 &&
                  bufferDestructions[22] == 1, "assignment did not retire old mesh buffers in order");
            check(!newBuffers.vertices.expired() && !newBuffers.indices.expired() &&
                  bufferDestructions[31] == 0 && bufferDestructions[32] == 0,
                  "assignment retired transferred mesh buffers early");
            // Route self-move through an alias to exercise the public operation.
            auto* alias = &destination;
            destination = std::move(*alias);
            check(releaseCount == 3 && !newBuffers.vertices.expired() && !newBuffers.indices.expired(),
                  "self-move changed owned resources");
        }
        check(releaseCount == 3 && !newBuffers.vertices.expired() && !newBuffers.indices.expired(),
              "moved-from assignment source released transferred resources");
    }
    check(!releaseOverflow && releaseCount == 6 &&
          releases[3].library == &newLibrary && releases[3].material == 31 &&
          releases[4].library == &newLibrary && releases[4].material == 31 &&
          releases[5].library == &newLibrary && releases[5].material == 32,
          "destruction released wrong materials or count");
    check(newBuffers.vertices.expired() && newBuffers.indices.expired() &&
          bufferDestructions[31] == 1 && bufferDestructions[32] == 1,
          "assigned owner did not retire its mesh buffers once");
}
}

int main() {
    try {
        moveConstruction();
        moveAssignment();
        std::cout << "scene handle ownership passed\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

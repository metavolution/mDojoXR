#pragma once
#include "mgfx/DrawQueue.h"
#include <vector>

namespace mgfx {
class Drawable {
public:
    enum class Kind { Opaque, Translucent, Instanced, TranslucentInstanced, Resident };
    struct Call {
        Kind kind{};
        const vk::Mesh* mesh = nullptr;
        MaterialHandle material = 0;
        std::vector<vk::InstanceData> instances;
        math::mat4 model{1.0f};
        math::vec4 tint{1.0f};
        DrawOptions options{};
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
        std::uint32_t count = 0;
        std::uint32_t first = 0;
        math::BoundingSphere bounds{};
        std::vector<math::BoundingSphere> chunks;
    };
    std::vector<Call> calls;
    void record(Kind kind, const vk::Mesh& mesh, MaterialHandle material,
                const math::mat4& model, const math::vec4& tint, const DrawOptions& options,
                std::span<const vk::InstanceData> instances = {}) {
        Call c; c.kind = kind; c.mesh = &mesh; c.material = material; c.model = model;
        c.tint = tint; c.options = options; c.instances.assign(instances.begin(), instances.end());
        calls.push_back(std::move(c));
    }
    void draw(const vk::Mesh& mesh, MaterialHandle mat, const math::mat4& model,
              const math::vec4& tint, const DrawOptions& options) {
        record(Kind::Opaque, mesh, mat, model, tint, options);
    }
    void drawTranslucent(const vk::Mesh& mesh, MaterialHandle mat, const math::mat4& model,
                         const math::vec4& tint, const DrawOptions& options) {
        record(Kind::Translucent, mesh, mat, model, tint, options);
    }
    void drawInstanced(const vk::Mesh& mesh, MaterialHandle mat, std::span<const vk::InstanceData> instances,
                       const math::mat4& model, const math::vec4& tint, const DrawOptions& options) {
        record(Kind::Instanced, mesh, mat, model, tint, options, instances);
    }
    void drawTranslucentInstanced(const vk::Mesh& mesh, MaterialHandle mat, std::span<const vk::InstanceData> instances,
                                  const math::mat4& model, const math::vec4& tint, const DrawOptions& options) {
        record(Kind::TranslucentInstanced, mesh, mat, model, tint, options, instances);
    }
    void drawExternalInstancedBounded(const vk::Mesh& mesh, MaterialHandle mat, VkBuffer buffer,
             VkDeviceSize offset, std::uint32_t count, const math::BoundingSphere& bounds,
             const math::mat4& model, const math::vec4& tint, const DrawOptions& options,
             std::uint32_t first, std::span<const math::BoundingSphere> chunks) {
        record(Kind::Resident, mesh, mat, model, tint, options);
        auto& c = calls.back(); c.buffer = buffer; c.offset = offset; c.count = count;
        c.first = first; c.bounds = bounds; c.chunks.assign(chunks.begin(), chunks.end());
    }
};
}

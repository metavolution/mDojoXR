#include "RoomScene.h"
#include "TestPattern.h"

#include "mgfx/Engine.h"
#include "mgfx/MaterialLibrary.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Mesh.h"

#include <array>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <vector>

namespace quest3_room {
namespace {
using mgfx::math::vec2;
using mgfx::math::vec3;
using mgfx::math::vec4;
using mgfx::vk::Vertex;

struct Geometry {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;

    // Corners are bottom-left, bottom-right, top-right, top-left as seen
    // from the room interior. UV (0,0) is the uploaded image's top-left.
    void quad(const std::array<vec3, 4>& corners, vec3 normal, vec3 color) {
        const auto base = static_cast<std::uint32_t>(vertices.size());
        constexpr std::array<vec2, 4> uv{{{0, 1}, {1, 1}, {1, 0}, {0, 0}}};
        for (std::size_t i = 0; i < corners.size(); ++i) {
            Vertex vertex{};
            vertex.position = corners[i];
            vertex.normal = normal;
            vertex.uv = uv[i];
            vertex.color = vec4(color, 1.0f);
            vertices.push_back(vertex);
        }
        // The canonical projected-front policy consumes CCW faces.
        indices.insert(indices.end(), {base, base + 1, base + 2,
                                       base, base + 2, base + 3});
    }
};

// Material handles are released even if later cold setup throws. The library
// belongs to Engine, which the host keeps alive longer than RoomScene.
struct MaterialLease {
    mgfx::MaterialLibrary* library = nullptr;
    mgfx::MaterialHandle handle = mgfx::kInvalidMaterial;
    ~MaterialLease() {
        if (library && handle != mgfx::kInvalidMaterial) library->releaseMaterial(handle);
    }
};

mgfx::pbr::Material unlitMaterial() {
    mgfx::pbr::Material material{};
    material.unlit = true;
    material.alphaMode = mgfx::pbr::AlphaMode::Opaque;
    material.baseColorFactor = vec4(1.0f);
    material.emissiveFactor = vec3(0.0f);
    return material;
}
} // namespace

struct RoomScene::Impl {
    std::unique_ptr<mgfx::vk::Mesh> shell;
    std::unique_ptr<mgfx::vk::Mesh> screen;
    std::shared_ptr<mgfx::vk::Image> image;
    MaterialLease shellMaterial;
    MaterialLease screenMaterial;

    explicit Impl(mgfx::Engine& engine) {
        Geometry room;
        constexpr float left = -3.5f, right = 3.5f;
        constexpr float floor = -1.6f, ceiling = 1.9f;
        constexpr float back = -7.0f, front = -0.6f;
        // Linear colors follow the muted projectV reference. Each face has its
        // own vertices so its color and inward normal remain explicit.
        room.quad({vec3{left,floor,back}, vec3{right,floor,back},
                   vec3{right,ceiling,back}, vec3{left,ceiling,back}},
                  {0,0,1}, {0.105f,0.100f,0.091f});
        room.quad({vec3{left,floor,front}, vec3{right,floor,front},
                   vec3{right,floor,back}, vec3{left,floor,back}},
                  {0,1,0}, {0.075f,0.065f,0.055f});
        room.quad({vec3{left,floor,front}, vec3{left,floor,back},
                   vec3{left,ceiling,back}, vec3{left,ceiling,front}},
                  {1,0,0}, {0.085f,0.082f,0.075f});
        room.quad({vec3{right,floor,back}, vec3{right,floor,front},
                   vec3{right,ceiling,front}, vec3{right,ceiling,back}},
                  {-1,0,0}, {0.085f,0.082f,0.075f});
        room.quad({vec3{left,ceiling,back}, vec3{right,ceiling,back},
                   vec3{right,ceiling,front}, vec3{left,ceiling,front}},
                  {0,-1,0}, {0.047f,0.046f,0.044f});

        // A 4:3 image fits the two-meter height constraint: width=8/3 m.
        // The bezel sits behind it in depth, leaving a visible narrow frame.
        constexpr float centerY = 0.15f;
        constexpr float halfWidth = 4.0f / 3.0f;
        constexpr float halfHeight = 1.0f;
        constexpr float border = 0.07f;
        constexpr float imageZ = -3.8f;
        constexpr float bezelZ = imageZ - 0.01f;
        room.quad({vec3{-halfWidth-border,centerY-halfHeight-border,bezelZ},
                   vec3{ halfWidth+border,centerY-halfHeight-border,bezelZ},
                   vec3{ halfWidth+border,centerY+halfHeight+border,bezelZ},
                   vec3{-halfWidth-border,centerY+halfHeight+border,bezelZ}},
                  {0,0,1}, {0.018f,0.020f,0.022f});
        Geometry display;
        display.quad({vec3{-halfWidth,centerY-halfHeight,imageZ},
                      vec3{ halfWidth,centerY-halfHeight,imageZ},
                      vec3{ halfWidth,centerY+halfHeight,imageZ},
                      vec3{-halfWidth,centerY+halfHeight,imageZ}},
                     {0,0,1}, {1,1,1});
        shell = std::make_unique<mgfx::vk::Mesh>(engine.context(), room.vertices, room.indices);
        screen = std::make_unique<mgfx::vk::Mesh>(engine.context(), display.vertices, display.indices);

        auto pattern = makeClassicTestCard();
        constexpr std::size_t byteCount = std::size_t(TestPattern::width) * TestPattern::height * 4;
        if (pattern.rgba.size() != byteCount)
            throw std::runtime_error("test card has an invalid RGBA8 size");
        mgfx::vk::Image::CreateInfo info{};
        info.width = TestPattern::width;
        info.height = TestPattern::height;
        // RGB decodes once in hardware; alpha stays linear and opaque.
        info.format = VK_FORMAT_R8G8B8A8_SRGB;
        info.magFilter = VK_FILTER_LINEAR;
        info.minFilter = VK_FILTER_LINEAR;
        info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        info.maxAnisotropy = 0.0f;
        info.addressU = info.addressV = info.addressW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        // uploadStaged checks support and builds the full sRGB mip chain once.
        info.generateMips = true;
        image = std::make_shared<mgfx::vk::Image>(engine.context(), info);
        image->uploadStaged(pattern.rgba.data(), pattern.rgba.size());

        shellMaterial.library = engine.materials();
        shellMaterial.handle = shellMaterial.library->createUniqueMaterial(unlitMaterial());
        screenMaterial.library = engine.materials();
        screenMaterial.handle = screenMaterial.library->createUniqueMaterial(unlitMaterial());
        const std::array bindings{mgfx::MaterialImageBinding{
            .binding = mgfx::pbr::kAlbedoBinding,
            .image = image->descriptorInfo(),
            .owner = image,
        }};
        screenMaterial.library->updateMaterialImageBindings(screenMaterial.handle, bindings);
    }
};

RoomScene::RoomScene(mgfx::Engine& engine) : impl_(std::make_unique<Impl>(engine)) {}
RoomScene::~RoomScene() = default;

void RoomScene::draw(mgfx::Drawable& drawable, bool screenEnabled) const {
    const mgfx::math::mat4 identity(1.0f);
    drawable.draw(*impl_->shell, impl_->shellMaterial.handle, identity);
    if (screenEnabled) drawable.draw(*impl_->screen, impl_->screenMaterial.handle, identity);
}

} // namespace quest3_room

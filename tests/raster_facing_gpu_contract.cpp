// Native front/back classification, culling and production GLSL normal transform.
#include "mgfx/pbr/ViewUniformPacker.h"
#include "mgfx/pbr/ShadowUniformPacker.h"
#include "mgfx/scene/gltf/GLTFLoader.h"
#include "mgfx/vk/Buffer.h"
#include "support/VulkanPixelFixture.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace mgfx;
struct FacingVertex { math::vec3 position, normal; };
static_assert(sizeof(FacingVertex) == 24);
struct Input { math::mat4 viewProjection{1}, model{1}; };
static_assert(sizeof(Input) == 128);
struct Case {
    std::string name;
    std::vector<FacingVertex> vertices;
    Input input;
    VkCullModeFlags cull = VK_CULL_MODE_NONE;
    // Pipeline::CreateInfo default is the renderer convention under test.
    VkFrontFace frontFace = vk::Pipeline::CreateInfo{}.frontFace;
    bool visible = true, front = true;
    math::vec3 expectedNormal{0, 1, 0};
};

std::vector<FacingVertex> deck() {
    return {{{-16,0,-20},{0,1,0}}, {{-16,0,20},{0,1,0}}, {{16,0,20},{0,1,0}},
            {{-16,0,-20},{0,1,0}}, {{16,0,20},{0,1,0}}, {{16,0,-20},{0,1,0}}};
}

Case importedTriangle(const char* name, const char* relativePath) {
    scene::gltf::GLTFLoader loader;
    scene::FormatLoadOutcome out;
    if (!loader.load(std::string(RASTER_ASSET_DIR) + relativePath, out) || !out.success)
        throw std::runtime_error(std::string("cannot load representative GLB: ") + relativePath);
    for (const auto& object : out.scene.objects) {
        const auto& mesh = out.scene.meshes.at(object.mesh);
        const auto normalMatrix = glm::transpose(glm::inverse(math::mat3(object.transform)));
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            std::vector<FacingVertex> vertices;
            for (unsigned j = 0; j < 3; ++j) {
                const auto& v = mesh.vertices.at(mesh.indices[i+j]);
                vertices.push_back({math::vec3(object.transform * math::vec4(v.position,1)),
                                    normalMatrix * v.normal});
            }
            const auto e0 = vertices[1].position-vertices[0].position;
            const auto e1 = vertices[2].position-vertices[0].position;
            const auto area = glm::cross(e0,e1);
            const auto meanNormal = vertices[0].normal+vertices[1].normal+vertices[2].normal;
            if (glm::length(area) < 1e-7f || glm::length(meanNormal) < 1e-6f) continue;
            const auto faceNormal = glm::normalize(area);
            if (glm::dot(faceNormal,glm::normalize(meanNormal)) < 0.9f) continue;
            // Normalize translation/scale only; retain imported winding/normals.
            const auto center = (vertices[0].position+vertices[1].position+vertices[2].position)/3.0f;
            const float extent = std::max(glm::length(e0),glm::length(e1));
            for (auto& v : vertices) v.position = (v.position-center)/extent;
            Camera camera;
            camera.eye = faceNormal*2.0f; camera.target = {0,0,0};
            camera.up = std::abs(faceNormal.y)>0.9f ? math::vec3(1,0,0) : math::vec3(0,1,0);
            Case c;
            c.name = name; c.vertices = std::move(vertices);
            c.input.viewProjection = pbr::resolveCameraViewMatrices(camera,1).viewProjection;
            c.expectedNormal = glm::normalize(meanNormal);
            c.cull = VK_CULL_MODE_BACK_BIT;
            return c;
        }
    }
    throw std::runtime_error("no nondegenerate, normal-aligned imported triangle");
}
} // namespace

int main() {
    try {
        using namespace mgfx;
        using namespace mgfx::vk;
        using namespace mdojo::test::gpu;
        std::vector<Case> cases;
        Camera camera;
        camera.eye = {0,1.4f,3}; camera.target = {0,0,-2}; camera.up = {0,1,0};
        auto add = [&](std::string name, math::mat4 vp) -> Case& {
            Case c; c.name = std::move(name); c.vertices = deck(); c.input.viewProjection = vp;
            cases.push_back(std::move(c)); return cases.back();
        };
        const auto desktop = pbr::resolveCameraViewMatrices(camera,1).viewProjection;
        add("desktop front classification and normal",desktop);
        auto grazing = camera; grazing.eye = {2,.3f,3};
        add("desktop grazing front",pbr::resolveCameraViewMatrices(grazing,1).viewProjection);
        const auto q = glm::quatLookAtRH(glm::normalize(camera.target-camera.eye),camera.up);
        const float orientation[4] = {q.x,q.y,q.z,q.w};
        const float left[4] = {-.95f,.75f,.8f,-.7f}, right[4] = {-.75f,.95f,.8f,-.7f};
        for (unsigned eye = 0; eye < 2; ++eye) {
            const float position[3] = {eye ? .032f : -.032f,camera.eye.y,camera.eye.z};
            add(eye ? "XR right front" : "XR left front",pbr::resolveXrPoseViewMatrices(
                eye ? right : left,orientation,position,.05f,100).viewProjection);
        }
        std::array<math::vec3,8> corners{};
        for (unsigned i=0;i<8;++i) corners[i] = {i&1 ? 2.f:-2.f,i&2 ? 2.f:-2.f,i&4 ? 2.f:-2.f};
        const auto cascade = pbr::computeSnappedCascadeLightSpaceMatrix(corners,{0,1,0},1024);
        add("directional shadow projection front",cascade);
        pbr::LightDescriptor spot;
        spot.kind = pbr::LightKind::Spot; spot.castsShadow = true;
        spot.positionOrDirection = {0,4,0}; spot.spotDirection = {0,-1,0}; spot.rangeMeters = 10;
        bool admitted = false;
        const auto spotVp = pbr::computeShadowAtlasTileMatrix(spot,4,4,.1f,10,&admitted);
        if (!admitted) throw std::runtime_error("spot fixture was not admitted");
        add("spot shadow projection front",spotVp);
        add("shadow front cull excludes front surface",cascade).cull = VK_CULL_MODE_FRONT_BIT;
        cases.back().visible = false;
        spot.positionOrDirection.y = -4; spot.spotDirection.y = 1;
        const auto below = pbr::computeShadowAtlasTileMatrix(spot,4,4,.1f,10,&admitted);
        add("shadow front cull retains back surface",below).cull = VK_CULL_MODE_FRONT_BIT;
        cases.back().front = false;
        add("scene back cull retains front surface",desktop).cull = VK_CULL_MODE_BACK_BIT;
        add("scene back cull excludes back surface",below).cull = VK_CULL_MODE_BACK_BIT;
        cases.back().visible = false;
        add("reflection flips winding but not inverse-transpose normal",desktop).input.model =
            glm::scale(math::mat4(1),math::vec3(-1,1,1));
        cases.back().front = false;
        add("reflection explicit opposite front-face control",desktop).input.model =
            glm::scale(math::mat4(1),math::vec3(-1,1,1));
        cases.back().frontFace = VK_FRONT_FACE_CLOCKWISE;
        cases.push_back(importedTriangle("Room 01 representative GLB triangle","/gltf/room01-complete.glb"));
        cases.push_back(importedTriangle("saber representative GLB triangle","/gltf/obi_wans_light_saber.glb"));

        Context::CreateInfo ci;
        ci.appName = "RasterFacingContract"; ci.nativeSurfaceMode = NativeSurfaceMode::None;
        Context ctx(ci);
        std::cout << "GPU: " << ctx.device().deviceName() << '\n';
        std::vector<FacingVertex> vertices;
        std::vector<std::uint32_t> starts;
        for (const auto& c : cases) {
            starts.push_back(static_cast<std::uint32_t>(vertices.size()));
            vertices.insert(vertices.end(),c.vertices.begin(),c.vertices.end());
        }
        Buffer vertexBuffer(ctx,vertices.size()*sizeof(FacingVertex),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                            BufferLocation::HostVisible);
        vertexBuffer.write(vertices.data(),vertices.size()*sizeof(FacingVertex));
        const auto width = static_cast<std::uint32_t>(cases.size());
        Image::CreateInfo ii;
        ii.width = width; ii.format = VK_FORMAT_R8G8B8A8_UNORM;
        ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Image target(ctx,ii);
        Buffer readback(ctx,width*4,VK_BUFFER_USAGE_TRANSFER_DST_BIT,BufferLocation::HostVisible);
        Pipeline::CreateInfo pci;
        pci.vertexShaderPath = std::string(RASTER_SHADER_DIR)+"/raster_facing.vert.spv";
        pci.fragmentShaderPath = std::string(RASTER_SHADER_DIR)+"/raster_facing.frag.spv";
        pci.colorFormat = ii.format; pci.depthFormat = VK_FORMAT_UNDEFINED; pci.depthTest = false;
        pci.vertexInput.bindings = {{0,sizeof(FacingVertex),VK_VERTEX_INPUT_RATE_VERTEX}};
        pci.vertexInput.attributes = {{0,0,VK_FORMAT_R32G32B32_SFLOAT,0},
                                      {1,0,VK_FORMAT_R32G32B32_SFLOAT,12}};
        pci.pushConstantSize = sizeof(Input); pci.pushConstantStages = VK_SHADER_STAGE_VERTEX_BIT;
        std::vector<std::unique_ptr<Pipeline>> pipelines;
        for (const auto& c : cases) {
            pci.cullMode = c.cull; pci.frontFace = c.frontFace;
            pipelines.push_back(std::make_unique<Pipeline>(ctx,pci));
        }
        Commands commands(ctx.device()); const auto cmd = commands.buffer;
        VkCommandBufferBeginInfo bi{}; bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        VK_CHECK(vkBeginCommandBuffer(cmd,&bi)); beginTarget(cmd,target);
        const auto buffer = vertexBuffer.handle(); const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd,0,1,&buffer,&offset);
        for (unsigned i=0;i<cases.size();++i) {
            pipelines[i]->bind(cmd);
            const VkViewport viewport{static_cast<float>(i),0,1,1,0,1};
            const VkRect2D scissor{{static_cast<int>(i),0},{1,1}};
            vkCmdSetViewport(cmd,0,1,&viewport); vkCmdSetScissor(cmd,0,1,&scissor);
            vkCmdPushConstants(cmd,pipelines[i]->layout(),VK_SHADER_STAGE_VERTEX_BIT,0,sizeof(Input),&cases[i].input);
            vkCmdDraw(cmd,static_cast<std::uint32_t>(cases[i].vertices.size()),1,starts[i],0);
        }
        vkCmdEndRendering(cmd);
        imageBarrier(cmd,target.handle(),VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy region{}; region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        region.imageExtent = {width,1,1};
        vkCmdCopyImageToBuffer(cmd,target.handle(),VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,readback.handle(),1,&region);
        VkMemoryBarrier host{}; host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,
                             0,1,&host,0,nullptr,0,nullptr);
        commands.submitAndWait();
        const auto* pixels = static_cast<const std::uint8_t*>(readback.mapped());
        unsigned failures = 0;
        for (unsigned i=0;i<cases.size();++i) {
            const auto& c = cases[i]; bool ok = true;
            for (unsigned channel=0;channel<4;++channel) {
                const float expected = !c.visible ? 0.f : channel==3 ? (c.front?1.f:.5f)
                    : .5f+.5f*c.expectedNormal[channel];
                ok &= std::abs(pixels[i*4+channel]/255.f-expected)<.015f;
            }
            if (!ok) { ++failures; std::cerr << "FAIL: " << c.name << '\n'; }
        }
        if (failures) throw std::runtime_error(std::to_string(failures)+" raster-facing cases failed");
        std::cout << "Raster facing GPU contract: " << cases.size() << " cases passed\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << "FAIL: " << e.what() << '\n'; return 1; }
}

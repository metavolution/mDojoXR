// Exercise the procedural deck's real index order and material culling policy
// through native Vulkan rasterization, under production desktop/XR matrices.
#include "render/DojoHexFloor.h"
#include "render/DojoSceneLayout.h"
#include "mgfx/pbr/ViewUniformPacker.h"
#include "mgfx/vk/Buffer.h"
#include "support/VulkanPixelFixture.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

// This target uses only owning generated pixels, not the encoded-image decoder.
void mgfx::scene::DecodedImage::Deleter::operator()(std::uint8_t* p) const noexcept {
    delete[] p;
}

int main() {
    try {
        using namespace mgfx;
        using namespace mgfx::vk;
        using namespace mdojo::test::gpu;
        const auto scene = mdojo::buildDojoHexFloorScene();
        const auto& mesh = scene.meshes.at(0);
        const auto& material = scene.materials.at(0);
        if (mesh.vertices.size() != 4 || mesh.indices.size() != 6)
            throw std::runtime_error("deck must remain one two-triangle plane");
        std::array<math::vec3, 4> positions{};
        const auto placement = mdojo::dojoHexFloorPlacement();
        for (unsigned i = 0; i < positions.size(); ++i)
            positions[i] = math::vec3(placement * math::vec4(mesh.vertices[i].position, 1));
        for (unsigned i = 0; i < 6; i += 3) {
            const auto a = mesh.vertices[mesh.indices[i]];
            const auto b = mesh.vertices[mesh.indices[i+1]];
            const auto c = mesh.vertices[mesh.indices[i+2]];
            if (glm::dot(glm::cross(b.position-a.position, c.position-a.position), a.normal) <= 0)
                throw std::runtime_error("deck geometric winding must agree with +Y normals");
        }
        Camera camera;
        camera.eye = {0, mdojo::kDojoDeckY + 1.4f, 3};
        camera.target = {0, mdojo::kDojoDeckY, -2};
        camera.up = {0, 1, 0};
        std::array<math::mat4, 4> matrices{};
        matrices[0] = pbr::resolveCameraViewMatrices(camera, 1.0f).viewProjection;
        auto grazing = camera;
        grazing.eye = {2, mdojo::kDojoDeckY + 0.3f, 3};
        matrices[1] = pbr::resolveCameraViewMatrices(grazing, 1.0f).viewProjection;
        const auto q = glm::quatLookAtRH(glm::normalize(camera.target-camera.eye), camera.up);
        const float orientation[4] = {q.x, q.y, q.z, q.w};
        const float leftFov[4] = {-0.95f, 0.75f, 0.8f, -0.7f};
        const float rightFov[4] = {-0.75f, 0.95f, 0.8f, -0.7f};
        for (unsigned eye = 0; eye < 2; ++eye) {
            const float position[3] = {eye ? 0.032f : -0.032f, camera.eye.y, camera.eye.z};
            matrices[eye+2] = pbr::resolveXrPoseViewMatrices(
                eye ? rightFov : leftFov, orientation, position, 0.05f, 100.0f).viewProjection;
        }

        Context::CreateInfo ci;
        ci.appName = "DeckVisibilityContract";
        ci.nativeSurfaceMode = NativeSurfaceMode::None;
        Context ctx(ci);
        std::cout << "GPU: " << ctx.device().deviceName() << '\n';
        Buffer vertices(ctx, sizeof(positions), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                        BufferLocation::HostVisible);
        vertices.write(positions.data(), sizeof(positions));
        Buffer indices(ctx, mesh.indices.size() * sizeof(std::uint32_t),
                       VK_BUFFER_USAGE_INDEX_BUFFER_BIT, BufferLocation::HostVisible);
        indices.write(mesh.indices.data(), mesh.indices.size() * sizeof(std::uint32_t));
        constexpr VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
        Image::CreateInfo ii;
        ii.width = 4; ii.height = 1; ii.format = format;
        ii.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        Image target(ctx, ii);
        Buffer readback(ctx, 16, VK_BUFFER_USAGE_TRANSFER_DST_BIT, BufferLocation::HostVisible);
        Pipeline::CreateInfo pci;
        pci.vertexShaderPath = std::string(DECK_SHADER_DIR) + "/deck_visibility.vert.spv";
        pci.fragmentShaderPath = std::string(DECK_SHADER_DIR) + "/deck_visibility.frag.spv";
        pci.colorFormat = format; pci.depthFormat = VK_FORMAT_UNDEFINED; pci.depthTest = false;
        // Match MeshPass: material sidedness controls culling; retain the
        // production Pipeline default front face and a positive-height viewport.
        pci.cullMode = material.doubleSided ? VK_CULL_MODE_NONE : VK_CULL_MODE_BACK_BIT;
        pci.vertexInput.bindings = {{0, sizeof(math::vec3), VK_VERTEX_INPUT_RATE_VERTEX}};
        pci.vertexInput.attributes = {{0, 0, VK_FORMAT_R32G32B32_SFLOAT, 0}};
        pci.pushConstantSize = sizeof(math::mat4);
        pci.pushConstantStages = VK_SHADER_STAGE_VERTEX_BIT;
        Pipeline pipeline(ctx, pci);
        Commands commands(ctx.device());
        const auto cmd = commands.buffer;
        VkCommandBufferBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
        beginTarget(cmd, target);
        pipeline.bind(cmd);
        const VkBuffer vertexBuffer = vertices.handle();
        const VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &vertexBuffer, &offset);
        vkCmdBindIndexBuffer(cmd, indices.handle(), 0, VK_INDEX_TYPE_UINT32);
        for (unsigned i = 0; i < matrices.size(); ++i) {
            const VkViewport viewport{static_cast<float>(i), 0, 1, 1, 0, 1};
            const VkRect2D scissor{{static_cast<int>(i), 0}, {1, 1}};
            vkCmdSetViewport(cmd, 0, 1, &viewport);
            vkCmdSetScissor(cmd, 0, 1, &scissor);
            vkCmdPushConstants(cmd, pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT,
                               0, sizeof(math::mat4), &matrices[i]);
            vkCmdDrawIndexed(cmd, 6, 1, 0, 0, 0);
        }
        vkCmdEndRendering(cmd);
        imageBarrier(cmd, target.handle(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {4, 1, 1};
        vkCmdCopyImageToBuffer(cmd, target.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                               readback.handle(), 1, &region);
        VkMemoryBarrier host{};
        host.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &host, 0, nullptr, 0, nullptr);
        commands.submitAndWait();
        const auto* pixels = static_cast<const std::uint8_t*>(readback.mapped());
        unsigned failures = 0;
        constexpr std::array names{"desktop", "desktop grazing", "XR left", "XR right"};
        for (unsigned i = 0; i < 4; ++i) {
            if (pixels[i*4+1] != 255 || pixels[i*4+2] != 255 || pixels[i*4+3] != 255) {
                std::cerr << "FAIL: " << names[i] << " deck culled or absent\n";
                ++failures;
            }
        }
        if (failures) throw std::runtime_error(std::to_string(failures) + " visibility cases failed");
        std::cout << "Deck visibility GPU contract: four projections passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}

// demo/cube/main.cpp — Phase 1.8 cube demo with full PBR set-0 + set-1.
//
// Set 0 (per-view, both per-frame and shared):
//   binding 0  AtmosphereBlock  (warm sunset)
//   binding 1  LightsBlock      (1 directional + 1 point with smooth swing)
//   binding 2  ViewBlock        (per-frame VP + eyePos)
//
// Set 1 (per-material):
//   binding 0  MaterialScalars  (PackedMaterialUBO; mild metal w/ clearcoat)
//   binding 1  Albedo sampler   (procedural checker)
//
// Push constants: MeshPushConstantBlock (model + baseColor + renderMode).
//
// Per-vertex input is the canonical 64-byte 5-attribute layout.
//
// Result: a textured PBR cube spinning under three lights, with sunset-ish
// atmospheric IBL fallback. The code path matches `pc.renderMode = Full`
// (full path); flip to `1u << 1` (simpleGfx) to fall back to flat shading.

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/math/Projection.h"
#include "mgfx/math/Types.h"
#include "mgfx/pbr/Atmosphere.h"
#include "mgfx/pbr/Light.h"
#include "mgfx/pbr/Material.h"
#include "mgfx/pbr/MaterialPack.h"
#include "mgfx/pbr/RenderSchema.h"
#include "mgfx/pbr/RenderSchemaValidator.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Instance.h"
#include "mgfx/vk/Mesh.h"
#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Swapchain.h"

using namespace mgfx;

namespace {

std::vector<std::uint8_t> makeCheckerRGBA(std::uint32_t w, std::uint32_t h,
                                           std::uint32_t cells = 8) {
    std::vector<std::uint8_t> buf(w * h * 4);
    for (std::uint32_t y = 0; y < h; ++y) {
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t cx = (x * cells) / w;
            const std::uint32_t cy = (y * cells) / h;
            const bool on = ((cx ^ cy) & 1u) != 0;
            std::uint8_t r = on ? 0xE6u : 0x18u;
            std::uint8_t g = on ? 0xCFu : 0x24u;
            std::uint8_t b = on ? 0x88u : 0x42u;
            std::uint32_t n = (x * 1664525u + y * 1013904223u);
            n ^= n >> 13;
            int jitter = static_cast<int>((n & 0x1Fu)) - 16;
            auto clamp8 = [](int v) { return std::uint8_t(v < 0 ? 0 : (v > 255 ? 255 : v)); };
            r = clamp8(int(r) + jitter);
            g = clamp8(int(g) + jitter);
            b = clamp8(int(b) + jitter);
            const std::uint32_t i = (y * w + x) * 4;
            buf[i + 0] = r; buf[i + 1] = g; buf[i + 2] = b; buf[i + 3] = 255;
        }
    }
    return buf;
}

// std140 atmosphere block (mirrors mgfx::pbr::AtmosphereBlock).
pbr::AtmosphereBlock packAtmosphere(const pbr::Atmosphere& a) {
    pbr::AtmosphereBlock b{};
    b.horizonTint  = math::vec4(a.horizonTint, a.worldRadiance);
    b.zenithTint   = math::vec4(a.zenithTint,  a.pulse);
    b.atmosControl = math::vec4(a.worldRadiance, a.pulse, /*ripple*/0.0f, /*thermal*/0.0f);
    b.groundTint   = math::vec4(a.groundTint, 0.0f);   // 3-tint sky (slice meshfrag-atmosphere-3tint)
    return b;
}

}  // namespace

int main() try {
    // Self-check shader↔C++ ABI before opening a window. Failing here is
    // *much* nicer than a Vulkan validation error or, worse, silent UBO
    // corruption that produces wrong-pixel output.
#ifdef MGFX_DEMO_SHADER_DIR
    pbr::validateShaderContractOrThrow(MGFX_DEMO_SHADER_DIR);
#endif

    vk::Context ctx({
        .width  = 2560,
        .height = 1440,
        .title  = "mGFX — phase 1.8 cube (full PBR)",
    });

    vk::Swapchain swap(ctx);
    vk::FrameLoop loop(ctx, swap);
    vk::Mesh      cube = vk::Mesh::makeCube(ctx);

    // Phase 2.6: the canonical mesh pipeline is now always-instanced. A
    // demo that draws a single mesh still has to bind binding-1 to *some*
    // instance buffer; we ship a 1-entry identity buffer so the shader's
    // pbrOverride/baseColorTint flow through unchanged.
    vk::Buffer identityInstance(ctx, sizeof(vk::InstanceData),
                                 VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                 vk::BufferLocation::HostVisible);
    {
        const vk::InstanceData id = vk::kIdentityInstance;
        identityInstance.write(&id, sizeof(id));
    }

    constexpr std::uint32_t kFramesInFlight = 2;
    constexpr std::uint32_t kTexW = 256, kTexH = 256;

    // ─── Albedo texture ───────────────────────────────────────────────────
    vk::Image albedo(ctx, vk::Image::CreateInfo{
        .width  = kTexW, .height = kTexH,
        .format = VK_FORMAT_R8G8B8A8_SRGB,
    });
    {
        const auto px = makeCheckerRGBA(kTexW, kTexH);
        albedo.uploadStaged(px.data(), px.size());
    }

    // Phase 3.1: mesh.frag declares a shadowMap sampler ARRAY at
    // set=0 binding=3 with descriptorCount=kNumShadowCascades. Low-level
    // demos that don't run a shadow pass still have to bind *something*
    // to every slot. A single 1×1 white texture works because sampleShadow's
    // out-of-frustum branch returns 1.0 for our identity light-space
    // matrices, so the stub texel is never actually read — and we can
    // bind the same image into all cascade slots.
    vk::Image shadowStub(ctx, vk::Image::CreateInfo{
        .width  = 1, .height = 1,
        .format = VK_FORMAT_R8G8B8A8_UNORM,
    });
    {
        const std::uint8_t white[4] = { 0xFF, 0xFF, 0xFF, 0xFF };
        shadowStub.uploadStaged(white, sizeof(white));
    }

    // ─── Set layouts ──────────────────────────────────────────────────────
    VkDescriptorSetLayout viewSetLayout =
        vk::DescriptorSetLayoutBuilder()
            .addBinding(pbr::kAtmosphereBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kLightsBinding,     VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kViewBinding,       VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                                  VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT)
            // Phase 3.1 — shadow cascade-array binding (stub here, count=N).
            .addBinding(pbr::kShadowMapBinding,  VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                  VK_SHADER_STAGE_FRAGMENT_BIT,
                                                  pbr::kNumShadowCascades)
            // Phase 3.2 — multi-light shadow atlas binding (single sampler).
            // Stub here — every light keeps `areaUp.w < 0` so mesh.frag
            // never samples it; the binding itself still has to be valid.
            .addBinding(pbr::kShadowAtlasBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                   VK_SHADER_STAGE_FRAGMENT_BIT)
            // Phase 3.7+ — opaque-scene capture for §7.4 refraction. mesh.frag
            // declares this sampler unconditionally; this demo doesn't use
            // refraction (its draw never sets `kFeatureFlagRefraction`), but
            // the binding still has to be valid at pipeline creation. We
            // bind the 1×1 white stub so the descriptor is satisfied.
            .addBinding(pbr::kOpaqueSceneMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                       VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPlanarReflectionMapBinding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                                                            VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kPlanarReflectionParamsBinding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
                                                               VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(ctx.device().logical());

    VkDescriptorSetLayout materialSetLayout =
        vk::DescriptorSetLayoutBuilder()
            .addBinding(pbr::kMaterialScalarsBinding,
                        VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .addBinding(pbr::kAlbedoBinding,
                        VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_FRAGMENT_BIT)
            .build(ctx.device().logical());

    // ─── Pool sized for everything we'll allocate ─────────────────────────
    // 2 view sets × 4 UBOs each = 8 UBOs
    // 1 material set: 1 UBO + 1 sampler
    vk::DescriptorAllocator descAlloc(ctx,
        /*maxSets=*/kFramesInFlight + 1,
        /*sizes=*/{
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,         kFramesInFlight * 4 + 1},
            // 1 albedo + per-frame N-cascade shadow stubs + per-frame
            // single-tile atlas stub (Phase 3.2) + per-frame opaque-scene
            // and planar-reflection stubs.
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
              1 + kFramesInFlight * (pbr::kNumShadowCascades + 3u)},
        });

    vk::Buffer planarParams(ctx, sizeof(math::vec4),
                             VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                             vk::BufferLocation::HostVisible);
    {
        const math::vec4 zero(0.0f);
        planarParams.write(&zero, sizeof(zero));
    }

    // ─── Atmosphere + Lights buffers (shared across frames) ──────────────
    auto atmosBuf = std::make_unique<vk::Buffer>(
        ctx, sizeof(pbr::AtmosphereBlock),
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
    auto lightsBuf = std::make_unique<vk::Buffer>(
        ctx, sizeof(pbr::LightsBlock),
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);
    auto materialBuf = std::make_unique<vk::Buffer>(
        ctx, sizeof(pbr::PackedMaterialUBO),
        VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, vk::BufferLocation::HostVisible);

    // Atmosphere (warm sunset, a touch of pulse).
    {
        pbr::Atmosphere atmo{};
        atmo.horizonTint   = math::vec3(0.95f, 0.55f, 0.30f);
        atmo.zenithTint    = math::vec3(0.10f, 0.20f, 0.55f);
        atmo.worldRadiance = 0.8f;
        atmo.pulse         = 0.2f;
        const auto packed  = packAtmosphere(atmo);
        atmosBuf->write(&packed, sizeof(packed));
    }

    // Two lights: one directional + one point swinging across the front.
    {
        pbr::LightSourceRegistry reg{};
        reg.slots[0].kind     = pbr::LightKind::Directional;
        reg.slots[0].positionOrDirection = math::vec3( 0.4f, -1.0f, -0.4f);
        reg.slots[0].color    = math::vec3( 1.0f,  0.96f, 0.88f);
        reg.slots[0].radiance = 4.0f;

        reg.slots[1].kind     = pbr::LightKind::Point;
        reg.slots[1].positionOrDirection = math::vec3( 0.0f, 1.5f, 3.0f);
        reg.slots[1].color    = math::vec3( 0.55f, 0.85f, 1.0f);
        reg.slots[1].radiance = 12.0f;
        reg.slots[1].rangeMeters     = 14.0f;
        reg.slots[1].falloffExponent = 2.0f;

        const auto packedLights = reg.pack();
        pbr::LightsBlock lb{};
        // The first two slots are populated; everything else stays None
        // (positionKind.w = -1) by sentinel.
        lb.activeCount = reg.occupiedSlotSpan();
        for (std::size_t i = 0; i < packedLights.size(); ++i) {
            lb.lights[i] = packedLights[i];
        }
        // Manually set point-light specifics (the Phase 0 packer doesn't
        // currently flow `range` and `falloffExponent` into coneArea).
        lb.lights[1].auxiliary = math::vec4(/*cosOuter*/-1.0f, /*range*/14.0f,
                                             /*falloff*/2.0f,  /*areaWidth*/0.0f);
        lightsBuf->write(&lb, sizeof(lb));
    }

    // Material: low-metal, mid-roughness, with a subtle clearcoat.
    {
        pbr::Material mtl{};
        mtl.baseColorFactor          = math::vec4(1.0f, 1.0f, 1.0f, 1.0f);
        mtl.metallic                 = 0.15f;
        mtl.roughness                = 0.45f;
        mtl.clearcoatFactor          = 0.6f;
        mtl.clearcoatRoughnessFactor = 0.15f;
        const auto packed = pbr::pack(mtl);
        materialBuf->write(&packed, sizeof(packed));
    }

    // ─── Per-frame view UBO + descriptor sets ─────────────────────────────
    std::vector<std::unique_ptr<vk::Buffer>> viewBuffers;
    std::vector<VkDescriptorSet>             viewSets(kFramesInFlight);
    viewBuffers.reserve(kFramesInFlight);
    for (std::uint32_t i = 0; i < kFramesInFlight; ++i) {
        viewBuffers.push_back(std::make_unique<vk::Buffer>(
            ctx, sizeof(pbr::ViewBlock),
            VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
            vk::BufferLocation::HostVisible));
        viewSets[i] = descAlloc.allocate(viewSetLayout);

        VkDescriptorBufferInfo aBI{}, lBI{}, vBI{}, planarBI{};
        aBI.buffer = atmosBuf->handle();    aBI.range = sizeof(pbr::AtmosphereBlock);
        lBI.buffer = lightsBuf->handle();   lBI.range = sizeof(pbr::LightsBlock);
        vBI.buffer = viewBuffers[i]->handle(); vBI.range = sizeof(pbr::ViewBlock);
        planarBI.buffer = planarParams.handle(); planarBI.range = sizeof(math::vec4);

        // Same 1×1 white stub bound into every cascade slot — identity
        // light-space matrices keep the sample path on the lit branch.
        std::array<VkDescriptorImageInfo, pbr::kNumShadowCascades> sIIs{};
        for (auto& info : sIIs) info = shadowStub.descriptorInfo();
        // Phase 3.2: same stub bound at the atlas slot. Every light keeps
        // its sentinel atlas index (-1) so mesh.frag's sampleShadowAtlas
        // path is never reached and the texel is never sampled.
        VkDescriptorImageInfo aII = shadowStub.descriptorInfo();
        // Phase 3.7+ — opaque-scene capture stub. The cube demo never sets
        // `kFeatureFlagRefraction`, so mesh.frag's refraction branch is
        // unreachable here; we still bind the same 1×1 white stub so the
        // descriptor at set=0 binding=4 is valid at draw time.
        VkDescriptorImageInfo oII = shadowStub.descriptorInfo();

        VkWriteDescriptorSet w[8]{};
        for (auto& wi : w) wi.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = viewSets[i]; w[0].dstBinding = pbr::kAtmosphereBinding;
        w[0].descriptorCount = 1;  w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[0].pBufferInfo = &aBI;
        w[1].dstSet = viewSets[i]; w[1].dstBinding = pbr::kLightsBinding;
        w[1].descriptorCount = 1;  w[1].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[1].pBufferInfo = &lBI;
        w[2].dstSet = viewSets[i]; w[2].dstBinding = pbr::kViewBinding;
        w[2].descriptorCount = 1;  w[2].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[2].pBufferInfo = &vBI;
        w[3].dstSet = viewSets[i]; w[3].dstBinding = pbr::kShadowMapBinding;
        w[3].descriptorCount = pbr::kNumShadowCascades;
        w[3].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[3].pImageInfo      = sIIs.data();
        w[4].dstSet = viewSets[i]; w[4].dstBinding = pbr::kShadowAtlasBinding;
        w[4].descriptorCount = 1;
        w[4].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[4].pImageInfo      = &aII;
        w[5].dstSet = viewSets[i]; w[5].dstBinding = pbr::kOpaqueSceneMapBinding;
        w[5].descriptorCount = 1;
        w[5].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[5].pImageInfo      = &oII;
        w[6].dstSet = viewSets[i]; w[6].dstBinding = pbr::kPlanarReflectionMapBinding;
        w[6].descriptorCount = 1;
        w[6].descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[6].pImageInfo      = &oII;
        w[7].dstSet = viewSets[i]; w[7].dstBinding = pbr::kPlanarReflectionParamsBinding;
        w[7].descriptorCount = 1;
        w[7].descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[7].pBufferInfo     = &planarBI;
        vkUpdateDescriptorSets(ctx.device().logical(), 8, w, 0, nullptr);
    }

    // ─── Material set ─────────────────────────────────────────────────────
    VkDescriptorSet materialSet = descAlloc.allocate(materialSetLayout);
    {
        VkDescriptorBufferInfo mBI{};
        mBI.buffer = materialBuf->handle();
        mBI.range  = sizeof(pbr::PackedMaterialUBO);
        VkDescriptorImageInfo aII = albedo.descriptorInfo();

        VkWriteDescriptorSet w[2]{};
        for (auto& wi : w) wi.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w[0].dstSet = materialSet; w[0].dstBinding = pbr::kMaterialScalarsBinding;
        w[0].descriptorCount = 1;  w[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w[0].pBufferInfo = &mBI;
        w[1].dstSet = materialSet; w[1].dstBinding = pbr::kAlbedoBinding;
        w[1].descriptorCount = 1;  w[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w[1].pImageInfo = &aII;
        vkUpdateDescriptorSets(ctx.device().logical(), 2, w, 0, nullptr);
    }

    // ─── Pipeline ─────────────────────────────────────────────────────────
    vk::Pipeline::CreateInfo pci{};
    pci.vertexShaderPath   = "shaders/mesh.vert.spv";
    pci.fragmentShaderPath = "shaders/mesh.frag.spv";
    pci.colorFormat        = swap.colorFormat();
    pci.depthFormat        = swap.depthFormat();
    pci.pushConstantSize   = sizeof(pbr::MeshPushConstantBlock);
    pci.setLayouts         = { viewSetLayout, materialSetLayout };
    vk::Pipeline pipeline(ctx, pci);

    // ─── Frame loop ───────────────────────────────────────────────────────
    while (!ctx.window().shouldClose()) {
        ctx.window().pollEvents();

        loop.drawFrame([&](const vk::FrameContext& fc) {
            const float aspect = static_cast<float>(fc.extent.width)
                                / static_cast<float>(fc.extent.height);
            const math::vec3 eye(0.0f, 1.5f, 4.5f);
            const math::mat4 P = math::perspectiveVk(
                math::radians(50.0f), aspect, 0.1f, 100.0f);
            const math::mat4 V = math::lookAt(
                eye, math::vec3(0.0f), math::vec3(0.0f, 1.0f, 0.0f));

            pbr::ViewBlock vb{};
            vb.viewProjection = P * V;
            for (auto& m : vb.lightSpaceMatrices)  m = math::mat4(1.0f);
            for (auto& m : vb.shadowLightMatrices) m = math::mat4(1.0f);
            vb.cascadeSplits     = math::vec4(1e30f);   // never split — cascade 0 always
            vb.eyePosWorld       = math::vec4(eye, 1.0f);
            // 2×2 packing → tile size = 0.5 in normalized atlas coords.
            // Unused here (no light claims a tile) but harmless.
            vb.shadowAtlasParams = math::vec4(0.5f, 0.5f, 0.0f, 0.0f);
            viewBuffers[fc.frameIndex]->write(&vb, sizeof(vb));

            const float spin = static_cast<float>(fc.totalSeconds);
            math::mat4 M = math::mat4(1.0f);
            M = glm::rotate(M, spin * 0.7f, math::vec3(0, 1, 0));
            M = glm::rotate(M, spin * 0.3f, math::vec3(1, 0, 0));

            pbr::MeshPushConstantBlock pc{};
            pc.modelMatrix = M;
            pc.baseColor   = math::vec4(1.0f);
            pc.renderMode = static_cast<std::uint32_t>(mgfx::pbr::RenderMode::Full);     // full PBR path
            pc.featureFlags = 0;

            VkClearValue cc{}; cc.color        = { { 0.06f, 0.07f, 0.09f, 1.0f } };
            VkClearValue dc{}; dc.depthStencil = { 1.0f, 0 };

            VkRenderingAttachmentInfo color{};
            color.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            color.imageView   = fc.swapchainImageView;
            color.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            color.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color.storeOp     = VK_ATTACHMENT_STORE_OP_STORE;
            color.clearValue  = cc;
            VkRenderingAttachmentInfo depth{};
            depth.sType       = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            depth.imageView   = fc.depthImageView;
            depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
            depth.loadOp      = VK_ATTACHMENT_LOAD_OP_CLEAR;
            depth.storeOp     = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            depth.clearValue  = dc;
            VkRenderingInfo ri{};
            ri.sType                = VK_STRUCTURE_TYPE_RENDERING_INFO;
            ri.renderArea.extent    = fc.extent;
            ri.layerCount           = 1;
            ri.colorAttachmentCount = 1;
            ri.pColorAttachments    = &color;
            ri.pDepthAttachment     = &depth;
            vkCmdBeginRendering(fc.cmd, &ri);

            pipeline.bindAndSetViewport(fc.cmd, fc.extent);

            VkDescriptorSet sets[] = { viewSets[fc.frameIndex], materialSet };
            vkCmdBindDescriptorSets(fc.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    pipeline.layout(), 0, 2, sets, 0, nullptr);

            vkCmdPushConstants(fc.cmd, pipeline.layout(),
                                VK_SHADER_STAGE_VERTEX_BIT
                                 | VK_SHADER_STAGE_FRAGMENT_BIT,
                                0, sizeof(pc), &pc);

            VkBuffer     iBuf = identityInstance.handle();
            VkDeviceSize iOff = 0;
            vkCmdBindVertexBuffers(fc.cmd, vk::kInstanceBinding, 1, &iBuf, &iOff);

            cube.draw(fc.cmd);
            vkCmdEndRendering(fc.cmd);
        });
    }

    loop.waitIdle();
    vkDestroyDescriptorSetLayout(ctx.device().logical(), materialSetLayout, nullptr);
    vkDestroyDescriptorSetLayout(ctx.device().logical(), viewSetLayout, nullptr);
    return 0;
}
catch (const std::exception& e) {
    std::fprintf(stderr, "[mgfx cube demo] fatal: %s\n", e.what());
    return 1;
}

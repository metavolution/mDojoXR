#include "mgfx/nature/ProceduralMaterialBake.h"
#include "ProceduralMaterialBakePlan.h"
#include <mgfx/vk/Buffer.h>
#include <mgfx/vk/Context.h>
#include <mgfx/vk/Common.h>
#include <mgfx/vk/Descriptor.h>
#include <mgfx/vk/Pipeline.h>
#include "../vk/ColdGraphicsCommands.h"
#include <chrono>
#include <cstddef>
#include <exception>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace mgfx::nature {
namespace {
void check(VkResult result, const char* operation) {
    if (result != VK_SUCCESS) throw mgfx::vk::VulkanError(
        std::string("nature material ") + operation + " failed: " + std::to_string(result),result);
}
struct BakePush {
    std::uint32_t size, seed, family;
    float tileMeters, grainMeters, hue;
    std::uint32_t chainPixels, previousOffset, currentOffset, baseLevel;
    std::uint32_t operation, baseExtent;
    std::uint32_t generatorVersion;
    float brickAspect, petrify, corrosion, damageUvX, damageUvY, wetness;
};
static_assert(sizeof(MaterialGeneratePush) == 24 && offsetof(BakePush, chainPixels) == 24 &&
              offsetof(BakePush, generatorVersion) == 48 && offsetof(BakePush, brickAspect) == 52 &&
              offsetof(BakePush, wetness) == 72 && sizeof(BakePush) == 76,
              "material shader push-constant layout");
static_assert(offsetof(BakePush, size) == offsetof(MaterialGeneratePush, extent) &&
              offsetof(BakePush, seed) == offsetof(MaterialGeneratePush, seed) &&
              offsetof(BakePush, family) == offsetof(MaterialGeneratePush, family) &&
              offsetof(BakePush, tileMeters) == offsetof(MaterialGeneratePush, tileMeters) &&
              offsetof(BakePush, grainMeters) == offsetof(MaterialGeneratePush, grainMeters) &&
              offsetof(BakePush, hue) == offsetof(MaterialGeneratePush, hue),
              "public generation fields must remain the first six words");

using detail::BakePlan;

BakePlan validateBakeDevice(mgfx::vk::Context& ctx, std::uint32_t extent, std::uint64_t maxPayloadBytes,
                            std::size_t outputCount = 1) {
    BakePlan plan = detail::makeBakePlan(extent, maxPayloadBytes, outputCount);
    // Packed RGB families plus float normal means and versioned roughness moments.
    // Keep statistical mips in float until final encoding, as TextureMipChain does.
    // One 256-bin alpha histogram plus one retained base-coverage count.
    const auto& properties = ctx.device().properties();
    const auto& limits = properties.limits;
    const std::uint32_t groups = (extent + 7) / 8;
    if (plan.scratchBytes > limits.maxStorageBufferRange || extent > limits.maxImageDimension2D ||
        limits.maxPushConstantsSize < sizeof(BakePush) || limits.maxComputeWorkGroupInvocations < 64 ||
        limits.maxComputeWorkGroupSize[0] < 8 || limits.maxComputeWorkGroupSize[1] < 8 ||
        limits.maxComputeWorkGroupSize[2] < 1 || limits.maxComputeWorkGroupCount[0] < groups ||
        limits.maxComputeWorkGroupCount[1] < groups || limits.maxComputeWorkGroupCount[2] < 1 ||
        limits.maxComputeSharedMemorySize < 257U * sizeof(std::uint32_t))
        throw std::runtime_error("nature material exceeds device limits");
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(ctx.device().physical(),VK_FORMAT_R8G8B8A8_UNORM,&format);
    constexpr auto required=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                            VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    if ((format.optimalTilingFeatures & required) != required)
        throw std::runtime_error("nature material image format lacks linear sampled support");
    const auto family = ctx.device().queueFamilies().graphics;
    std::uint32_t familyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.device().physical(), &familyCount, nullptr);
    std::vector<VkQueueFamilyProperties> families(familyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(ctx.device().physical(), &familyCount, families.data());
    if (family >= familyCount || !(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT))
        throw std::runtime_error("graphics queue does not support material compute");

    VkImageFormatProperties imageLimits{};
    const VkResult imageSupport = vkGetPhysicalDeviceImageFormatProperties(
        ctx.device().physical(), VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D,
        VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
        0, &imageLimits);
    if (imageSupport != VK_SUCCESS || extent > imageLimits.maxExtent.width ||
        extent > imageLimits.maxExtent.height || imageLimits.maxExtent.depth < 1 ||
        plan.mipCount > imageLimits.maxMipLevels || imageLimits.maxArrayLayers < 1 ||
        !(imageLimits.sampleCounts & VK_SAMPLE_COUNT_1_BIT) ||
        VkDeviceSize(plan.chainPixels) * 4 > imageLimits.maxResourceSize)
        throw std::runtime_error("nature material image usage exceeds format limits");
    return plan;
}

bool isFoliage(const SurfaceMaterialRecipe& recipe) noexcept {
    return recipe.family==MaterialFamily::FoliageCard || recipe.family==MaterialFamily::BankFoliageCard;
}

std::shared_ptr<SurfaceMaterialImages> createBakeImages(mgfx::vk::Context& ctx,
                                                        const SurfaceMaterialRecipe& recipe,
                                                        const BakePlan& plan) {
    mgfx::vk::Image::CreateInfo imageInfo{};
    imageInfo.width=plan.extent; imageInfo.height=plan.extent;
    imageInfo.format=VK_FORMAT_R8G8B8A8_UNORM;
    imageInfo.usage=VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    imageInfo.explicitMipLevels=plan.mipCount;
    if (isFoliage(recipe)) {
        // The atlas is one card, not a tiled ground material: do not sample
        // the rooted bottom row through its empty top edge.
        imageInfo.addressU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        imageInfo.addressV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    }
    auto result=std::make_shared<SurfaceMaterialImages>();
    result->albedo=std::make_shared<mgfx::vk::Image>(ctx,imageInfo);
    result->normalMean=std::make_shared<mgfx::vk::Image>(ctx,imageInfo);
    result->mrao=std::make_shared<mgfx::vk::Image>(ctx,imageInfo);
    return result;
}

// Pipeline, layout and one descriptor set bound to one scratch buffer. The
// cold API creates one per call; MaterialBaker creates one for its lifetime.
struct BakeProgram {
    VkDevice device;
    VkDescriptorSetLayout layout = VK_NULL_HANDLE;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    std::unique_ptr<mgfx::vk::Pipeline> pipeline;
    BakeProgram(mgfx::vk::Context& ctx, VkBuffer scratch, VkDeviceSize scratchBytes)
        : device(ctx.device().logical()) {
        try {
            layout=mgfx::vk::DescriptorSetLayoutBuilder().addBinding(0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,VK_SHADER_STAGE_COMPUTE_BIT).build(device);
            VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1};
            VkDescriptorPoolCreateInfo descriptorInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            descriptorInfo.maxSets=1; descriptorInfo.poolSizeCount=1; descriptorInfo.pPoolSizes=&poolSize;
            check(vkCreateDescriptorPool(device,&descriptorInfo,nullptr,&descriptors),"descriptor pool");
            VkDescriptorSetAllocateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            setInfo.descriptorPool=descriptors; setInfo.descriptorSetCount=1; setInfo.pSetLayouts=&layout;
            check(vkAllocateDescriptorSets(device,&setInfo,&set),"descriptor set");
            VkDescriptorBufferInfo bufferInfo{scratch,0,scratchBytes};
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet=set; write.dstBinding=0; write.descriptorCount=1;
            write.descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; write.pBufferInfo=&bufferInfo;
            vkUpdateDescriptorSets(device,1,&write,0,nullptr);
            mgfx::vk::Pipeline::ComputeCreateInfo ci{};
            ci.computeShaderPath="shaders/island_material.comp.spv"; ci.pushConstantSize=sizeof(BakePush);
            ci.pushConstantStages=VK_SHADER_STAGE_COMPUTE_BIT; ci.setLayouts={layout};
            pipeline=std::make_unique<mgfx::vk::Pipeline>(ctx,ci);
        } catch (...) {
            destroy();
            throw;
        }
    }
    ~BakeProgram() { destroy(); }
    BakeProgram(const BakeProgram&) = delete;
    BakeProgram& operator=(const BakeProgram&) = delete;
private:
    void destroy() noexcept {
        pipeline.reset();
        if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
        if (layout) vkDestroyDescriptorSetLayout(device, layout, nullptr);
        descriptors = VK_NULL_HANDLE; layout = VK_NULL_HANDLE;
    }
};

// The single bake recording: generation + statistical mips into scratch, then
// copies into three RGBA8 chains left in SHADER_READ_ONLY_OPTIMAL. Output
// contents are discarded (UNDEFINED); callers ensure any previous use has
// retired. Scratch is fully rewritten before it is read.
void recordBake(VkCommandBuffer cmd, const BakeProgram& program, VkBuffer scratch,
                const SurfaceMaterialRecipe& recipe, const MaterialGeneratePush& requested,
                const BakePlan& plan, const SurfaceMaterialImages& output) {
    const std::uint32_t extent = plan.extent, mipCount = plan.mipCount, chainPixels = plan.chainPixels;
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,program.pipeline->handle());
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,program.pipeline->layout(),0,1,&program.set,0,nullptr);
    std::uint32_t offset=0, previous=0, size=extent;
    for (std::uint32_t mip=0; mip<mipCount; ++mip) {
        BakePush push{size,requested.seed,requested.family,requested.tileMeters,requested.grainMeters,requested.hue,
                      chainPixels,previous,offset,mip==0 ? 1u : 0u,0u,extent,recipe.generatorVersion,
                      recipe.brickAspect,recipe.petrify,recipe.corrosion,recipe.damageUvX,recipe.damageUvY,recipe.wetness};
        vkCmdPushConstants(cmd,program.pipeline->layout(),VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
        vkCmdDispatch(cmd,(size+7)/8,(size+7)/8,1);
        VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        barrier.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,1,&barrier,0,nullptr,0,nullptr);
        if (isFoliage(recipe)) {
            // Histogram lives after the seven full mip chains. Keep its final
            // count word across mip levels; only clear the 256 bins.
            const VkDeviceSize histogramOffset=VkDeviceSize(7U)*chainPixels*sizeof(std::uint32_t);
            vkCmdFillBuffer(cmd,scratch,histogramOffset,256U*sizeof(std::uint32_t),0U);
            VkMemoryBarrier filled{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            filled.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            filled.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0,1,&filled,0,nullptr,0,nullptr);
            push.operation=1u;
            vkCmdPushConstants(cmd,program.pipeline->layout(),VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
            vkCmdDispatch(cmd,(size+7)/8,(size+7)/8,1);
            VkMemoryBarrier histogramReady{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            histogramReady.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            histogramReady.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0,1,&histogramReady,0,nullptr,0,nullptr);
            push.operation=2u;
            vkCmdPushConstants(cmd,program.pipeline->layout(),VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(push),&push);
            vkCmdDispatch(cmd,mip==0 ? 1u : (size+7)/8,mip==0 ? 1u : (size+7)/8,1);
            VkMemoryBarrier calibrated{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            calibrated.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
            calibrated.dstAccessMask=VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0,1,&calibrated,0,nullptr,0,nullptr);
        }
        previous=offset; offset+=size*size; size/=2;
    }
    std::array<const mgfx::vk::Image*,3> images{output.albedo.get(),output.normalMean.get(),output.mrao.get()};
    for (std::uint32_t channel=0; channel<3; ++channel) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcAccessMask=0; barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED; barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=images[channel]->handle(); barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,mipCount,0,1};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        vkCmdCopyBufferToImage(cmd,scratch,images[channel]->handle(),VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,mipCount,plan.copies[channel].data());
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    }
}

std::unique_ptr<mgfx::vk::Buffer> makeScratch(mgfx::vk::Context& ctx, const BakePlan& plan) {
    return std::make_unique<mgfx::vk::Buffer>(ctx,plan.scratchBytes,
        VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        mgfx::vk::BufferLocation::DeviceLocal);
}
} // namespace

std::shared_ptr<const SurfaceMaterialImages> bakeMaterial(mgfx::vk::Context& ctx, const SurfaceMaterialRecipe& recipe, std::uint32_t extent, std::uint64_t maxPayloadBytes) {
    const auto requested = materialGeneratePush(recipe, extent);
    const BakePlan plan = validateBakeDevice(ctx, extent, maxPayloadBytes);
    auto result = createBakeImages(ctx, recipe, plan);
    const auto scratch = makeScratch(ctx, plan);
    const BakeProgram program(ctx, scratch->handle(), plan.scratchBytes);
    // Declared after all command-referenced resources, so retirement happens
    // before they unwind even if submission or waiting reports an error.
    mgfx::vk::ColdGraphicsCommands commands(ctx.device());
    recordBake(commands.commandBuffer(), program, scratch->handle(), recipe, requested, plan, *result);
    commands.submitAndWait();
    return result;
}

std::vector<std::shared_ptr<const SurfaceMaterialImages>> bakeMaterials(
    mgfx::vk::Context& ctx, std::span<const SurfaceMaterialRecipe> recipes,
    std::uint32_t extent, std::uint64_t maxPayloadBytes) {
    if (recipes.empty()) return {};

    const BakePlan plan = validateBakeDevice(ctx, extent, maxPayloadBytes, recipes.size());
    std::vector<MaterialGeneratePush> requested;
    requested.reserve(recipes.size());
    for (const auto& recipe : recipes) requested.push_back(materialGeneratePush(recipe, extent));

    std::vector<std::shared_ptr<const SurfaceMaterialImages>> results;
    results.reserve(recipes.size());
    for (const auto& recipe : recipes) results.push_back(createBakeImages(ctx, recipe, plan));
    const auto scratch = makeScratch(ctx, plan);
    const BakeProgram program(ctx, scratch->handle(), plan.scratchBytes);
    // Retire commands before any resources they reference can unwind.
    mgfx::vk::ColdGraphicsCommands commands(ctx.device());
    const VkCommandBuffer cmd = commands.commandBuffer();
    for (std::size_t i = 0; i < recipes.size(); ++i) {
        if (i != 0) {
            // Complete prior scratch reads and writes before the next bake
            // overwrites it, including copies and foliage histogram fills.
            VkBufferMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2};
            barrier.srcStageMask = barrier.dstStageMask =
                VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            barrier.srcAccessMask = barrier.dstAccessMask =
                VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT |
                VK_ACCESS_2_TRANSFER_READ_BIT | VK_ACCESS_2_TRANSFER_WRITE_BIT;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer = scratch->handle();
            barrier.offset = 0;
            barrier.size = plan.scratchBytes;
            VkDependencyInfo dependency{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
            dependency.bufferMemoryBarrierCount = 1;
            dependency.pBufferMemoryBarriers = &barrier;
            vkCmdPipelineBarrier2(cmd, &dependency);
        }
        recordBake(cmd, program, scratch->handle(), recipes[i], requested[i], plan, *results[i]);
    }
    commands.submitAndWait();
    return results;
}

// ── MaterialBaker: bounded asynchronous owner ────────────────────────────────
struct MaterialBaker::Impl {
    using Clock = std::chrono::steady_clock;
    mgfx::vk::Context* ctx = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    Config config;
    BakePlan plan;
    std::unique_ptr<mgfx::vk::Buffer> scratch;
    std::unique_ptr<BakeProgram> program;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;

    struct Desire { std::uint64_t revision; SurfaceMaterialRecipe recipe; };
    std::optional<Desire> pending;
    // Retained only when submitting a new desire fails after a harvest.
    std::optional<Generation> ready;
    std::optional<SurfaceMaterialRecipe> lastRequestedRecipe;
    // In-flight candidate: images + scratch + command buffer are referenced by
    // the GPU until `fence` signals; none of them is reused or released before.
    bool inFlight = false;
    Desire flight{};
    std::shared_ptr<SurfaceMaterialImages> flightImages;
    Clock::time_point flightStart{};
    Status status{};

    struct PooledTriplet {
        std::shared_ptr<SurfaceMaterialImages> images;
        bool clampToEdge = false;
    };
    std::vector<PooledTriplet> retiredPool;

    static bool isExclusiveTriplet(const std::shared_ptr<SurfaceMaterialImages>& t) noexcept {
        return t && t.use_count() == 1 && t->albedo && t->normalMean && t->mrao &&
               t->albedo.use_count() == 1 && t->normalMean.use_count() == 1 && t->mrao.use_count() == 1;
    }

    std::shared_ptr<SurfaceMaterialImages> acquireBakeImages(const SurfaceMaterialRecipe& recipe) {
        const bool clamp = isFoliage(recipe);
        for (std::size_t i = 0; i < retiredPool.size(); ++i) {
            if (retiredPool[i].clampToEdge == clamp && isExclusiveTriplet(retiredPool[i].images)) {
                auto reused = std::move(retiredPool[i].images);
                retiredPool.erase(retiredPool.begin() + static_cast<std::ptrdiff_t>(i));
                ++status.recycledImageTriplets;
                return reused;
            }
        }
        return createBakeImages(*ctx, recipe, plan);
    }

    void destroyNative() noexcept {
        if (fence) vkDestroyFence(device, fence, nullptr);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        fence = VK_NULL_HANDLE; pool = VK_NULL_HANDLE; cmd = VK_NULL_HANDLE;
    }
    // Unknown retirement must not free possibly in-use resources: follow the
    // backend cold-command policy (terminate) rather than guess.
    void waitRetiredOrTerminate() noexcept {
        if (!inFlight) return;
        VkResult r = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST)
            r = vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        if (r != VK_SUCCESS && r != VK_ERROR_DEVICE_LOST) std::terminate();
    }
    void submit(const Desire& desire) {
        const auto requested = materialGeneratePush(desire.recipe, plan.extent);
        auto images = acquireBakeImages(desire.recipe);
        try {
            check(vkResetCommandPool(device, pool, 0), "command pool reset");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            check(vkBeginCommandBuffer(cmd, &begin), "command begin");
            recordBake(cmd, *program, scratch->handle(), desire.recipe, requested, plan, *images);
            check(vkEndCommandBuffer(cmd), "command end");
            check(vkResetFences(device, 1, &fence), "fence reset");
            VkCommandBufferSubmitInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
            commandInfo.commandBuffer = cmd;
            VkSubmitInfo2 submission{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
            submission.commandBufferInfoCount = 1;
            submission.pCommandBufferInfos = &commandInfo;
            VkResult submitted;
            {
                const auto queueAccess = ctx->device().lockGraphicsQueue();
                submitted = vkQueueSubmit2(ctx->device().graphicsQueue(), 1, &submission, fence);
            }
            if (submitted == VK_SUCCESS) {
                inFlight = true;
                flight = desire;
                flightImages = std::move(images);
                flightStart = Clock::now();
                ++status.submittedBakes;
                return;
            }
            // OOM leaves referenced resources unaffected; device loss settles them.
            // Anything else: conservatively drain before anything can unwind.
            if (submitted != VK_ERROR_OUT_OF_HOST_MEMORY && submitted != VK_ERROR_OUT_OF_DEVICE_MEMORY &&
                submitted != VK_ERROR_DEVICE_LOST) {
                try {
                    const auto queueAccess = ctx->device().lockGraphicsQueue();
                    const VkResult drained = vkQueueWaitIdle(ctx->device().graphicsQueue());
                    if (drained != VK_SUCCESS && drained != VK_ERROR_DEVICE_LOST) std::terminate();
                } catch (...) {
                    // Even a queue-lock failure leaves retirement unproven.
                    std::terminate();
                }
            }
            check(submitted, "queue submit");
        } catch (...) {
            // Only unsubmitted or settled work can reach this rollback.
            // Cold-reserved capacity makes rollback allocation-free; a reused
            // triplet has vacated a slot. A fresh candidate may use a free slot too.
            if (images && retiredPool.size() < config.maxPooledImageTriplets)
                retiredPool.push_back(PooledTriplet{std::move(images), isFoliage(desire.recipe)});
            throw;
        }
    }
};

MaterialBaker::MaterialBaker(vk::Context& context, const Config& config) : m(std::make_unique<Impl>()) {
    m->ctx = &context;
    m->device = context.device().logical();
    m->config = config;
    m->plan = validateBakeDevice(context, config.extent, config.maxPayloadBytes);
    // Reserve bookkeeping while cold so recycling after publication cannot allocate.
    m->retiredPool.reserve(config.maxPooledImageTriplets);
    m->scratch = makeScratch(context, m->plan);
    m->program = std::make_unique<BakeProgram>(context, m->scratch->handle(), m->plan.scratchBytes);
    try {
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        poolInfo.queueFamilyIndex = context.device().queueFamilies().graphics;
        check(vkCreateCommandPool(m->device, &poolInfo, nullptr, &m->pool), "command pool");
        VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool = m->pool;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1;
        check(vkAllocateCommandBuffers(m->device, &allocation, &m->cmd), "command buffer");
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        check(vkCreateFence(m->device, &fenceInfo, nullptr, &m->fence), "fence");
    } catch (...) {
        m->destroyNative();
        throw;
    }
}

MaterialBaker::~MaterialBaker() {
    if (!m) return;
    m->waitRetiredOrTerminate();
    m->destroyNative();
}

std::uint64_t MaterialBaker::request(const SurfaceMaterialRecipe& recipe) {
    (void)materialGeneratePush(recipe, m->plan.extent); // Eager validation; throws invalid_argument.
    if (m->status.requestedRevision == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("material bake revision exhausted");
    if (m->pending) ++m->status.coalescedRequests;
    const std::uint64_t revision = ++m->status.requestedRevision;
    m->pending = Impl::Desire{revision, recipe};
    m->lastRequestedRecipe = recipe;
    return revision;
}

std::uint64_t MaterialBaker::requestIfChanged(const SurfaceMaterialRecipe& recipe) {
    if (m->lastRequestedRecipe && *m->lastRequestedRecipe == recipe) {
        ++m->status.unchangedRequests;
        return m->status.requestedRevision;
    }
    return request(recipe);
}

std::optional<MaterialBaker::Generation> MaterialBaker::poll(SubmissionPolicy policy) {
    if (m->ready) {
        auto completed = std::move(m->ready);
        m->ready.reset();
        completed->superseded = m->status.requestedRevision > completed->revision;
        return completed;
    }
    std::optional<Generation> completed;
    if (m->inFlight) {
        const VkResult state = vkGetFenceStatus(m->device, m->fence);
        if (state == VK_SUCCESS) {
            m->inFlight = false;
            m->status.inFlightRevision = 0;
            m->status.completedRevision = m->flight.revision;
            ++m->status.completedBakes;
            m->status.lastLatencySeconds =
                std::chrono::duration<double>(Impl::Clock::now() - m->flightStart).count();
            completed = Generation{m->flight.revision, m->flight.recipe, std::move(m->flightImages), false};
            m->flightImages.reset();
        } else if (state == VK_ERROR_DEVICE_LOST) {
            m->inFlight = false; // Device loss settles GPU obligations.
            m->status.inFlightRevision = 0;
            m->flightImages.reset();
            check(state, "fence status");
        } else if (state != VK_NOT_READY) {
            check(state, "fence status");
        }
    }
    if (policy == SubmissionPolicy::Allow && !m->inFlight && m->pending) {
        const auto desire = *m->pending;
        m->pending.reset();
        try {
            m->submit(desire);
        } catch (...) {
            // Keep the latest desire for a later retry; the active material
            // (owned by the caller) is untouched by a failed candidate.
            m->pending = desire;
            m->ready = std::move(completed);
            m->status.inFlightRevision = m->inFlight ? m->flight.revision : 0;
            throw;
        }
    }
    if (completed) completed->superseded = m->status.requestedRevision > completed->revision;
    m->status.inFlightRevision = m->inFlight ? m->flight.revision : 0;
    return completed;
}

void MaterialBaker::recycle(std::shared_ptr<const SurfaceMaterialImages> images) noexcept {
    if (!m || !images || m->config.maxPooledImageTriplets == 0) return;
    if (!images->albedo || !images->normalMean || !images->mrao) return;
    if (!images->albedo->belongsTo(*m->ctx) || !images->normalMean->belongsTo(*m->ctx) ||
        !images->mrao->belongsTo(*m->ctx)) return;
    if (images->albedo->width() != m->plan.extent || images->albedo->height() != m->plan.extent ||
        images->albedo->mipLevels() != m->plan.mipCount ||
        images->albedo->format() != VK_FORMAT_R8G8B8A8_UNORM ||
        images->normalMean->width() != m->plan.extent || images->normalMean->height() != m->plan.extent ||
        images->normalMean->mipLevels() != m->plan.mipCount ||
        images->normalMean->format() != VK_FORMAT_R8G8B8A8_UNORM ||
        images->mrao->width() != m->plan.extent || images->mrao->height() != m->plan.extent ||
        images->mrao->mipLevels() != m->plan.mipCount ||
        images->mrao->format() != VK_FORMAT_R8G8B8A8_UNORM) return;
    for (const auto& entry : m->retiredPool)
        if (entry.images.get() == images.get()) return;
    const auto* state = images->albedo->samplerState();
    const bool clamp = state && state->addressU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (m->retiredPool.size() >= m->config.maxPooledImageTriplets) {
        // Evict before inserting: cold-reserved capacity bounds this no-throw path.
        // Prefer the oldest still-referenced entry over an immediately reusable one.
        auto it = std::find_if(m->retiredPool.begin(), m->retiredPool.end(),
                               [](const Impl::PooledTriplet& p) { return !Impl::isExclusiveTriplet(p.images); });
        if (it != m->retiredPool.end()) {
            m->retiredPool.erase(it);
        } else {
            // Publication can leave child owners on the incoming triplet. Keep
            // ready capacity when its sampler class is already represented.
            const auto sameClass = std::find_if(m->retiredPool.begin(), m->retiredPool.end(),
                [clamp](const Impl::PooledTriplet& p) { return p.clampToEdge == clamp; });
            if (sameClass != m->retiredPool.end()) return;
            m->retiredPool.erase(m->retiredPool.begin());
        }
    }
    m->retiredPool.push_back(Impl::PooledTriplet{
        std::const_pointer_cast<SurfaceMaterialImages>(std::move(images)), clamp});
}

void MaterialBaker::drain() {
    if (!m->inFlight) return;
    const VkResult r = vkWaitForFences(m->device, 1, &m->fence, VK_TRUE, UINT64_MAX);
    if (r == VK_ERROR_DEVICE_LOST) {
        m->inFlight = false;
        m->status.inFlightRevision = 0;
        m->flightImages.reset();
    }
    check(r, "fence wait");
    // Signaled fence: the next poll() harvests this generation.
}

MaterialBaker::Status MaterialBaker::status() const noexcept { return m->status; }

std::array<mgfx::MaterialImageBinding,3> materialBindings(const SurfaceMaterialImages& images) {
    if (!images.albedo || !images.normalMean || !images.mrao) throw std::invalid_argument("incomplete nature material images");
    return {{
        {mgfx::pbr::kAlbedoBinding,images.albedo->descriptorInfo(),images.albedo},
        {mgfx::pbr::kNormalBinding,images.normalMean->descriptorInfo(),images.normalMean,mgfx::NormalMapEncoding::Rgba8Mean},
        {mgfx::pbr::kMraoBinding,images.mrao->descriptorInfo(),images.mrao}
    }};
}
} // namespace mgfx::nature

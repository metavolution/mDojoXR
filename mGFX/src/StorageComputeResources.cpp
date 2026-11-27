#include "mgfx/StorageComputeResources.h"
#include "mgfx/Engine.h"
#include "mgfx/vk/Buffer.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Descriptor.h"
#include "mgfx/vk/Pipeline.h"

#include <atomic>
#include <cstddef>
#include <limits>
#include <vector>

namespace mgfx {
namespace {
std::atomic<std::uint64_t> nextIdentity{1U};
std::uint64_t allocateIdentity() noexcept {
    auto value = nextIdentity.load();
    while (value && value != std::numeric_limits<std::uint64_t>::max())
        if (nextIdentity.compare_exchange_weak(value, value + 1U)) return value;
    return 0U;
}
const std::string emptyName;
} // namespace

struct StorageComputeResources::State {
    struct Program {
        VkDescriptorSetLayout layout = VK_NULL_HANDLE;
        std::unique_ptr<vk::Pipeline> pipeline;
        std::vector<VkDescriptorSet> sets;
    };
    Engine* engine = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    std::uint32_t frameSlots = 0U;
    std::uint32_t scratchCount = 0U;
    std::uint64_t scratchBytes = 0U;
    std::vector<Program> programs;
    std::unique_ptr<vk::DescriptorAllocator> allocator;
    std::vector<std::unique_ptr<vk::Buffer>> scratch;
    std::vector<std::string> slotNames;

    ~State() {
        // Pipeline layouts and descriptor sets stop borrowing set layouts first.
        for (auto& program : programs) program.pipeline.reset();
        allocator.reset();
        for (auto& program : programs)
            if (program.layout != VK_NULL_HANDLE)
                vkDestroyDescriptorSetLayout(device, program.layout, nullptr);
    }
};

StorageComputeResources::~StorageComputeResources() = default;

std::shared_ptr<StorageComputeResources> StorageComputeResources::create(
    Engine& engine, std::span<const KernelSpec> kernels,
    std::span<const ScratchSpec> scratchSpecs) noexcept {
    try {
        const auto slots = engine.frameLoop().framesInFlight();
        if (!slots || kernels.empty() || kernels.size() > 8U || scratchSpecs.size() > 8U) return {};
        std::uint64_t bindings = 0U, scratchBytes = 0U;
        for (const auto& kernel : kernels) {
            if (kernel.shader.empty() || !kernel.storageBindings || kernel.storageBindings > 16U
                || kernel.pushConstantBytes % 4U) return {};
            bindings += kernel.storageBindings;
        }
        if (bindings * slots > std::numeric_limits<std::uint32_t>::max()
            || kernels.size() * slots > std::numeric_limits<std::uint32_t>::max()) return {};
        for (const auto& spec : scratchSpecs) {
            if (!spec.bytes || !(spec.usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT)
                || spec.bytes > std::numeric_limits<std::uint64_t>::max() - scratchBytes) return {};
            scratchBytes += spec.bytes;
        }
        if (scratchBytes > std::numeric_limits<std::uint64_t>::max() / slots) return {};
        const auto identity = allocateIdentity();
        if (!identity) return {};
        auto candidate = std::shared_ptr<StorageComputeResources>(new StorageComputeResources);
        candidate->state_ = std::make_unique<State>();
        auto& state = *candidate->state_;
        state.engine = &engine;
        state.device = engine.context().device().logical();
        state.frameSlots = slots;
        state.scratchCount = static_cast<std::uint32_t>(scratchSpecs.size());
        state.scratchBytes = scratchBytes * slots;
        state.programs.resize(kernels.size());
        state.allocator = std::make_unique<vk::DescriptorAllocator>(engine.context(),
            static_cast<std::uint32_t>(kernels.size() * slots),
            std::vector<VkDescriptorPoolSize>{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                static_cast<std::uint32_t>(bindings * slots)}});
        for (std::size_t index = 0U; index < kernels.size(); ++index) {
            const auto& spec = kernels[index];
            auto& program = state.programs[index];
            vk::DescriptorSetLayoutBuilder builder;
            for (std::uint32_t binding = 0U; binding < spec.storageBindings; ++binding)
                builder.addBinding(binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_COMPUTE_BIT);
            program.layout = builder.build(state.device);
            vk::Pipeline::ComputeCreateInfo info{};
            info.computeShaderPath = std::string(spec.shader);
            info.pushConstantSize = spec.pushConstantBytes;
            info.pushConstantStages = VK_SHADER_STAGE_COMPUTE_BIT;
            info.setLayouts = {program.layout};
            program.pipeline = std::make_unique<vk::Pipeline>(engine.context(), info);
            program.sets.reserve(slots);
            for (std::uint32_t slot = 0U; slot < slots; ++slot)
                program.sets.push_back(state.allocator->allocate(program.layout));
        }
        state.slotNames.reserve(slots);
        state.scratch.reserve(static_cast<std::size_t>(slots) * scratchSpecs.size());
        for (std::uint32_t slot = 0U; slot < slots; ++slot) {
            state.slotNames.push_back("StorageCompute." + std::to_string(identity) + "." + std::to_string(slot));
            for (const auto& spec : scratchSpecs)
                state.scratch.push_back(std::make_unique<vk::Buffer>(engine.context(), spec.bytes,
                    spec.usage, vk::BufferLocation::DeviceLocal));
        }
        return candidate;
    } catch (...) { return {}; }
}

bool StorageComputeResources::matches(Engine& engine) const noexcept {
    return state_ && state_->engine == &engine
        && state_->device == engine.context().device().logical()
        && state_->frameSlots == engine.frameLoop().framesInFlight();
}
bool StorageComputeResources::retainCurrent(Engine& engine) {
    return matches(engine) && engine.frameLoop().frameActive()
        && engine.activeFrameIndex() < state_->frameSlots
        && engine.retainFramePayloadResources(shared_from_this(), state_->scratchBytes);
}
std::uint32_t StorageComputeResources::slotCount() const noexcept {
    return state_ ? state_->frameSlots : 0U;
}
VkDescriptorSet StorageComputeResources::descriptor(std::uint32_t kernel, std::uint32_t slot) const noexcept {
    return state_ && kernel < state_->programs.size() && slot < state_->frameSlots
        ? state_->programs[kernel].sets[slot] : VK_NULL_HANDLE;
}
const vk::Pipeline* StorageComputeResources::pipeline(std::uint32_t kernel) const noexcept {
    return state_ && kernel < state_->programs.size() ? state_->programs[kernel].pipeline.get() : nullptr;
}
vk::Buffer* StorageComputeResources::scratch(std::uint32_t slot, std::uint32_t index) const noexcept {
    return state_ && slot < state_->frameSlots && index < state_->scratchCount
        ? state_->scratch[static_cast<std::size_t>(slot) * state_->scratchCount + index].get() : nullptr;
}
const std::string& StorageComputeResources::slotName(std::uint32_t slot) const noexcept {
    return state_ && slot < state_->frameSlots ? state_->slotNames[slot] : emptyName;
}
} // namespace mgfx

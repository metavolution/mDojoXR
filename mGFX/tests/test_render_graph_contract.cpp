#include "vk/RenderGraph.h"

#include <cstdio>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

namespace mgfx::vk {
struct RenderGraphDependencyTestAccess {
    using State = std::tuple<VkImageLayout, VkPipelineStageFlags2, VkAccessFlags2, VkImageAspectFlags>;
    using Resource = std::tuple<std::string, ResourceType, VkImage, VkBuffer, VkDeviceSize,
                                VkDeviceSize, VkImageAspectFlags, State, State, std::uint64_t>;
    struct Snapshot {
        std::vector<Resource> resources;
        std::size_t mapSize, passCount;
        std::uint64_t epoch;
        unsigned phase;
        bool operator==(const Snapshot&) const = default;
    };
    static State state(const ResourceState& s) { return {s.layout, s.stageMask, s.accessMask, s.aspectMask}; }
    static Snapshot snapshot(const RenderGraph& graph) {
        Snapshot result{{}, graph.m_resourceMap.size(), graph.m_passCount,
                        graph.m_registrationEpoch, static_cast<unsigned>(graph.m_phase)};
        for (const auto& r : graph.m_resources)
            result.resources.emplace_back(r.name, r.type, r.image, r.buffer, r.bufferOffset,
                r.bufferSize, r.imageAspectMask, state(r.initialState), state(r.currentState),
                r.registrationEpoch);
        return result;
    }
};
}

namespace {

template <typename Handle>
Handle fakeHandle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<Handle>) {
        return reinterpret_cast<Handle>(value);
    } else {
        return static_cast<Handle>(value);
    }
}

template <typename Fn>
void requireThrows(Fn&& fn, const char* message) {
    try {
        fn();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

template <typename Fn>
void requireInvalidArgument(Fn&& fn, const char* message) {
    try {
        fn();
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error(message);
}

} // namespace

int main() try {
    using namespace mgfx::vk;

    // A consumer may inspect a producer's exact binding without registering a
    // new resource or resetting the producer's frame-entry synchronization.
    {
        RenderGraph bindings({.resources = 2, .passes = 1, .readsPerPass = 1,
                              .writesPerPass = 1, .nameBytes = 32});
        const VkBuffer buffer = fakeHandle<VkBuffer>(21);
        const VkBuffer other = fakeHandle<VkBuffer>(22);
        const ResourceState producer{VK_IMAGE_LAYOUT_UNDEFINED,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, 0};
        requireThrows([&] { (void)bindings.requireBufferBinding("Water", buffer, 64, 128); },
                      "buffer check registered a missing producer");
        const auto id = bindings.registerBuffer("Water", buffer, producer, 64, 128);
        const auto image = fakeHandle<VkImage>(23);
        const auto otherImage = fakeHandle<VkImage>(24);
        const ResourceState imageProducer{VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
            VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, VK_IMAGE_ASPECT_COLOR_BIT};
        requireThrows([&] { (void)bindings.requireImageBinding("Color", image, VK_IMAGE_ASPECT_COLOR_BIT); },
                      "image check registered a missing producer");
        const auto imageId = bindings.registerImage("Color", image,
            VK_IMAGE_ASPECT_COLOR_BIT, imageProducer);
        if (bindings.requireImageBinding("Color", image, VK_IMAGE_ASPECT_COLOR_BIT) != imageId) {
            throw std::runtime_error("image check changed producer identity");
        }
        requireInvalidArgument([&] { (void)bindings.requireImageBinding("Color", otherImage, VK_IMAGE_ASPECT_COLOR_BIT); },
                               "image check accepted another handle");
        requireInvalidArgument([&] { (void)bindings.requireImageBinding("Color", VK_NULL_HANDLE, VK_IMAGE_ASPECT_COLOR_BIT); },
                               "image check accepted a null handle");
        requireInvalidArgument([&] { (void)bindings.requireImageBinding("Color", image, 0); },
                               "image check accepted an empty aspect");
        requireInvalidArgument([&] { (void)bindings.requireImageBinding("Color", image, VK_IMAGE_ASPECT_DEPTH_BIT); },
                               "image check accepted another aspect");
        requireInvalidArgument([&] { (void)bindings.requireImageBinding("Water", image, VK_IMAGE_ASPECT_COLOR_BIT); },
                               "image check accepted a buffer binding");
        if (bindings.registerImage("Color", image, VK_IMAGE_ASPECT_COLOR_BIT, imageProducer) != imageId) {
            throw std::runtime_error("image check changed producer entry state");
        }
        if (bindings.requireBufferBinding("Water", buffer, 64, 128) != id) {
            throw std::runtime_error("buffer check changed producer identity");
        }
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", other, 64, 128); },
                               "buffer check accepted another handle");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", buffer, 65, 128); },
                               "buffer check accepted another offset");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", buffer, 64, 127); },
                               "buffer check accepted another range");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", VK_NULL_HANDLE, 64, 128); },
                               "buffer check accepted a null handle");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", buffer, 64, 0); },
                               "buffer check accepted an empty range");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", buffer, 64, VK_WHOLE_SIZE); },
                               "buffer check accepted an unbounded range");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Water", buffer, VK_WHOLE_SIZE - 1, 2); },
                               "buffer check accepted an overflowing range");
        requireInvalidArgument([&] { (void)bindings.requireBufferBinding("Color", buffer, 64, 128); },
                               "buffer check accepted an image binding");
        if (bindings.registerBuffer("Water", buffer, producer, 64, 128) != id) {
            throw std::runtime_error("buffer check changed the producer entry state");
        }
        bindings.addPass("WaterConsumer").readBuffer(id,
            VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT, VK_ACCESS_2_SHADER_STORAGE_READ_BIT).build();
        bindings.compile();
        if (bindings.requireBufferBinding("Water", buffer, 64, 128) != id) {
            throw std::runtime_error("compiled buffer binding changed identity");
        }
        bindings.reset();
        requireThrows([&] { (void)bindings.requireBufferBinding("Water", buffer, 64, 128); },
                      "buffer check accepted a stale epoch");
        requireThrows([&] { (void)bindings.requireImageBinding("Color", image, VK_IMAGE_ASPECT_COLOR_BIT); },
                      "image check accepted a stale epoch");
        if (bindings.registerBuffer("Water", other, producer, 64, 128) != id ||
            bindings.requireBufferBinding("Water", other, 64, 128) != id) {
            throw std::runtime_error("buffer check rejected a new-epoch producer");
        }
        if (bindings.registerImage("Color", otherImage, VK_IMAGE_ASPECT_COLOR_BIT, imageProducer) != imageId ||
            bindings.requireImageBinding("Color", otherImage, VK_IMAGE_ASPECT_COLOR_BIT) != imageId) {
            throw std::runtime_error("image check rejected a new-epoch producer");
        }
    }

    // Preflight shares registration's identity rules but must not publish a
    // binding, including when the name survives from an earlier epoch.
    {
        RenderGraph admission({.resources = 4, .passes = 1, .readsPerPass = 1,
                               .writesPerPass = 1, .nameBytes = 32});
        const VkImage first = fakeHandle<VkImage>(11);
        const VkImage second = fakeHandle<VkImage>(12);
        const VkBuffer buffer = fakeHandle<VkBuffer>(13);
        const ResourceState entry{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE,
                                  VK_ACCESS_2_NONE, VK_IMAGE_ASPECT_COLOR_BIT};
        if (admission.validateImageRegistration("Color", first, VK_IMAGE_ASPECT_COLOR_BIT, entry)
            != kInvalidResourceID) throw std::runtime_error("new preflight returned a resource ID");
        requireThrows([&] { (void)admission.getResourceId("Color"); },
                      "preflight registered a new name");
        const auto id = admission.registerImage("Color", first, VK_IMAGE_ASPECT_COLOR_BIT, entry);
        admission.registerBuffer("Buffer", buffer);
        if (admission.validateImageRegistration("Color", first, VK_IMAGE_ASPECT_COLOR_BIT, entry) != id ||
            admission.registerImage("Color", first, VK_IMAGE_ASPECT_COLOR_BIT, entry) != id)
            throw std::runtime_error("identical registration changed identity");

        const auto checkConflict = [&](const char* name, VkImage image, VkImageAspectFlags aspect,
                                       ResourceState state) {
            requireThrows([&] { (void)admission.validateImageRegistration(name, image, aspect, state); },
                          "preflight accepted a conflicting binding");
            requireThrows([&] { (void)admission.registerImage(name, image, aspect, state); },
                          "registration accepted a conflicting binding");
        };
        checkConflict("Buffer", first, VK_IMAGE_ASPECT_COLOR_BIT, entry);
        checkConflict("Color", second, VK_IMAGE_ASPECT_COLOR_BIT, entry);
        checkConflict("Color", first, VK_IMAGE_ASPECT_DEPTH_BIT,
                      {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_ASPECT_DEPTH_BIT});
        checkConflict("Color", first, VK_IMAGE_ASPECT_COLOR_BIT,
                      {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_NONE, 0, VK_IMAGE_ASPECT_COLOR_BIT});
        if (admission.registerImage("Color", first, VK_IMAGE_ASPECT_COLOR_BIT, entry) != id)
            throw std::runtime_error("rejected preflight changed the original binding");

        admission.reset();
        if (admission.validateImageRegistration("Color", second, VK_IMAGE_ASPECT_COLOR_BIT, entry) != id)
            throw std::runtime_error("preflight lost the previous epoch's vocabulary ID");
        requireThrows([&] { admission.addPass("Unbound").read(id, VK_IMAGE_LAYOUT_GENERAL,
                              VK_PIPELINE_STAGE_2_NONE, 0).build(); },
                      "preflight rebound a previous epoch's resource");
        if (admission.registerImage("Color", second, VK_IMAGE_ASPECT_COLOR_BIT, entry) != id)
            throw std::runtime_error("previous epoch rebind changed the resource ID");
    }

    // Buffer admission shares the registration rules and never changes an
    // existing producer or publishes a name, including across graph epochs.
    {
        RenderGraph admission({.resources = 5, .passes = 1, .readsPerPass = 1,
                               .writesPerPass = 1, .nameBytes = 32});
        const auto buffer = fakeHandle<VkBuffer>(100);
        const auto other = fakeHandle<VkBuffer>(101);
        const auto image = fakeHandle<VkImage>(102);
        const ResourceState entry{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, 0};
        const ResourceState different{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                      VK_ACCESS_2_TRANSFER_WRITE_BIT, 0};
        const auto beforeNew = RenderGraphDependencyTestAccess::snapshot(admission);
        if (admission.validateBufferRegistration("First", buffer, entry, 64, 128) != kInvalidResourceID ||
            RenderGraphDependencyTestAccess::snapshot(admission) != beforeNew)
            throw std::runtime_error("new buffer query published a binding");
        const auto id = admission.registerBuffer("First", buffer, entry, 64, 128);
        admission.registerImage("Image", image);
        const auto baseline = RenderGraphDependencyTestAccess::snapshot(admission);
        if (admission.validateBufferRegistration("First", buffer, entry, 64, 128) != id ||
            admission.validateBufferRegistration("Adjacent", buffer, entry, 192, 16) != kInvalidResourceID ||
            RenderGraphDependencyTestAccess::snapshot(admission) != baseline)
            throw std::runtime_error("buffer query changed producer or rejected a disjoint slice");
        const auto conflict = [&](std::string_view name, VkBuffer handle, ResourceState state,
                                  VkDeviceSize offset, VkDeviceSize size) {
            requireThrows([&] { (void)admission.validateBufferRegistration(name, handle, state, offset, size); },
                          "buffer query accepted a conflict");
            if (RenderGraphDependencyTestAccess::snapshot(admission) != baseline)
                throw std::runtime_error("rejected buffer query changed graph state");
            requireThrows([&] { (void)admission.registerBuffer(name, handle, state, offset, size); },
                          "buffer registration accepted a conflict");
            if (RenderGraphDependencyTestAccess::snapshot(admission) != baseline)
                throw std::runtime_error("rejected buffer registration changed graph state");
        };
        conflict("", buffer, entry, 0, 1);
        conflict("Null", VK_NULL_HANDLE, entry, 0, 1);
        conflict("Empty", buffer, entry, 0, 0);
        conflict("Image", other, entry, 0, 1);
        conflict("First", other, entry, 64, 128);
        conflict("First", buffer, entry, 65, 128);
        conflict("First", buffer, entry, 64, 127);
        conflict("First", buffer, different, 64, 128);
        conflict("Overlap", buffer, entry, 191, 2);
        conflict("Whole", buffer, entry, 0, VK_WHOLE_SIZE);
        conflict("BadLayout", other, {VK_IMAGE_LAYOUT_GENERAL, 0, 0, 0}, 0, 1);
        conflict("BadAspect", other, {VK_IMAGE_LAYOUT_UNDEFINED, 0, 0, VK_IMAGE_ASPECT_COLOR_BIT}, 0, 1);
        if (admission.registerBuffer("First", buffer, entry, 64, 128) != id ||
            admission.registerBuffer("Adjacent", buffer, entry, 192, 16) == id)
            throw std::runtime_error("buffer registration disagreed with accepted query");
        // Preserve registration's saturating range behavior for overflow.
        if (admission.validateBufferRegistration("Far", buffer, entry, VK_WHOLE_SIZE - 1, 2) != kInvalidResourceID ||
            admission.registerBuffer("Far", buffer, entry, VK_WHOLE_SIZE - 1, 2) == kInvalidResourceID)
            throw std::runtime_error("buffer query disagreed on a saturating range");
        admission.reset();
        const auto stale = RenderGraphDependencyTestAccess::snapshot(admission);
        if (admission.validateBufferRegistration("First", other, different, 5, 8) != id ||
            RenderGraphDependencyTestAccess::snapshot(admission) != stale)
            throw std::runtime_error("stale buffer query published a replacement");
        requireThrows([&] { (void)admission.requireBufferBinding("First", other, 5, 8); },
                      "stale buffer query activated the replacement");
        requireThrows([&] { (void)admission.validateBufferRegistration("Image", other); },
                      "stale image name admitted as a buffer");
        if (admission.registerBuffer("First", other, different, 5, 8) != id)
            throw std::runtime_error("stale buffer registration changed vocabulary ID");
    }
    {
        RenderGraph dynamic;
        const auto buffer = fakeHandle<VkBuffer>(103);
        const ResourceState entry{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                                  VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT, 0};
        const ResourceState different{VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_TRANSFER_BIT,
                                      VK_ACCESS_2_TRANSFER_READ_BIT, 0};
        const auto id = dynamic.registerBuffer("Dynamic", buffer, entry, 8, 16);
        const auto before = RenderGraphDependencyTestAccess::snapshot(dynamic);
        if (dynamic.validateBufferRegistration("Dynamic", buffer, different, 8, 16) != id ||
            RenderGraphDependencyTestAccess::snapshot(dynamic) != before ||
            dynamic.registerBuffer("Dynamic", buffer, different, 8, 16) != id ||
            RenderGraphDependencyTestAccess::snapshot(dynamic) != before)
            throw std::runtime_error("dynamic query or registration changed producer state");
    }
    {
        RenderGraph limited({.resources = 1, .passes = 1, .readsPerPass = 1,
                             .writesPerPass = 1, .nameBytes = 4});
        const auto buffer = fakeHandle<VkBuffer>(104);
        limited.registerBuffer("Used", buffer);
        const auto before = RenderGraphDependencyTestAccess::snapshot(limited);
        if (limited.validateBufferRegistration("LongerThanCapacity", fakeHandle<VkBuffer>(105)) != kInvalidResourceID ||
            RenderGraphDependencyTestAccess::snapshot(limited) != before)
            throw std::runtime_error("buffer query reserved graph capacity");
        requireThrows([&] { (void)limited.registerBuffer("LongerThanCapacity", fakeHandle<VkBuffer>(105)); },
                      "buffer registration ignored capacity");
    }

    // Endpoints share boundaries but retain execution order across eyes.
    RenderGraph timed({.resources = 1, .passes = 4, .readsPerPass = 1,
                       .writesPerPass = 1, .imageExitsPerPass = 0, .nameBytes = 32,
                       .callbackBytesPerPass = 32});
    timed.addPass("LeftScene").build();
    timed.markStageBoundary(bloomBoundary(0, false));
    timed.addPass("LeftBloom").build();
    timed.markStageBoundary(bloomBoundary(0, true));
    timed.addPass("RightScene").build();
    timed.markStageBoundary(bloomBoundary(1, false));
    timed.addPass("RightBloom").build();
    timed.markStageBoundary(bloomBoundary(1, true));
    timed.markStageBoundary(static_cast<std::uint32_t>(GpuStageMarker::SceneAndViewPostEnd));
    struct Observed { std::array<std::uint32_t, 5> ids{}; std::size_t count = 0; } observed;
    const auto callback = [](void* context, VkCommandBuffer, std::uint32_t id) noexcept {
        auto& out = *static_cast<Observed*>(context);
        if (out.count < out.ids.size()) out.ids[out.count++] = id;
    };
    timed.compile();
    timed.execute(VK_NULL_HANDLE, callback, &observed);
    if (observed.count != 5 || observed.ids != std::array<std::uint32_t, 5>{4, 5, 6, 1, 7})
        throw std::runtime_error("optional/shared timing boundaries lost or reordered");
    timed.reset();
    observed = {};
    timed.compile();
    timed.execute(VK_NULL_HANDLE, callback, &observed);
    if (observed.count != 0) throw std::runtime_error("stale optional timing boundaries survived reset");

    // Explicit fixture demand after construction-owned graph admission.
    RenderGraph graph({.resources = 2, .passes = 2, .readsPerPass = 2,
                       .writesPerPass = 1, .imageExitsPerPass = 0, .nameBytes = 32,
                       .callbackBytesPerPass = 32});
    const VkImage imageA = fakeHandle<VkImage>(1);
    const VkBuffer bufferA = fakeHandle<VkBuffer>(2);
    requireThrows(
        [&] { graph.registerImage("NullImage", VK_NULL_HANDLE); },
        "graph accepted a null Vulkan image");
    requireThrows(
        [&] { graph.registerBuffer("NullBuffer", VK_NULL_HANDLE); },
        "graph accepted a null Vulkan buffer");

    const ResourceID color = graph.registerImage(
        "Color", imageA, VK_IMAGE_ASPECT_COLOR_BIT,
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE,
         VK_ACCESS_2_NONE, VK_IMAGE_ASPECT_COLOR_BIT});
    const ResourceID colorAgain = graph.registerImage(
        "Color", imageA, VK_IMAGE_ASPECT_COLOR_BIT,
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE,
         VK_ACCESS_2_NONE, VK_IMAGE_ASPECT_COLOR_BIT});
    if (color != colorAgain || graph.getResourceId("Color") != color) {
        throw std::runtime_error("stable resource identity changed across image rebind");
    }

    requireThrows(
        [&] {
            graph.registerImage(
                "Color", imageA, VK_IMAGE_ASPECT_COLOR_BIT,
                {VK_IMAGE_LAYOUT_GENERAL, VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT,
                 VK_ACCESS_2_SHADER_READ_BIT, VK_IMAGE_ASPECT_COLOR_BIT});
        },
        "duplicate image registration accepted a conflicting frame-entry state");

    const ResourceID geometry = graph.registerBuffer("Geometry", bufferA);
    if (geometry == color) {
        throw std::runtime_error("distinct graph resources aliased one ResourceID");
    }

    requireThrows(
        [&] { graph.registerBuffer("Color", bufferA); },
        "image resource name was silently rebound as a buffer");
    requireThrows(
        [&] {
            graph.registerBuffer(
                "BadBuffer", bufferA,
                {VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                 VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                 VK_IMAGE_ASPECT_COLOR_BIT});
        },
        "buffer registration accepted image-only state");
    requireThrows(
        [&] {
            graph.addPass("WrongKind")
                .readBuffer(color, VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT,
                            VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT)
                .build();
        },
        "image ResourceID was accepted by buffer access API");

    graph.reset();
    requireThrows(
        [&] {
            graph.addPass("StaleBinding")
                .read(color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                      VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                      VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
                .build();
        },
        "resource binding from a previous graph epoch remained usable");
    if (graph.registerImage(
            "Color", imageA, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE,
             VK_ACCESS_2_NONE, VK_IMAGE_ASPECT_COLOR_BIT}) != color) {
        throw std::runtime_error("stable ResourceID changed across graph epochs");
    }
    graph.addPass("LayoutOnlyRead")
        .read(color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE)
        .read(color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE)
        .build();
    graph.compile();
    requireThrows(
        [&] { graph.addPass("LateDeclaration"); },
        "graph accepted a new pass after compilation");
    requireThrows(
        [&] { graph.registerBuffer("LateBuffer", bufferA); },
        "graph accepted a resource after compilation");

    graph.reset();
    requireThrows(
        [&] { graph.execute(VK_NULL_HANDLE); },
        "graph executed without a compile publication boundary");
    auto staleBuilder = graph.addPass("StaleBuilder");
    graph.reset();
    requireThrows(
        [&] { staleBuilder.execute([](VkCommandBuffer) {}); },
        "pass builder from a previous graph epoch remained mutable");

    graph.registerImage(
        "Color", imageA, VK_IMAGE_ASPECT_COLOR_BIT,
        {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE,
         VK_ACCESS_2_NONE, VK_IMAGE_ASPECT_COLOR_BIT});
    graph.addPass("ConflictingLayout")
        .read(color, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
              VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
              VK_ACCESS_2_SHADER_SAMPLED_READ_BIT)
        .write(color, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT)
        .build();
    requireThrows([&] { graph.compile(); },
                  "one pass accepted conflicting layouts for one image");
    requireThrows(
        [&] { graph.addPass("AfterFailedCompile"); },
        "failed graph compilation did not require a reset");
    graph.reset();
    if (graph.registerImage(
            "Color", imageA, VK_IMAGE_ASPECT_COLOR_BIT,
            {VK_IMAGE_LAYOUT_UNDEFINED, VK_PIPELINE_STAGE_2_NONE,
             VK_ACCESS_2_NONE, VK_IMAGE_ASPECT_COLOR_BIT}) != color) {
        throw std::runtime_error("reset after failed compile lost stable resource identity");
    }

    std::puts("RenderGraph resource and synchronization contract passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}

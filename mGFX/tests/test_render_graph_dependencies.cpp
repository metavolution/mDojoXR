#include "vk/RenderGraph.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>

namespace {
unsigned recordedBarrierCalls = 0;
}
// Exercise execute admission without a Vulkan device. Unexpected recording is
// observable and cannot reach the native loader through a synthetic handle.
extern "C" VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(
    VkCommandBuffer, const VkDependencyInfo*) {
    ++recordedBarrierCalls;
}

namespace mgfx::vk {
// Read-only access to real compile output; no GPU resources are constructed.
struct RenderGraphDependencyTestAccess {
    static const auto& buffers(const RenderGraph& graph, std::size_t pass) {
        return graph.m_barriersBeforePass.at(pass).bufferBarriers;
    }
    static const auto& images(const RenderGraph& graph, std::size_t pass) {
        return graph.m_barriersBeforePass.at(pass).imageBarriers;
    }
};
} // namespace mgfx::vk

namespace {
using namespace mgfx::vk;
using Access = RenderGraphDependencyTestAccess;
constexpr auto compute = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
constexpr auto fragment = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
constexpr auto indirect = VK_PIPELINE_STAGE_2_DRAW_INDIRECT_BIT;
constexpr auto vertex = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
constexpr auto transfer = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
constexpr auto shaderRead = VK_ACCESS_2_SHADER_READ_BIT;
constexpr auto shaderWrite = VK_ACCESS_2_SHADER_WRITE_BIT;
constexpr auto general = VK_IMAGE_LAYOUT_GENERAL;
constexpr auto sampled = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template<class F> void rejects(F&& action) {
    bool rejected = false;
    try { action(); } catch (const std::runtime_error&) { rejected = true; }
    require(rejected, "invalid graph declaration was accepted");
}

VkBuffer buffer(std::uintptr_t value = 1) { return reinterpret_cast<VkBuffer>(value); }
VkImage image(std::uintptr_t value = 2) { return reinterpret_cast<VkImage>(value); }

void retainedCompositeAttachments() {
    RenderGraph graph;
    constexpr auto colorStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr auto depthStages = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
        VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
    constexpr auto colorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    constexpr auto colorLoad = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | colorWrite;
    constexpr auto depthWrite = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    constexpr auto depthLoad = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | depthWrite;
    constexpr auto colorLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    constexpr auto depthLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
    const auto color = graph.registerImage("raster color", image(31), VK_IMAGE_ASPECT_COLOR_BIT);
    const auto depth = graph.registerImage("raster depth", image(32), VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto hzbDepth = graph.registerImage("HZB depth", image(33), VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto resolved = graph.registerImage("resolved color", image(34), VK_IMAGE_ASPECT_COLOR_BIT);
    graph.addPass("early")
        .write(color, colorLayout, colorStage, colorWrite, VK_IMAGE_ASPECT_COLOR_BIT)
        .write(depth, depthLayout, depthStages, depthLoad, VK_IMAGE_ASPECT_DEPTH_BIT)
        .write(hzbDepth, depthLayout, depthStages, depthWrite, VK_IMAGE_ASPECT_DEPTH_BIT);
    graph.addPass("HZB").read(hzbDepth, sampled, compute, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                              VK_IMAGE_ASPECT_DEPTH_BIT);
    graph.addPass("late")
        .write(color, colorLayout, colorStage, colorLoad, VK_IMAGE_ASPECT_COLOR_BIT)
        .write(depth, depthLayout, depthStages, depthLoad, VK_IMAGE_ASPECT_DEPTH_BIT);
    graph.addPass("translucent")
        .read(depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, depthStages,
              VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)
        .write(color, colorLayout, colorStage, colorLoad, VK_IMAGE_ASPECT_COLOR_BIT)
        .write(resolved, colorLayout, colorStage, colorWrite, VK_IMAGE_ASPECT_COLOR_BIT);
    graph.compile();
    const auto& hzbBarriers = Access::images(graph, 1);
    require(hzbBarriers.size() == 1 && hzbBarriers[0].image == image(33) &&
            (hzbBarriers[0].srcAccessMask & depthWrite) &&
            (hzbBarriers[0].dstAccessMask & VK_ACCESS_2_SHADER_SAMPLED_READ_BIT),
            "HZB input is not ordered after the depth resolve");
    const auto& lateBarriers = Access::images(graph, 2);
    require(lateBarriers.size() == 2, "retained attachments need one barrier each");
    for (const auto& barrier : lateBarriers) {
        if (barrier.image == image(31)) {
            require((barrier.srcAccessMask & colorWrite) &&
                    (barrier.dstAccessMask & colorLoad) == colorLoad,
                    "late color LOAD does not observe early writes");
        } else if (barrier.image == image(32)) {
            require((barrier.srcAccessMask & depthWrite) &&
                    (barrier.dstAccessMask & depthLoad) == depthLoad,
                    "late depth LOAD does not observe early writes");
        } else {
            require(false, "late pass transitioned an unrelated image");
        }
    }
    const auto& translucentBarriers = Access::images(graph, 3);
    const auto colorBarrier = std::find_if(translucentBarriers.begin(), translucentBarriers.end(),
        [](const auto& b) { return b.image == image(31); });
    require(colorBarrier != translucentBarriers.end() &&
            (colorBarrier->srcAccessMask & colorWrite) &&
            (colorBarrier->dstAccessMask & colorLoad) == colorLoad,
            "translucent color LOAD does not observe late writes");
    const auto depthBarrier = std::find_if(translucentBarriers.begin(), translucentBarriers.end(),
        [](const auto& b) { return b.image == image(32); });
    require(depthBarrier != translucentBarriers.end() &&
            (depthBarrier->srcAccessMask & depthWrite) &&
            (depthBarrier->dstAccessMask & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT) &&
            depthBarrier->newLayout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL,
            "translucent depth test does not observe late writes");
}

void bufferFanout() {
    constexpr std::array<VkPipelineStageFlags2, 3> stages{compute, indirect, vertex};
    constexpr std::array<VkAccessFlags2, 3> accesses{
        shaderRead, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT};
    std::array<int, 3> order{0, 1, 2};
    do {
        RenderGraph graph;
        const auto id = graph.registerBuffer("field", buffer(), {}, 128, 256);
        graph.addPass("writer").writeBuffer(id, compute, shaderWrite);
        for (int index : order)
            graph.addPass("reader").readBuffer(id, stages[index], accesses[index]);
        graph.addPass("replacement").writeBuffer(id, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
        graph.compile();
        require(Access::buffers(graph, 0).empty(), "first-use buffer write needs no barrier");
        for (std::size_t i = 0; i < order.size(); ++i) {
            const auto& barriers = Access::buffers(graph, i + 1);
            require(barriers.size() == 1, "writer visibility missing for a later buffer reader");
            const auto& b = barriers.front();
            require((b.srcStageMask & compute) && (b.srcAccessMask & shaderWrite),
                    "buffer reader lost the original writer");
            require((b.dstStageMask & stages[order[i]]) && (b.dstAccessMask & accesses[order[i]]),
                    "buffer reader destination scope missing");
            require(b.buffer == buffer() && b.offset == 128 && b.size == 256,
                    "barrier does not match the registered buffer range");
        }
        const auto& replacement = Access::buffers(graph, 4).at(0);
        const auto readers = compute | indirect | vertex;
        require((replacement.srcStageMask & readers) == readers,
                "replacement write must wait for every reader");
    } while (std::next_permutation(order.begin(), order.end()));
}

void sameStageDifferentAccess() {
    RenderGraph graph;
    const auto id = graph.registerBuffer("field", buffer(),
        {.stageMask = transfer, .accessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT});
    graph.addPass("first").readBuffer(id, compute, shaderRead);
    graph.addPass("second").readBuffer(id, compute, VK_ACCESS_2_UNIFORM_READ_BIT);
    graph.compile();
    const auto& b = Access::buffers(graph, 1);
    require(b.size() == 1 && (b[0].srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT)
            && (b[0].dstAccessMask & VK_ACCESS_2_UNIFORM_READ_BIT),
            "new access at the same stage lost imported writer visibility");
}

void crossSlotDerivedBufferReuse() {
    RenderGraph graph;
    constexpr auto priorStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    constexpr auto priorAccess = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
    constexpr auto clear = VK_PIPELINE_STAGE_2_CLEAR_BIT;
    constexpr auto transferWrite = VK_ACCESS_2_TRANSFER_WRITE_BIT;
    const auto command = graph.registerBuffer("derived command", buffer(11),
        {.stageMask = priorStage, .accessMask = priorAccess}, 16, 16);
    const auto vertices = graph.registerBuffer("derived vertices", buffer(12),
        {.stageMask = priorStage, .accessMask = priorAccess}, 64, 256);
    graph.addPass("reset command").writeBuffer(command, clear, transferWrite);
    graph.addPass("extract")
        .writeBuffer(command, compute, shaderRead | shaderWrite)
        .writeBuffer(vertices, compute, shaderWrite);
    graph.addPass("draw")
        .readBuffer(command, indirect, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    graph.compile();

    const auto& reset = Access::buffers(graph, 0);
    require(reset.size() == 1 && reset[0].buffer == buffer(11) &&
            reset[0].offset == 16 && reset[0].size == 16,
            "indirect reset barrier did not cover its exact command range");
    require((reset[0].srcStageMask & priorStage) &&
            (reset[0].srcAccessMask & priorAccess) == priorAccess &&
            (reset[0].dstStageMask & clear) && (reset[0].dstAccessMask & transferWrite),
            "cross-slot command reader was not ordered before clear-stage reset");

    const auto& extract = Access::buffers(graph, 1);
    require(extract.size() == 2, "extract lost command or vertex dependency");
    const auto cmd = std::find_if(extract.begin(), extract.end(),
        [](const auto& barrier) { return barrier.buffer == buffer(11); });
    const auto verts = std::find_if(extract.begin(), extract.end(),
        [](const auto& barrier) { return barrier.buffer == buffer(12); });
    require(cmd != extract.end() && cmd->offset == 16 && cmd->size == 16 &&
            (cmd->srcStageMask & clear) && (cmd->srcAccessMask & transferWrite) &&
            (cmd->dstStageMask & compute) &&
            (cmd->dstAccessMask & (shaderRead | shaderWrite)) == (shaderRead | shaderWrite),
            "command reset was not made visible to extraction");
    require(verts != extract.end() && verts->offset == 64 && verts->size == 256 &&
            (verts->srcStageMask & priorStage) && (verts->srcAccessMask & VK_ACCESS_2_MEMORY_READ_BIT) &&
            (verts->dstStageMask & compute) && (verts->dstAccessMask & shaderWrite),
            "cross-slot vertex copy reader was not ordered before replacement");

    const auto& draw = Access::buffers(graph, 2);
    require(draw.size() == 1 && draw[0].buffer == buffer(11) &&
            draw[0].offset == 16 && draw[0].size == 16 &&
            (draw[0].srcStageMask & compute) && (draw[0].srcAccessMask & shaderWrite) &&
            (draw[0].dstStageMask & indirect) &&
            (draw[0].dstAccessMask & VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT),
            "extracted command count was not made visible to indirect draw");
    // The production ready callback additionally publishes the reset's other
    // command fields; this compiled-graph check covers the declared edges.
}

void imageFanout() {
    RenderGraph graph;
    const auto id = graph.registerImage("field", image(), VK_IMAGE_ASPECT_COLOR_BIT,
        {.layout = general});
    graph.addPass("writer").write(id, general, compute, shaderWrite);
    graph.addPass("fragment").read(id, general, fragment, shaderRead);
    graph.addPass("compute").read(id, general, compute, shaderRead);
    graph.addPass("replacement").write(id, general, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    graph.compile();
    for (std::size_t i : {1U, 2U}) {
        const auto& bs = Access::images(graph, i);
        require(bs.size() == 1 && (bs[0].srcAccessMask & shaderWrite),
                "writer visibility missing for an image reader");
        require(bs[0].image == image() && bs[0].oldLayout == general && bs[0].newLayout == general,
                "same-layout image reader must not repeat a layout transition");
    }
    require((Access::images(graph, 3).at(0).srcStageMask & (compute | fragment)) == (compute | fragment),
            "image replacement must wait for both readers");
}

void imageTransitionFanout() {
    // A layout transition is itself an operation which later readers must follow,
    // even when there is no graph-declared shader writer.
    for (const auto initialLayout : {VK_IMAGE_LAYOUT_UNDEFINED, sampled}) {
        RenderGraph graph;
        const auto id = graph.registerImage("field", image(), VK_IMAGE_ASPECT_COLOR_BIT,
            {.layout = initialLayout, .stageMask = fragment, .accessMask = shaderRead});
        graph.addPass("transition").read(id, general, compute, shaderRead);
        graph.addPass("later reader").read(id, general, fragment, shaderRead);
        graph.compile();
        const auto& first = Access::images(graph, 0).at(0);
        require(first.oldLayout == initialLayout && first.newLayout == general,
                "image layout transition changed");
        const auto& later = Access::images(graph, 1);
        require(later.size() == 1 && (later[0].srcStageMask & compute)
                && (later[0].dstStageMask & fragment), "later reader can overtake image transition");
        require(later[0].oldLayout == general && later[0].newLayout == general,
                "later reader repeated an already completed transition");
    }
}

void readerAccumulation() {
    RenderGraph graph;
    const auto id = graph.registerBuffer("read only", buffer(), {}, 0, 32);
    const auto other = graph.registerBuffer("disjoint", buffer(), {}, 32, 32);
    graph.addPass("first").readBuffer(id, compute, shaderRead);
    graph.addPass("second").readBuffer(id, indirect, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT)
                           .readBuffer(other, vertex, VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT);
    graph.addPass("write").writeBuffer(id, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    graph.compile();
    require(Access::buffers(graph, 0).empty() && Access::buffers(graph, 1).empty(),
            "read-only histories acquired unnecessary barriers");
    const auto& bs = Access::buffers(graph, 2);
    require(bs.size() == 1 && bs[0].offset == 0 && bs[0].size == 32,
            "independent range acquired a foreign dependency");
    require((bs[0].srcStageMask & (compute | indirect)) == (compute | indirect),
            "write must wait for accumulated read-only stages");
}

void imageReadersAndCallbackTransition() {
    RenderGraph graph;
    const auto id = graph.registerImage("field", image(), VK_IMAGE_ASPECT_COLOR_BIT,
        {.layout = general});
    graph.addPass("compute").read(id, general, compute, shaderRead);
    graph.addPass("fragment").read(id, general, fragment, shaderRead);
    graph.compile();
    require(Access::images(graph, 0).empty() && Access::images(graph, 1).empty(),
            "same-layout read-only image acquired unnecessary barriers");

    graph.reset();
    graph.registerImage("field", image(), VK_IMAGE_ASPECT_COLOR_BIT, {.layout = general});
    graph.addPass("internal transition").read(id, general, compute, shaderRead)
        .publishImage(id, sampled, fragment, shaderRead);
    graph.addPass("reader").read(id, sampled, compute, shaderRead);
    graph.compile();
    require(Access::images(graph, 0).empty(), "callback transition leaked into entry barrier");
    const auto& bs = Access::images(graph, 1);
    require(bs.size() == 1 && (bs[0].srcStageMask & fragment),
            "callback-owned layout transition lost its execution dependency");
    require(bs[0].oldLayout == sampled && bs[0].newLayout == sampled
            && !(bs[0].srcAccessMask & shaderWrite), "callback final state was not preserved");
}

void mergedReadWriteAndReplacement() {
    RenderGraph graph;
    const auto id = graph.registerBuffer("field", buffer());
    graph.addPass("read/write").readBuffer(id, compute, shaderRead).writeBuffer(id, compute, shaderWrite);
    graph.addPass("replace").writeBuffer(id, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    graph.addPass("read").readBuffer(id, indirect, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    graph.compile();
    require(Access::buffers(graph, 0).empty(), "merged first use needs no predecessor");
    const auto& waw = Access::buffers(graph, 1).at(0);
    require((waw.srcAccessMask & (shaderRead | shaderWrite)) == (shaderRead | shaderWrite),
            "merged read/write declaration lost access scopes");
    const auto& raw = Access::buffers(graph, 2).at(0);
    require((raw.srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT) && !(raw.srcAccessMask & shaderWrite),
            "replacement did not supersede previous writer history");
}

void publishedFinalStates() {
    RenderGraph graph;
    const auto id = graph.registerImage("field", image());
    graph.addPass("mips").write(id, general, compute, shaderWrite)
        .publishImage(id, sampled, fragment, shaderRead);
    graph.addPass("read").read(id, sampled, compute, shaderRead);
    graph.compile();
    const auto& bs = Access::images(graph, 1);
    require(bs.size() == 1 && (bs[0].srcAccessMask & shaderWrite),
            "published reader state discarded the callback writer");
    require(bs[0].oldLayout == sampled && bs[0].newLayout == sampled,
            "published final layout was not honored");

    graph.reset();
    graph.registerImage("field", image());
    graph.addPass("internal writer").write(id, general, compute, shaderWrite)
        .publishImage(id, general, transfer, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    graph.addPass("read").read(id, general, fragment, shaderRead);
    graph.compile();
    const auto& b = Access::images(graph, 1).at(0);
    require((b.srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT) && !(b.srcAccessMask & shaderWrite),
            "published writer did not replace the entry writer");
}

void repeatedCompilation() {
    RenderGraph graph;
    const auto imported = graph.registerBuffer("imported", buffer(),
        {.stageMask = transfer, .accessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT});
    const auto im = graph.registerImage("image", image());
    graph.addPass("entry").readBuffer(imported, indirect, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT)
        .write(im, general, compute, shaderWrite)
        .publishImage(im, sampled, fragment, shaderRead);
    graph.addPass("sample").read(im, sampled, compute, shaderRead);
    for (int attempt = 0; attempt < 3; ++attempt) {
        graph.compile();
        const auto& b = Access::buffers(graph, 0);
        require(b.size() == 1 && b[0].srcStageMask == transfer
                && b[0].srcAccessMask == VK_ACCESS_2_TRANSFER_WRITE_BIT,
                "recompile lost or contaminated the imported writer");
        const auto& entry = Access::images(graph, 0);
        require(entry.size() == 1 && entry[0].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED
                && entry[0].srcAccessMask == VK_ACCESS_2_NONE,
                "recompile consumed a previous compile's final image state");
        const auto& sample = Access::images(graph, 1);
        require(sample.size() == 1 && sample[0].oldLayout == sampled
                && (sample[0].srcAccessMask & shaderWrite),
                "recompile changed callback publication ordering");
    }
}

void executionAdmission() {
    RenderGraph graph;
    rejects([&] { graph.execute(VK_NULL_HANDLE); });
    graph.compile();
    graph.execute(VK_NULL_HANDLE); // An explicitly compiled empty graph is legal.

    unsigned callbacks = 0;
    graph.addPass("callback").execute([&](VkCommandBuffer) { ++callbacks; });
    rejects([&] { graph.execute(VK_NULL_HANDLE); });
    require(callbacks == 0, "uncompiled pass callback ran");
    graph.compile();
    graph.execute(VK_NULL_HANDLE);
    require(callbacks == 1, "compiled callback did not run exactly once");
    graph.reset();
    rejects([&] { graph.execute(VK_NULL_HANDLE); });
    require(callbacks == 1, "reset graph replayed an old callback");
}

void declarationInvalidation() {
    // Keep each builder within stable pass storage. Every public declaration
    // edge must invalidate compiled output, including the name-based wrappers.
    using Mutate = void (*)(RenderGraph&, RenderGraph::PassBuilder&, ResourceID, ResourceID);
    const std::array<Mutate, 10> mutations{
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID im, ResourceID) { p.read(im, general, compute, shaderRead); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID im, ResourceID) { p.write(im, general, compute, shaderWrite); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID b) { p.readBuffer(b, compute, shaderRead); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID b) { p.writeBuffer(b, compute, shaderWrite); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID im, ResourceID) { p.publishImage(im, sampled, fragment, shaderRead); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID) { p.read("image", general, compute, shaderRead); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID) { p.write("image", general, compute, shaderWrite); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID) { p.readBuffer("buffer", compute, shaderRead); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID) { p.writeBuffer("buffer", compute, shaderWrite); },
        +[](RenderGraph&, RenderGraph::PassBuilder& p, ResourceID, ResourceID) { p.execute([](VkCommandBuffer) {}); },
    };
    for (const auto mutate : mutations) {
        RenderGraph graph;
        const auto im = graph.registerImage("image", image(), VK_IMAGE_ASPECT_COLOR_BIT,
            {.layout = general});
        const auto b = graph.registerBuffer("buffer", buffer());
        auto pass = graph.addPass("declaration");
        pass.read(im, general, compute, shaderRead);
        graph.compile();
        const unsigned before = recordedBarrierCalls;
        mutate(graph, pass, im, b);
        rejects([&] { graph.execute(VK_NULL_HANDLE); });
        require(recordedBarrierCalls == before, "dirty graph recorded native commands");
        graph.compile();
        graph.execute(VK_NULL_HANDLE);
    }
}

void registrationInvalidation() {
    RenderGraph graph;
    graph.compile();
    const unsigned before = recordedBarrierCalls;
    const auto b = graph.registerBuffer("buffer", buffer(),
        {.stageMask = transfer, .accessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT});
    rejects([&] { graph.execute(VK_NULL_HANDLE); });
    graph.compile();
    require(graph.registerBuffer("buffer", buffer()) == b,
            "same-epoch registration changed identity");
    graph.execute(VK_NULL_HANDLE); // Identical physical registration is a no-op.

    const auto im = graph.registerImage("image", image());
    rejects([&] { graph.execute(VK_NULL_HANDLE); });
    graph.compile();
    require(graph.registerImage("image", image()) == im,
            "same-epoch image registration changed identity");
    rejects([&] { graph.registerBuffer("alias", buffer()); });
    rejects([&] { graph.registerImage("alias", image()); });
    graph.execute(VK_NULL_HANDLE); // Rejected registrations changed no declarations.
    require(recordedBarrierCalls == before, "empty graph recorded barriers");

    graph.addPass("read imported").readBuffer(b, compute, shaderRead);
    graph.compile();
    require((Access::buffers(graph, 0).at(0).srcAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT),
            "same-epoch registration overwrote the original starting state");
}

void failedCompilationAdmission() {
    RenderGraph graph;
    const auto im = graph.registerImage("image", image());
    unsigned callbacks = 0;
    graph.addPass("valid prefix").write(im, general, compute, shaderWrite)
        .execute([&](VkCommandBuffer) { ++callbacks; });
    graph.compile();
    graph.addPass("invalid tail").read(im, sampled, fragment, shaderRead)
        .write(im, general, compute, shaderWrite);
    const unsigned before = recordedBarrierCalls;
    for (int attempt = 0; attempt < 2; ++attempt) {
        rejects([&] { graph.compile(); });
        const auto& entry = Access::images(graph, 0).at(0);
        require(entry.oldLayout == VK_IMAGE_LAYOUT_UNDEFINED && entry.srcAccessMask == VK_ACCESS_2_NONE,
                "failed compile changed registration input for its retry");
        rejects([&] { graph.execute(VK_NULL_HANDLE); });
        require(callbacks == 0 && recordedBarrierCalls == before,
                "failed compile exposed its partial plan to recording");
    }
    graph.reset();
    graph.registerImage("image", image(), VK_IMAGE_ASPECT_COLOR_BIT, {.layout = sampled});
    graph.addPass("recovery").read(im, sampled, fragment, shaderRead)
        .execute([&](VkCommandBuffer) { ++callbacks; });
    graph.compile();
    require(Access::images(graph, 0).empty(), "failed history leaked across reset");
    graph.execute(VK_NULL_HANDLE);
    require(callbacks == 1, "valid rebuild did not recover execution");
}

void resetAndGuards() {
    RenderGraph graph;
    const auto id = graph.registerBuffer("field", buffer());
    graph.addPass("writer").writeBuffer(id, compute, shaderWrite);
    graph.addPass("reader").readBuffer(id, indirect, VK_ACCESS_2_INDIRECT_COMMAND_READ_BIT);
    graph.compile();
    graph.reset();
    rejects([&] { graph.addPass("stale").readBuffer(id, compute, shaderRead); });
    graph.reset();
    require(graph.registerBuffer("field", buffer(3), {}, 64, 64) == id,
            "logical ID changed across registration epochs");
    graph.addPass("read").readBuffer(id, compute, shaderRead);
    graph.compile();
    require(Access::buffers(graph, 0).empty(), "old epoch writer leaked into a fresh resource");
    rejects([&] { graph.registerBuffer("field", buffer(4)); });
    rejects([&] { graph.registerBuffer("alias", buffer(3), {}, 80, 16); });
    rejects([&] { graph.addPass("invalid").readBuffer(9999, compute, shaderRead); });

    RenderGraph images;
    const auto im = images.registerImage("image", image());
    rejects([&] { images.registerImage("alias", image()); });
    images.addPass("incompatible").read(im, sampled, fragment, shaderRead)
        .write(im, general, compute, shaderWrite);
    rejects([&] { images.compile(); });
}

} // namespace

int main() {
    const std::array cases{
        std::pair{"retained composite attachments", retainedCompositeAttachments},
        std::pair{"buffer reader permutations", bufferFanout},
        std::pair{"same-stage imported writer", sameStageDifferentAccess},
        std::pair{"cross-slot derived buffer reuse", crossSlotDerivedBufferReuse},
        std::pair{"image writer fan-out", imageFanout},
        std::pair{"image transition fan-out", imageTransitionFanout},
        std::pair{"read-only accumulation and independent ranges", readerAccumulation},
        std::pair{"read-only images and callback transitions", imageReadersAndCallbackTransition},
        std::pair{"merged accesses and writer replacement", mergedReadWriteAndReplacement},
        std::pair{"callback final states", publishedFinalStates},
        std::pair{"reset and declaration guards", resetAndGuards},
        std::pair{"repeatable compilation from registered inputs", repeatedCompilation},
        std::pair{"execution admission", executionAdmission},
        std::pair{"declaration invalidation", declarationInvalidation},
        std::pair{"registration invalidation and no-ops", registrationInvalidation},
        std::pair{"failed compilation admission and recovery", failedCompilationAdmission},
    };
    unsigned failures = 0;
    for (const auto& [name, run] : cases) {
        try { run(); std::cout << "PASS " << name << '\n'; }
        catch (const std::exception& e) { ++failures; std::cerr << "FAIL " << name << ": " << e.what() << '\n'; }
    }
    std::cout << cases.size() << " cases, " << failures << " failures; no GPU submission\n";
    return failures ? 1 : 0;
}

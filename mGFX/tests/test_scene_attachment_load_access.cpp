#include "vk/RenderGraph.h"

#include <algorithm>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

namespace mgfx::vk {
struct RenderGraphDependencyTestAccess {
    static const auto& images(const RenderGraph& graph, std::size_t pass) {
        return graph.m_barriersBeforePass.at(pass).imageBarriers;
    }
};
}

namespace {
using namespace mgfx::vk;
struct Names {
    const char* nameDepth = "depth";
    const char* nameHDRTarget = "hdr";
    const char* nameHDRRaster = "hdr raster";
    const char* nameTranslucentDepth = "translucent depth";
    const char* nameNormal = "normal";
    const char* nameVelocity = "velocity";
};
struct View {
    const Names* names;
    struct { VkSampleCountFlagBits samples; } sceneTargets{VK_SAMPLE_COUNT_1_BIT};
};
struct Plan {
    bool writeNormalGBuffer;
    bool writeVelocityBuffer;
    bool refractionEnabled = false;
    bool translucentEnabled = false;
};
bool m_singleSampleTranslucency = false;

// This header is generated from the declarations in ScenePass.cpp by the
// Python test. Both variants call the actual PassBuilder implementation.
#include "scene_attachment_declarations.h"

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
VkImage image(std::uintptr_t value) { return reinterpret_cast<VkImage>(value); }
using Declare = void (*)(RenderGraph::PassBuilder&, const View&, const Plan&);

void check(const char* scope, Declare declare, bool normal, bool velocity, bool control,
           bool multisampled = false, bool translucentEnabled = false, bool mixed = false) {
    constexpr auto colorStage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    constexpr auto colorWrite = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    constexpr auto colorRead = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
    constexpr auto layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    const Names names;
    const View view{&names, {multisampled ? VK_SAMPLE_COUNT_4_BIT : VK_SAMPLE_COUNT_1_BIT}};
    const Plan plan{normal, velocity, false, translucentEnabled};
    m_singleSampleTranslucency = mixed;
    RenderGraph graph;
    const auto depth = graph.registerImage(names.nameDepth, image(1), VK_IMAGE_ASPECT_DEPTH_BIT);
    (void)depth;
    const auto hdr = graph.registerImage(names.nameHDRTarget, image(2));
    const auto raster = graph.registerImage(names.nameHDRRaster, image(5));
    graph.registerImage(names.nameTranslucentDepth, image(6), VK_IMAGE_ASPECT_DEPTH_BIT);
    const auto normals = graph.registerImage(names.nameNormal, image(3));
    const auto velocities = graph.registerImage(names.nameVelocity, image(4));
    auto early = graph.addPass("early producer");
    early
        .write(multisampled ? raster : hdr, layout, colorStage, colorWrite)
        .write(normals, layout, colorStage, colorWrite)
        .write(velocities, layout, colorStage, colorWrite);
    if (mixed && std::string(scope) == "translucent") {
        early.write(hdr, layout, colorStage, colorWrite);
        early.write(names.nameTranslucentDepth, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                    VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT, VK_IMAGE_ASPECT_DEPTH_BIT);
    }
    auto pass = graph.addPass(scope);
    declare(pass, view, plan);
    graph.compile();
    const auto& barriers = RenderGraphDependencyTestAccess::images(graph, 1);
    if (mixed) {
        const auto depthBarrier = std::find_if(barriers.begin(), barriers.end(),
            [](const auto& barrier) { return barrier.image == image(6); });
        require(depthBarrier != barriers.end(), "mixed test-depth graph declaration missing");
        if (std::string(scope) == "late")
            require(depthBarrier->newLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL &&
                    (depthBarrier->dstAccessMask & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
                    "late MIN resolve must declare its test-depth write");
        else if (std::string(scope) == "translucent")
            require(depthBarrier->oldLayout == VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL &&
                    depthBarrier->newLayout == VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL &&
                    (depthBarrier->srcAccessMask & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT) &&
                    (depthBarrier->dstAccessMask & VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT),
                    "translucent scope must read the resolved test depth");
    }
    const std::array checks{
        std::pair{multisampled && !(mixed && std::string(scope) == "translucent") ? image(5) : image(2), true}, std::pair{image(3), normal},
        std::pair{image(4), normal && velocity},
    };
    for (const auto& [target, enabled] : checks) {
        const auto it = std::find_if(barriers.begin(), barriers.end(),
            [target](const auto& barrier) { return barrier.image == target; });
        const std::string context = std::string(scope) + " image " +
            std::to_string(reinterpret_cast<std::uintptr_t>(target));
        require((it != barriers.end()) == enabled, context + " unexpected attachment barrier presence");
        if (!enabled) continue;
        require(it->oldLayout == layout && it->newLayout == layout &&
                (it->srcStageMask & colorStage) && (it->srcAccessMask & colorWrite) &&
                (it->dstStageMask & colorStage) && (it->dstAccessMask & colorWrite),
                context + " producer-to-consumer store scope is incomplete");
        // The translucent HDR declaration already had read access before the
        // fix; all other selected attachments use loadedColorAccess.
        const bool unchangedTranslucentHdr = std::string(scope) == "translucent" && target == (multisampled && !mixed ? image(5) : image(2));
        const bool expectRead = !control || unchangedTranslucentHdr;
        require(bool(it->dstAccessMask & colorRead) == expectRead,
                context + " destination LOAD read scope is incorrect");
    }
    if (multisampled) {
        const auto output = std::find_if(barriers.begin(), barriers.end(),
            [](const auto& barrier) { return barrier.image == image(2); });
        const bool resolves = mixed ? std::string(scope) == "late" :
            std::string(scope) == "translucent" || !translucentEnabled;
        if (mixed && std::string(scope) == "translucent") {
            require(output != barriers.end() && (output->dstAccessMask & colorRead),
                    "mixed translucent HDR must be loaded for blending");
            return;
        }
        require((output != barriers.end()) == resolves, "wrong final color resolve scope");
        if (resolves)
            require(output->dstAccessMask == colorWrite, "resolve destination access must be write only");
    }
}
}

int main() {
    try {
        struct Scope { const char* name; Declare production; Declare control; };
        constexpr std::array scopes{
            Scope{"procedural", production::procedural, write_only_control::procedural},
            Scope{"late", production::late, write_only_control::late},
            Scope{"translucent", production::translucent, write_only_control::translucent},
        };
        for (const auto& scope : scopes)
            for (const auto& [normal, velocity] : std::array{
                     std::pair{false, false}, std::pair{true, false}, std::pair{true, true}})
                for (bool control : {false, true})
                    check(scope.name, control ? scope.control : scope.production,
                          normal, velocity, control);
        for (bool control : {false, true}) {
            check("late", control ? write_only_control::late : production::late,
                  false, false, control, true, false);
            check("late", control ? write_only_control::late : production::late,
                  false, false, control, true, true);
            check("late", control ? write_only_control::late : production::late,
                  false, false, control, true, true, true);
            check("translucent", control ? write_only_control::translucent : production::translucent,
                  false, false, control, true, true, true);
            check("translucent", control ? write_only_control::translucent : production::translucent,
                  false, false, control, true, true);
        }
        std::cout << "PASS existing and mixed multisample production/control graph cases; no GPU submission\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}

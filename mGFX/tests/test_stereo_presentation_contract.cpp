#include "mgfx/FrameRenderTypes.h"
#include "mgfx/PresentationResourceKey.h"
#include "EpiFeedbackFieldDelivery.h"
#include "SculptureProductionRoute.h"
#include "SculptureSerializer.h"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

int main() try {
    const mgfx::FrameViewNameSet views;
    const auto& left = views.get(0, 2, false);
    const auto& right = views.get(1, 2, false);
    if (left.nameTarget != right.nameTarget)
        throw std::runtime_error("SBS requires one shared swapchain graph identity");
    if (left.nameDepth == right.nameDepth || left.nameHDRTarget == right.nameHDRTarget)
        throw std::runtime_error("eye scene and depth resources must be distinct");
    const auto& xrLeft = views.get(0, 2, true);
    const auto& xrRight = views.get(1, 2, true);
    if (xrLeft.nameTarget == xrRight.nameTarget)
        throw std::runtime_error("XR swapchains must remain independent");
    const auto& xrSharedLeft = views.get(0, 2, true, true);
    const auto& xrSharedRight = views.get(1, 2, true, true);
    if (xrSharedLeft.nameTarget != "XRStereoTarget" ||
        xrSharedRight.nameTarget != "XRStereoTarget")
        throw std::runtime_error("stereo-array XR composite requires shared XRStereoTarget identity");
    if (xrSharedLeft.nameDepth == xrSharedRight.nameDepth ||
        xrSharedLeft.nameHDRTarget == xrSharedRight.nameHDRTarget ||
        xrSharedLeft.namePostComposedTarget == xrSharedRight.namePostComposedTarget ||
        xrSharedLeft.nameFinalTransition == xrSharedRight.nameFinalTransition)
        throw std::runtime_error("stereo-array XR per-eye scene and post resources must remain distinct");
    if (&views.get(0, 2, true, false) != &xrLeft || xrLeft.nameTarget == "XRStereoTarget")
        throw std::runtime_error("stereo-array XR lookup mutated independent XR view family");
    if (&views.get(0, 2, false) != &left || left.nameTarget != "DesktopStereoTarget")
        throw std::runtime_error("output switching mutated an earlier view family");
    if (views.get(0, 1, false).nameTarget != "Target" ||
        &views.get(0, 1, false) != &views.get(0, 1, true) ||
        &views.get(0, 1, true) != &views.get(0, 1, true, true))
        throw std::runtime_error("mono naming changed with transport");
    for (const auto [slot, count] : {std::pair{0U, 0U}, std::pair{1U, 1U}, std::pair{0U, 3U}}) {
        bool rejected = false;
        try { (void)views.get(slot, count); }
        catch (const std::out_of_range&) { rejected = true; }
        if (!rejected) throw std::runtime_error("invalid view family accepted");
    }
    for (unsigned frame = 0; frame < 3; ++frame) {
        const auto l = mgfx::PresentationResourceKey{frame, 0}.index(3);
        const auto r = mgfx::PresentationResourceKey{frame, 1}.index(3);
        if (l != frame * 2 || r != l + 1)
            throw std::runtime_error("depth frame/view slots alias");
    }
    epi_sculpt::EpiFeedbackFieldDeliveryRing ring;
    epi_sculpt::EpiFeedbackFieldDelivery field;
    field.descriptor = {.generation = 1, .resetEpoch = 1, .width = 1, .height = 1};
    field.hostLinearRgba = {0.2f, 0.3f, 0.4f, 1.0f};
    if (!ring.publish(field)) throw std::runtime_error("valid feedback rejected");
    const auto* eye0 = ring.latest();
    const auto* eye1 = ring.latest();
    if (!eye0 || eye0 != eye1 || eye0->descriptor.generation != 1)
        throw std::runtime_error("observing the field must not advance feedback");
    if (ring.publish(field)) throw std::runtime_error("duplicate generation accepted");

    // An external lease carries no host pixels: it is consumable only when its
    // immutable ticket proves that the OpenCL/Vulkan adapter owns a real slot.
    epi_sculpt::EpiFeedbackFieldDelivery external = field;
    external.descriptor.generation = 2;
    external.transport = epi_sculpt::EpiFeedbackFieldTransport::ExternalMemory;
    external.hostLinearRgba.clear();
    external.externalLease = {.slotIndex = 0, .allocationGeneration = 7, .readySerial = 11};
    if (!external.isConsumable())
        throw std::runtime_error("valid external feedback lease rejected");
    external.externalLease->readySerial = 0;
    if (external.isConsumable())
        throw std::runtime_error("incomplete external feedback lease accepted");

    // A preset-authored canonical route must not depend on an incidental UI
    // render-strategy toggle. It owns the one-field OpenCL feedback producer.
    if (!epi_sculpt::requestsCanonicalFeedback(
            epi_sculpt::SculpturePresentationOwnership::CanonicalFeedback,
            epi_sculpt::RenderStrategy::PointInstances)
        || epi_sculpt::resolveProductionRoute(
               epi_sculpt::SculpturePresentationOwnership::CanonicalFeedback,
               epi_sculpt::RenderStrategy::PointInstances, true)
            != epi_sculpt::SculptureProductionRoute::CanonicalFeedback) {
        throw std::runtime_error("authored canonical presentation did not select feedback route");
    }

    epi_sculpt::SculptureWorldMode canonicalMode{};
    canonicalMode.presentationOwnership =
        epi_sculpt::SculpturePresentationOwnership::CanonicalFeedback;
    const std::string canonicalState =
        epi_sculpt::SculptureSerializer::serializeWorldMode(canonicalMode);
    const auto restoredCanonical =
        epi_sculpt::SculptureSerializer::deserializeWorldMode(canonicalState);
    if (!restoredCanonical || restoredCanonical->presentationOwnership
        != epi_sculpt::SculpturePresentationOwnership::CanonicalFeedback) {
        throw std::runtime_error("canonical presentation did not round-trip");
    }
    std::string malformedState = canonicalState;
    const std::size_t presentationOffset = malformedState.find("presentation=canonical");
    if (presentationOffset == std::string::npos)
        throw std::runtime_error("canonical capture omitted its presentation label");
    malformedState.replace(presentationOffset, std::string_view("presentation=canonical").size(),
                           "presentation=unrecognized");
    if (epi_sculpt::SculptureSerializer::deserializeWorldMode(malformedState)) {
        throw std::runtime_error("unknown presentation label was accepted");
    }

    std::puts("Stereo resource ownership and shared feedback contract passed");
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}

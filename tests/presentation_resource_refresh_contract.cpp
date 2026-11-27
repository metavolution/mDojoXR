#include <iostream>

#include "mgfx/PresentationResourceRefresh.h"

int main() {
    const mgfx::PresentationSurfaceState accepted{
        .generation = 4,
        .extent = {1280, 720},
        .colorFormat = VK_FORMAT_B8G8R8A8_SRGB,
        .depthFormat = VK_FORMAT_D32_SFLOAT,
    };
    auto sameSizeReplacement = accepted;
    sameSizeReplacement.generation = 5;
    const auto replacement = mgfx::resolvePresentationRefresh(accepted, sameSizeReplacement);
    if (!replacement.generationChanged || replacement.requiresTargetRecreation()) {
        std::cerr << "same-size native replacement must be fresh identity without image churn\n";
        return 1;
    }

    auto resizedSurface = sameSizeReplacement;
    resizedSurface.extent = {1440, 900};
    const auto resizedRefresh = mgfx::resolvePresentationRefresh(accepted, resizedSurface);
    if (!resizedRefresh.extentChanged || !resizedRefresh.requiresTargetRecreation()) {
        std::cerr << "presentation extent change did not require target recreation\n";
        return 1;
    }

    auto reformatted = accepted;
    reformatted.colorFormat = VK_FORMAT_R8G8B8A8_SRGB;
    const auto formatRefresh = mgfx::resolvePresentationRefresh(accepted, reformatted);
    if (!formatRefresh.colorFormatChanged || !formatRefresh.requiresPipelineRebuild()) {
        std::cerr << "presentation format change did not require pipeline rebuild\n";
        return 1;
    }

    const mgfx::PresentationResizeDecision unchangedExtent{};
    if (unchangedExtent.requiresTargetRecreation()) {
        std::cerr << "unchanged extent must not recreate presentation targets\n";
        return 1;
    }

    const mgfx::PresentationResizeDecision changedExtent{
        .extentChanged = true,
    };
    if (!changedExtent.requiresTargetRecreation()) {
        std::cerr << "changed extent must recreate presentation targets\n";
        return 1;
    }

    const mgfx::PresentationResourceRefresh steady{};
    if (steady.requiresViewDescriptorRefresh()) {
        std::cerr << "steady-state presentation must not rewrite view descriptors\n";
        return 1;
    }

    const mgfx::PresentationResourceRefresh postTargetsChanged{
        .postProcessTargetsChanged = true,
    };
    if (!postTargetsChanged.requiresViewDescriptorRefresh()) {
        std::cerr << "replaced post-process targets must refresh view descriptors\n";
        return 1;
    }

    const mgfx::PresentationResourceRefresh sceneTargetsChanged{
        .sceneTargetsChanged = true,
    };
    if (!sceneTargetsChanged.requiresViewDescriptorRefresh()) {
        std::cerr << "replaced scene targets must refresh view descriptors\n";
        return 1;
    }
    return 0;
}

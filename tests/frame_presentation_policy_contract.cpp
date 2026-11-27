#include "mgfx/vk/FramePresentationPolicy.h"

#include <array>
#include <cctype>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

namespace {
bool require(bool condition, const char* message) {
    if (!condition) std::cerr << "FAIL: " << message << '\n';
    return condition;
}

std::string withoutWhitespace(const std::string& source) {
    std::string compact;
    compact.reserve(source.size());
    for (const unsigned char ch : source) {
        if (!std::isspace(ch)) compact.push_back(static_cast<char>(ch));
    }
    return compact;
}
} // namespace

int main() {
    using mgfx::vk::FramePresentAction;
    using mgfx::vk::resolveFramePresentAction;
    bool ok = true;
    constexpr std::array acquired{VK_SUCCESS, VK_SUBOPTIMAL_KHR};
    constexpr std::array recoverable{VK_SUCCESS, VK_SUBOPTIMAL_KHR,
                                     VK_ERROR_OUT_OF_DATE_KHR};
    constexpr std::array fatal{VK_ERROR_DEVICE_LOST, VK_ERROR_SURFACE_LOST_KHR,
                              VK_ERROR_OUT_OF_HOST_MEMORY,
                              VK_ERROR_OUT_OF_DEVICE_MEMORY, VK_ERROR_UNKNOWN};
    for (auto acquire : acquired) {
        for (bool resized : {false, true}) {
            for (auto present : recoverable) {
                const bool pristine = acquire == VK_SUCCESS &&
                                      present == VK_SUCCESS && !resized;
                ok &= require(resolveFramePresentAction(acquire, present, resized) ==
                                  (pristine ? FramePresentAction::Presented
                                            : FramePresentAction::Recreate),
                              "every WSI/resize hint must request recovery");
            }
            for (auto present : fatal) {
                ok &= require(resolveFramePresentAction(acquire, present, resized) ==
                                  FramePresentAction::Fail,
                              "resize/suboptimal acquire must not hide fatal presentation");
            }
        }
    }

    // Protect the Vulkan wiring that cannot run in a headless policy test.
    // These boundaries cover transfer-first recording and capture after draws.
    std::ifstream stream("mGFX/src/vk/FrameLoop.cpp");
    const std::string source{std::istreambuf_iterator<char>(stream),
                             std::istreambuf_iterator<char>()};
    ok &= require(!source.empty(), "FrameLoop source must be readable from repo root");
    ok &= require(source.find("waitInfo.stageMask = m_desktopAcquireWaitStageMask;") !=
                      std::string::npos,
                  "acquire wait stage must come from the explicit FrameLoop contract");
    ok &= require(source.find("signalInfo.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;") !=
                      std::string::npos,
                  "present must wait for transfers and final layout transitions");
    std::ifstream runtimeStream("src/app/DesktopPresentationRecipeResolver.cpp");
    const std::string runtimeSource{std::istreambuf_iterator<char>(runtimeStream),
                                    std::istreambuf_iterator<char>()};
    ok &= require(runtimeSource.find(
                      "recipe.frameLoop.desktopAcquireWaitStageMask =") != std::string::npos &&
                  runtimeSource.find(
                      "VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT") != std::string::npos,
                  "desktop renderer must declare color-output as its first WSI image use");
    const std::string compactSource = withoutWhitespace(source);
    ok &= require(compactSource.find(
                      "constboolresized=m_ctx->consumeResizedFlag();") !=
                      std::string::npos &&
                  compactSource.find(
                      "resolveFramePresentAction(acquireResult,presentResult,resized)") !=
                      std::string::npos,
                  "present recovery must consume resize independently of WSI results");
    ok &= require(source.find("VK_CHECK(vkResetCommandBuffer(cmd, 0));") !=
                      std::string::npos,
                  "command-buffer reset failures must stop the frame");
    return ok ? 0 : 1;
}

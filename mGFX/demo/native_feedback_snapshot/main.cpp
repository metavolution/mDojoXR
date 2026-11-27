// A finite native producer -> retired snapshot -> flat presenter example.
// FrameLoop alone submits; acceptance advances the field, not presentation.
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Swapchain.h"
#include "epi/presentation/vulkan/canonical_feedback_field.hpp"
#include "epi/presentation/vulkan_feedback_presenter.hpp"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
namespace vk = mgfx::vk;
namespace native = epi::presentation::vulkan;
namespace presentation = epi::presentation;
constexpr std::uint32_t kExtent = 128;
constexpr VkImageUsageFlags kUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
constexpr auto kFormat = epi::GPUTextureFormat::RGBA16F;

struct Options { std::uint32_t frames = 120; bool hidden = false; bool help = false; };
Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") options.help = true;
        else if (arg == "--hidden") options.hidden = true;
        else if (arg == "--frames") {
            if (++i == argc) throw std::invalid_argument("--frames requires a positive integer");
            const std::string_view value(argv[i]);
            std::uint32_t count = 0;
            const auto result = std::from_chars(value.data(), value.data() + value.size(), count);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size() ||
                count == 0 || count > 1000000)
                throw std::invalid_argument("--frames must be an integer from 1 to 1000000");
            options.frames = count;
        } else throw std::invalid_argument("unknown option: " + std::string(arg));
    }
    return options;
}

struct Slot {
    presentation::NativeFeedbackImage input;
    bool submitted = false; // Only accepted submissions establish the prior layout.
};

// Declaration order gives the device the longest lifetime. Destruction also
// requires checked graphics-device and presentation-generation retirement.
struct Session {
    std::unique_ptr<vk::Context> context;
    std::unique_ptr<vk::Swapchain> swapchain;
    std::unique_ptr<vk::FrameLoop> loop;
    std::unique_ptr<native::CanonicalFeedbackField> field;
    std::vector<Slot> slots;
    std::unique_ptr<presentation::VulkanFeedbackPresenter> presenter;
    std::uint32_t accepted = 0;
    bool acceptanceError = false;

    // Ownership in main ensures partial setup also passes through retirement.
    void initialize(bool hidden) {
        vk::Context::CreateInfo contextInfo{};
        contextInfo.width = 800;
        contextInfo.height = 800;
        contextInfo.title = "Native feedback snapshot";
        contextInfo.desktopFullscreenWindowed = false;
        contextInfo.windowVisible = !hidden;
        context = std::make_unique<vk::Context>(contextInfo);
        swapchain = std::make_unique<vk::Swapchain>(*context);
        vk::FrameLoop::CreateInfo loopInfo{};
        loopInfo.submissionBudget.maxCommitCallbacks = 2;
        loop = std::make_unique<vk::FrameLoop>(*context, *swapchain, loopInfo);
        const auto& device = context->device();
        field = std::make_unique<native::CanonicalFeedbackField>(device.physical(), device.logical(),
            device.queueFamilies().graphics, native::CanonicalFeedbackConfig{kExtent, kFormat, "default"},
            MGFX_EPI_NATIVE_SHADER_DIRECTORY);
        slots.resize(loop->framesInFlight());
        vk::Image::CreateInfo imageInfo{};
        imageInfo.width = imageInfo.height = kExtent;
        imageInfo.format = VK_FORMAT_R16G16B16A16_SFLOAT;
        imageInfo.usage = kUsage;
        imageInfo.magFilter = imageInfo.minFilter = VK_FILTER_NEAREST;
        imageInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        imageInfo.explicitMipLevels = 1;
        for (auto& slot : slots) {
            slot.input.owner = std::make_shared<vk::Image>(*context, imageInfo);
            slot.input.descriptor.width = slot.input.descriptor.height = kExtent;
            slot.input.descriptor.format = epi::FeedbackFieldFormat::Rgba16Linear;
            slot.input.descriptor.sourceStateId = std::string(field->program_identity());
        }
        presentation::VulkanFeedbackPresenter::Config config{};
        config.shaderDirectory = MGFX_DEMO_SHADER_BIN_DIR;
        config.hostStagingEnabled = false;
        presenter = std::make_unique<presentation::VulkanFeedbackPresenter>(*context, *swapchain, *loop, config);
    }

    bool retire() noexcept {
        // Attempt both drains independently, even if either one fails.
        const VkResult graphics = loop ? loop->waitIdleChecked()
            : context ? context->device().waitIdleChecked() : VK_SUCCESS;
        const VkResult presentation = swapchain ? swapchain->retirePresentationGenerationChecked() : VK_SUCCESS;
        return graphics == VK_SUCCESS && presentation == VK_SUCCESS;
    }
};

// The field's token is too large for FrameLoop's inline callback storage. This
// stack context lives through the synchronous drawFrameOutcomeImmediate call.
struct Commit {
    Session* session;
    Slot* slot = nullptr;
    std::optional<native::CanonicalFeedbackSubmission> token;
    static void settle(void* opaque, std::uint64_t, bool accepted) noexcept {
        auto& self = *static_cast<Commit*>(opaque);
        if (!accepted) return;
        if (!self.token || !self.session->field->accept_submission(*self.token)) {
            self.session->acceptanceError = true;
            return;
        }
        self.slot->submitted = true;
        ++self.session->accepted;
    }
};

void run(Session& session, std::uint32_t frames) {
    // A bounded retry budget also terminates if the drawable never becomes available.
    const std::uint64_t maxAttempts = static_cast<std::uint64_t>(frames) * 10 + 120;
    for (std::uint64_t attempts = 0; session.accepted < frames && attempts < maxAttempts; ++attempts) {
        session.context->window().pollEvents();
        if (session.context->window().shouldClose()) break;
        epi::GPUKernelParams parameters{};
        parameters.width = parameters.height = parameters.kernel_dim = kExtent;
        parameters.time = static_cast<float>(session.accepted + 1U) / 60.0f;
        const auto invocation = epi::VulkanFeedbackInvocation::create("default", kFormat, parameters);
        session.field->validate_steps(std::span(&invocation, 1));
        Commit commit{&session};
        const auto outcome = session.loop->drawFrameOutcomeImmediate([&](const vk::FrameContext& frame) {
            if (!session.loop->canEnqueueSubmission({.commitCallbacks = 2}))
                throw std::runtime_error("frame submission callback budget unavailable");
            commit.slot = &session.slots.at(frame.frameIndex);
            commit.token.emplace(session.field->record_steps(frame.cmd, std::span(&invocation, 1)));
            const auto snapshot = session.field->record_snapshot(frame.cmd, *commit.token, {
                commit.slot->input.owner->handle(), {kExtent, kExtent}, VK_FORMAT_R16G16B16A16_SFLOAT,
                kUsage, commit.slot->submitted ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED});
            if (!session.loop->enqueueSubmitCommit(vk::FrameLoop::SubmitCommit{&Commit::settle, &commit, 0}))
                throw std::runtime_error("cannot register producer submission callback");
            auto& image = commit.slot->input;
            image.descriptor.generation = snapshot.generation;
            image.descriptor.resetEpoch = snapshot.resetEpoch;
            image.descriptor.simulationTime = parameters.time;
            const auto record = session.presenter->record_native(frame, &image, {});
            if (record.status != presentation::FeedbackRecordStatus::Selected ||
                record.generation != snapshot.generation || record.resetEpoch != snapshot.resetEpoch ||
                record.producerSession != image.descriptor.producerSession)
                throw std::runtime_error("presenter rejected native snapshot");
            // No other operation mutates the field between this check and submit.
            if (!session.field->can_accept(*commit.token))
                throw std::runtime_error("producer submission became stale");
        });
        if (session.acceptanceError) throw std::runtime_error("accepted producer token could not be committed");
        if (vk::frameOutcomeRequiresHostRecovery(outcome))
            throw std::runtime_error("presentation requires host recovery");
        if (session.loop->queueSubmissionAttempted() && !session.loop->queueSubmissionAccepted())
            throw std::runtime_error("queue submission acceptance is uncertain");
    }
    if (session.accepted != frames)
        throw std::runtime_error("window closed or frame retry budget exhausted before requested submissions");
    std::printf("Accepted %u native feedback submissions.\n", session.accepted);
}

bool retireOrQuarantine(std::unique_ptr<Session>& session) noexcept {
    if (!session || session->retire()) return true;
    (void)session.release(); // Keep the entire native island alive until process exit.
    std::fputs("Native retirement could not be proven; session quarantined.\n", stderr);
    return false;
}
} // namespace

int main(int argc, char** argv) {
    std::unique_ptr<Session> session;
    try {
        const auto options = parseOptions(argc, argv);
        if (options.help) {
            std::puts("Usage: mgfx_demo_native_feedback_snapshot [--frames N] [--hidden] [--help]\n"
                      "  --frames N  Accepted submissions (1..1000000; default 120)");
            return 0;
        }
        session = std::make_unique<Session>();
        session->initialize(options.hidden);
        run(*session, options.frames);
        if (!retireOrQuarantine(session)) return 1;
        return 0;
    } catch (const std::exception& error) {
        (void)retireOrQuarantine(session);
        std::fprintf(stderr, "Native feedback demo: %s\n", error.what());
    } catch (...) {
        (void)retireOrQuarantine(session);
        std::fputs("Native feedback demo: unknown failure.\n", stderr);
    }
    return 1;
}

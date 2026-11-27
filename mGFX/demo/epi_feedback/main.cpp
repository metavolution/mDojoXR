// A finite OpenCL field -> completed host snapshot -> production Vulkan consumer.
// The application owns fixed-step production; FrameLoop alone owns graphics submit.
#include "epi/mode/visual_mode.hpp"
#include "epi/backend/opencl_device_admission.hpp"
#include "epi/pipeline/canonical_feedback_producer.hpp"
#include "epi/pipeline/opencl_preset_player.hpp"
#include "epi/presentation/feedback_presentation_intent.hpp"
#include "epi/presentation/vulkan_feedback_presenter.hpp"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/FrameLoop.h"
#include "mgfx/vk/Swapchain.h"

#include <charconv>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace {
namespace vk = mgfx::vk;
namespace presentation = epi::presentation;

struct Options {
    std::uint32_t frames = 120;
    std::uint32_t extent = 256;
    std::uint32_t repeat = 1;
    std::uint32_t resetEvery = 0;
    std::optional<std::string> preset;
    bool hidden = false;
    bool help = false;
};

std::uint32_t positiveInteger(std::string_view text, std::uint32_t maximum) {
    std::uint32_t value = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), value);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size()
        || value == 0 || value > maximum)
        throw std::invalid_argument("expected an integer from 1 to " + std::to_string(maximum));
    return value;
}

Options parseOptions(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--help") options.help = true;
        else if (arg == "--hidden") options.hidden = true;
        else if (arg == "--preset") {
            if (++i == argc || std::string_view(argv[i]).empty())
                throw std::invalid_argument("--preset requires a name");
            options.preset = argv[i];
        } else if (arg == "--frames" || arg == "--extent" || arg == "--repeat" || arg == "--reset-every") {
            if (++i == argc) throw std::invalid_argument(std::string(arg) + " requires a value");
            if (arg == "--frames") options.frames = positiveInteger(argv[i], 1000000);
            else if (arg == "--extent") options.extent = positiveInteger(argv[i], 4096);
            else if (arg == "--repeat") options.repeat = positiveInteger(argv[i], 1000);
            else options.resetEvery = positiveInteger(argv[i], 1000000);
        } else throw std::invalid_argument("unknown option: " + std::string(arg));
    }
    if (options.resetEvery && !options.preset)
        throw std::invalid_argument("--reset-every requires --preset");
    if (options.preset && epi::find_canonical_preset(*options.preset).empty())
        throw std::invalid_argument("unsupported OpenCL preset: " + *options.preset);
    return options;
}

// One session owns both independent native islands. No image or semaphore is
// shared across APIs: OpenCL completes a float4 copy before Vulkan records it.
// Members destroy consumers before their device; retirement also covers errors.
struct Session {
    std::unique_ptr<vk::Context> context;
    std::unique_ptr<vk::Swapchain> swapchain;
    std::unique_ptr<vk::FrameLoop> loop;
    std::unique_ptr<presentation::VulkanFeedbackPresenter> presenter;
    std::unique_ptr<epi::CanonicalFeedbackProducer> producer;
    std::unique_ptr<epi::OpenCLPresetPlayer> player;
    epi::VisualMode mode{}; // Explicit default mode, not a named authored preset.
    presentation::FeedbackPresentationIntent intent{};
    epi::FeedbackProductionConfigurationPtr intentConfiguration;
    epi::FeedbackFieldDeliveryRing publications;
    std::uint64_t acceptedMathematics = 0;
    std::uint64_t submittedObservations = 0;
    std::uint64_t presentationConfirmations = 0;

    // Initialize after the Session is owned by main so partial setup failures
    // also pass through checked retirement before member destruction.
    void initialize(const Options& options) {
        vk::Context::CreateInfo contextInfo{};
        contextInfo.width = contextInfo.height = 800;
        contextInfo.title = "mGFX staged epiC feedback";
        contextInfo.desktopFullscreenWindowed = false;
        contextInfo.windowVisible = !options.hidden;
        context = std::make_unique<vk::Context>(contextInfo);
        swapchain = std::make_unique<vk::Swapchain>(*context);
        loop = std::make_unique<vk::FrameLoop>(*context, *swapchain);
        presentation::VulkanFeedbackPresenter::Config presenterInfo{};
        presenterInfo.shaderDirectory = MGFX_EPI_FEEDBACK_SHADER_DIR;
        presenter = std::make_unique<presentation::VulkanFeedbackPresenter>(
            *context, *swapchain, *loop, std::move(presenterInfo));

        if (options.preset) {
            const auto admission = epi::query_opencl_devices();
            const auto vulkanUuid = vk::queryPhysicalDeviceUuid(context->device().physical());
            const epi::OpenCLDeviceAdmission* selected = nullptr;
            for (const auto& device : admission.devices) {
                // Host staging requires a GPU/UUID, not the report's optional
                // external-memory/semaphore capabilities or query success.
                if (!device.gpu || !device.identity.valid) continue;
                if (!selected) selected = &device;
                if (device.identity.uuid == vulkanUuid) { selected = &device; break; }
            }
            if (!selected) throw std::runtime_error("no OpenCL GPU with a valid UUID found");
            epi::OpenCLPresetPlayer::Config playerInfo{};
            playerInfo.extent = static_cast<int>(options.extent);
            playerInfo.kernelPath = MGFX_EPI_FEEDBACK_KERNEL_PATH;
            playerInfo.device = selected->identity;
            player = std::make_unique<epi::OpenCLPresetPlayer>(std::move(playerInfo), *options.preset);
            publications.selectSession(player->session_id());
        } else {
            intent = presentation::feedback_presentation_intent_from_mode(mode);
            presentation::require_presentation_intent_supported(intent, epi::palette_desc::Backend::Vulkan);
            epi::CanonicalFeedbackProducer::Config producerInfo{};
            producerInfo.width = producerInfo.height = producerInfo.kernelDimension = options.extent;
            producerInfo.kernelPath = MGFX_EPI_FEEDBACK_KERNEL_PATH;
            producerInfo.sourceStateId = "mgfx-staged-default-mode";
            producer = std::make_unique<epi::CanonicalFeedbackProducer>(producerInfo);
            producer->set_external_presentation_enabled(false);
            if (!producer->initialize()) throw std::runtime_error(producer->diagnostic());
            publications.selectSession(0);
        }
    }

    void produce(const Options& options) {
        if (player) {
            if (options.resetEvery && acceptedMathematics > 0
                && acceptedMathematics % options.resetEvery == 0) {
                player->reset();
                publications.selectSession(player->session_id());
            }
            player->step(1.0f / 60.0f);
            // A successful step has advanced recurrence even if readback fails.
            ++acceptedMathematics;
            auto delivery = player->readback();
            const auto production = player->accepted_production_state();
            if (delivery.transport != epi::FeedbackFieldTransport::HostStaged
                || delivery.descriptor.producerSession != player->session_id()
                || !production || !production->matches(delivery.descriptor, player->session_id()))
                throw std::runtime_error("preset readback does not match accepted production");

            // Resolve and validate before publication; after publication only
            // no-throw assignments install the corresponding display policy.
            auto nextIntent = intent;
            if (production->configuration != intentConfiguration) {
                const auto acceptedMode = epi::VisualMode::deserialize_strict(production->configuration->mode);
                nextIntent = presentation::feedback_presentation_intent_from_mode(acceptedMode);
                presentation::require_presentation_intent_supported(nextIntent, epi::palette_desc::Backend::Vulkan);
            }
            if (!publications.publish(std::move(delivery)))
                throw std::runtime_error("preset publication rejected");
            static_assert(std::is_nothrow_copy_assignable_v<presentation::FeedbackPresentationIntent>);
            static_assert(std::is_nothrow_copy_assignable_v<epi::FeedbackProductionConfigurationPtr>);
            intent = nextIntent;
            intentConfiguration = production->configuration;
            return;
        }
        const auto generation = acceptedMathematics + 1;
        auto result = producer->produce_result(mode, 1.0f / 60.0f, generation, 1);
        // Readback can fail after the recurrence was accepted. Preserve that
        // fact and stop; rerunning this generation would advance the field twice.
        if (result.mathematicsAccepted) acceptedMathematics = generation;
        if (!result.mathematicsAccepted || !result.hasConsumableDelivery()
            || result.delivery->transport != epi::FeedbackFieldTransport::HostStaged
            || result.delivery->descriptor.generation != generation
            || result.delivery->descriptor.resetEpoch != 1)
            throw std::runtime_error("staged production failed: " + producer->diagnostic());
        if (!publications.publish(std::move(*result.delivery)))
            throw std::runtime_error("canonical publication rejected");
    }

    bool retire() noexcept {
        // Check both queues and WSI even when one fails. Failure never grants
        // permission to destroy native owners that may still be referenced.
        const auto compute = producer ? producer->wait_idle() : epi::QueueDrainResult::NoQueue;
        const auto playerCompute = player ? player->wait_idle() : epi::QueueDrainResult::NoQueue;
        const auto graphics = loop ? loop->waitIdleChecked()
            : context ? context->device().waitIdleChecked() : VK_SUCCESS;
        const auto presentation = swapchain ? swapchain->retirePresentationGenerationChecked() : VK_SUCCESS;
        return compute != epi::QueueDrainResult::Failed
            && playerCompute != epi::QueueDrainResult::Failed
            && graphics == VK_SUCCESS && presentation == VK_SUCCESS;
    }
};

void run(Session& session, const Options& options) {
    const auto requested = static_cast<std::uint64_t>(options.frames) * options.repeat;
    const auto maxAttempts = requested * 10 + 120;
    for (std::uint64_t attempt = 0; session.submittedObservations < requested && attempt < maxAttempts; ++attempt) {
        session.context->pollEvents();
        if (session.context->shouldClose()) break;
        if (!session.publications.latest()) session.produce(options);
        const auto* publication = session.publications.latest();
        if (!publication) throw std::logic_error("production has no published field");

        presentation::FeedbackRecord record{};
        const auto outcome = session.loop->drawFrameOutcomeImmediate([&](const vk::FrameContext& frame) {
            record = session.presenter->record(frame, publication, session.intent);
            if (record.status != presentation::FeedbackRecordStatus::Selected
                || record.generation != publication->descriptor.generation
                || record.resetEpoch != publication->descriptor.resetEpoch
                || record.producerSession != publication->descriptor.producerSession)
                throw std::runtime_error("presenter rejected the completed host snapshot");
        });
        if (session.loop->queueSubmissionAttempted() && !session.loop->queueSubmissionAccepted())
            throw std::runtime_error("graphics queue submission acceptance is uncertain");
        if (session.loop->queueSubmissionAccepted()) {
            if (record.status != presentation::FeedbackRecordStatus::Selected)
                throw std::logic_error("accepted graphics submission has no selected field");
            ++session.submittedObservations;
            if (vk::frameOutcomePresentationConfirmed(outcome)) ++session.presentationConfirmations;
            if (session.submittedObservations % options.repeat == 0
                && !session.publications.invalidateSession(
                    publication->descriptor.producerSession, publication->descriptor.resetEpoch))
                throw std::logic_error("consumed publication no longer belongs to the active session");
        }
        if (vk::frameOutcomeRequiresHostRecovery(outcome))
            throw std::runtime_error("presentation requires host recovery");
        // An unavailable/recreated drawable keeps the exact same publication.
        // No recurrence, readback or generation advance occurs on a retry.
    }
    if (session.submittedObservations != requested)
        throw std::runtime_error("window closed or drawable retry budget exhausted");
}

bool retireOrQuarantine(std::unique_ptr<Session>& session) noexcept {
    if (!session || session->retire()) return true;
    (void)session.release(); // Process-lifetime quarantine of both native islands.
    std::fputs("Native retirement could not be proven; session quarantined.\n", stderr);
    return false;
}
} // namespace

int main(int argc, char** argv) {
    std::unique_ptr<Session> session;
    try {
        const auto options = parseOptions(argc, argv);
        if (options.help) {
            std::puts("Usage: mgfx_demo_epi_feedback [--frames N] [--extent N] [--repeat N] [--preset NAME] [--reset-every N] [--hidden]\n"
                      "  --frames N  Accepted mathematical generations (1..1000000; default 120)\n"
                      "  --extent N  Square field size (1..4096; default 256)\n"
                      "  --repeat N  Accepted graphics submissions per snapshot (1..1000; default 1)\n"
                      "  --preset NAME  Use the named canonical OpenCL preset\n"
                      "  --reset-every N  Reset the preset after N accepted generations (1..1000000)\n"
                      "Completed float4 staging; no external-memory transport. Hidden mode still needs WSI.");
            return 0;
        }
        session = std::make_unique<Session>();
        session->initialize(options);
        run(*session, options);
        if (!retireOrQuarantine(session)) return 1;
        std::printf("Accepted mathematics: %llu; graphics submissions: %llu; presentation confirmations: %llu; uploads: %llu.\n",
            static_cast<unsigned long long>(session->acceptedMathematics),
            static_cast<unsigned long long>(session->submittedObservations),
            static_cast<unsigned long long>(session->presentationConfirmations),
            static_cast<unsigned long long>(session->presenter->submittedUploads()));
        return 0;
    } catch (const std::exception& error) {
        (void)retireOrQuarantine(session);
        std::fprintf(stderr, "Staged feedback demo: %s\n", error.what());
    } catch (...) {
        (void)retireOrQuarantine(session);
        std::fputs("Staged feedback demo: unknown failure.\n", stderr);
    }
    return 1;
}

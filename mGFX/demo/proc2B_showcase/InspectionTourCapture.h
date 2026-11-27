#pragma once

// Opt-in, cold visual-review output for the standalone showcase. It consumes
// FrameLoop-owned pixels synchronously and never imports product/session code.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <locale>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#include "InspectionTour.h"
#include "mgfx/vk/CaptureLifecycle.h"

namespace mgfx::proc2b_showcase {

// Keep complete bundles inside report_inspection_tour.py's total image policy.
// This limits encoded evidence, not FrameLoop readback allocation or process RSS.
inline constexpr std::uint64_t kInspectionTourMaxImageBytes = 32ull * 1024 * 1024;
inline constexpr unsigned kInspectionTourMaxImageEdge = 8192;

namespace inspection_tour_detail {
struct PpmPlan {
    std::array<char, 32> header{};
    std::size_t headerBytes = 0;
    std::uint64_t bytes = 0;
};

// Staging belongs to this attempt only after exclusive creation succeeds.
// Declare before a stream so the stream closes before cleanup on every exit.
struct PendingArtifactCleanup {
    explicit PendingArtifactCleanup(const std::filesystem::path& pending) : path(pending) {}
    PendingArtifactCleanup(const PendingArtifactCleanup&) = delete;
    PendingArtifactCleanup& operator=(const PendingArtifactCleanup&) = delete;
    ~PendingArtifactCleanup() noexcept {
        if (owned) {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    }
    const std::filesystem::path path;
    bool owned = false;
};

[[nodiscard]] inline std::optional<PpmPlan> planPpm(
    std::uint32_t width, std::uint32_t height, std::uint64_t committedBytes) noexcept {
    if (!width || !height || width > kInspectionTourMaxImageEdge ||
        height > kInspectionTourMaxImageEdge || committedBytes > kInspectionTourMaxImageBytes)
        return std::nullopt;
    PpmPlan plan;
    const int size = std::snprintf(plan.header.data(), plan.header.size(), "P6\n%u %u\n255\n", width, height);
    if (size <= 0 || static_cast<std::size_t>(size) >= plan.header.size()) return std::nullopt;
    plan.headerBytes = static_cast<std::size_t>(size);
    // Admitted edges bound the product to 8192*8192*3 before any pixel access.
    plan.bytes = plan.headerBytes + std::uint64_t(width) * height * 3;
    if (plan.bytes > kInspectionTourMaxImageBytes - committedBytes) return std::nullopt;
    return plan;
}
} // namespace inspection_tour_detail

struct InspectionTourSettings {
    bool animate = true, breathing = true, pulse = true, pingPong = false;
    float intensity = 1.0f, speed = 1.0f, wind = 0.25f;
};

class InspectionTourCapture {
    using CameraArray = std::array<Camera, InspectionTour::views.size()>;

public:
    InspectionTourCapture(std::filesystem::path output, std::string content,
                          unsigned settleFrames, float floorY, float centerZ,
                          InspectionTourSettings settings = {}, std::string studyMetadata = {})
        : m_output(std::move(output)), m_content(std::move(content)),
          m_tour(settleFrames, !studyMetadata.empty()), m_settleFrames(settleFrames),
          m_studyMetadata(std::move(studyMetadata)),
          m_settings(settings), m_cameras(prepareCameras(floorY, centerZ)) {
        if (m_content.size() != 64 || m_content.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::invalid_argument("tour requires a canonical content digest");
        if (!std::isfinite(settings.intensity) || settings.intensity < 0 || settings.intensity > 2 ||
            !std::isfinite(settings.speed) || settings.speed < 0 || settings.speed > 2 ||
            !std::isfinite(settings.wind) || settings.wind < 0 || settings.wind > 1)
            throw std::invalid_argument("tour presentation controls are outside their admitted range");
        if (!m_output.parent_path().empty()) std::filesystem::create_directories(m_output.parent_path());
        // A review bundle is a new artifact; never overwrite a previous run.
        if (!std::filesystem::create_directory(m_output))
            throw std::invalid_argument("tour output directory already exists");
    }

    [[nodiscard]] Camera camera() const noexcept {
        const auto stop = m_tour.stop();
        return m_cameras[stop < m_cameras.size() ? stop : m_cameras.size() - 1];
    }
    [[nodiscard]] const char* label() const noexcept { return m_tour.view().label(); }
    [[nodiscard]] bool ready() const noexcept { return m_tour.ready(); }
    [[nodiscard]] bool complete() const noexcept { return m_published; }
    [[nodiscard]] bool failed() const noexcept { return m_tour.phase() == InspectionTour::Phase::Failed; }
    [[nodiscard]] const char* error() const noexcept { return m_error; }

    [[nodiscard]] bool beginCapture() noexcept {
        if (!m_tour.beginCapture()) return false;
        m_time.reset();
        m_submitted = false;
        m_retryWanted = false;
        return true;
    }
    void fail(const char* detail) noexcept {
        if (m_published) return;
        if (!failed()) m_error = detail;
        m_tour.fail();
    }
    void noteDrawTime(double seconds, float windSeconds) noexcept {
        if (m_tour.phase() == InspectionTour::Phase::Readback && !m_submitted) {
            m_time = seconds;
            m_windTime = windSeconds;
        }
    }
    void observe(vk::FrameOutcome outcome) noexcept {
        if (m_tour.phase() == InspectionTour::Phase::Readback && !m_submitted) {
            // A queued request can survive a skip. Drain its eventual readback
            // before retrying, rather than closing FrameLoop capture admission.
            // After submission, later interruptions cannot invalidate pixels
            // already recorded by that earlier, confirmed presentation.
            if (!vk::frameOutcomePresentationConfirmed(outcome)) m_retryWanted = true;
            if (vk::frameOutcomeSubmitted(outcome)) m_submitted = true;
        }
        m_tour.observe(outcome);
    }

    // The callback may execute during a later frame's preparation. It records
    // completion only: advancing here would credit the old camera to a new stop.
    void readback(const vk::CaptureOutcome& outcome) noexcept {
        if (m_tour.phase() != InspectionTour::Phase::Readback) return;
        if (outcome.status != vk::CaptureStatus::Completed || !outcome.submitted ||
            !m_time || !std::isfinite(*m_time) || *m_time < 0 ||
            !std::isfinite(m_windTime) || m_windTime < 0 ||
            outcome.workload.renderer == 0 || outcome.workload.sceneWidth == 0 ||
            outcome.workload.sceneHeight == 0 ||
            !outcome.workload.renderRecipe.known ||
            outcome.workload.renderRecipe.outputColorFormat != static_cast<std::uint32_t>(outcome.image.format)) {
            fail("tour readback failed or lacks recorded render inputs");
            return;
        }
        if (m_retryWanted) {
            auto& discarded = m_records[m_tour.stop()].discardedAttempts;
            if (discarded == std::numeric_limits<std::uint32_t>::max()) {
                fail("tour discarded-attempt counter exhausted");
                return;
            }
            ++discarded;
            m_tour.captureDiscarded();
            return;
        }
        // These are the review reader's wire domains, not GPU capability or
        // quality policy. Never publish labels its consumer cannot interpret.
        const auto& presentation = outcome.workload.renderRecipe.presentation;
        if (outcome.workload.views == 0 || outcome.workload.views > 2 ||
            (presentation.path != PresentationPath::HdrComposite &&
             presentation.path != PresentationPath::DirectForward) ||
            (presentation.samples != 1 && presentation.samples != 2 &&
             presentation.samples != 4 && presentation.samples != 8)) {
            fail("tour readback contains unsupported render labels");
            return;
        }
        // Only the committed front image establishes the tour's generation.
        // Discarded attempts carry no evidence; later accepted views must agree
        // before opening image output, matching the offline reader's contract.
        if (m_tour.stop() != 0 && outcome.workload.renderer != m_records.front().workload.renderer) {
            fail("tour readback belongs to a different renderer generation");
            return;
        }
        try {
            const auto plan = inspection_tour_detail::planPpm(
                outcome.image.width, outcome.image.height, m_imageBytes);
            if (!plan) {
                fail("tour image exceeds dimensions or remaining byte budget");
                return;
            }
            auto& record = m_records[m_tour.stop()];
            record.camera = camera();
            record.time = *m_time;
            record.windTime = m_windTime;
            record.width = outcome.image.width;
            record.height = outcome.image.height;
            record.workload = outcome.workload;
            const auto path = m_output / (std::string(label()) + ".ppm");
            if (!writePpm(path, outcome.image, *plan, record.bytes, record.hash)) {
                fail("tour image publication failed");
                return;
            }
            // Only a successfully published image spends budget. Discarded and
            // duplicate callbacks never reach this commit; failure is terminal.
            m_imageBytes += record.bytes;
            m_tour.captureCompleted(true);
        } catch (...) { fail("tour image publication failed"); }
    }

    void advance() noexcept {
        m_tour.advance();
        if (m_tour.phase() != InspectionTour::Phase::Complete || m_published) return;
        try {
            const bool studyCapture = !m_studyMetadata.empty();
            const auto pending = m_output / (studyCapture ? "capture.pending.tsv" : "tour.pending.tsv");
            inspection_tour_detail::PendingArtifactCleanup cleanup(pending);
            std::ofstream out(pending, std::ios::binary | std::ios::noreplace);
            if (!out) { fail("tour manifest staging already exists or cannot be created"); return; }
            cleanup.owned = true;
            out.imbue(std::locale::classic());
            out << (studyCapture ? "# proc2b.flow-realizations-capture.v1\n" : "# proc2b.inspection-tour.v2\n")
                << "# contentSha256\t" << m_content
                << m_studyMetadata
                << "\n# animate\t" << m_settings.animate << "\n# breathing\t" << m_settings.breathing
                << "\n# pulse\t" << m_settings.pulse << "\n# pulsePath\t" << (m_settings.pingPong ? "pingpong" : "loop")
                << "\n# intensity\t" << std::setprecision(9) << m_settings.intensity
                << "\n# speed\t" << m_settings.speed << "\n# windControl\t" << m_settings.wind
                << "\n# settleFrames\t" << m_settleFrames
                << "\nview\timage\trenderer\twidth\theight\tsceneWidth\tsceneHeight\tformat"
                   "\tqualityTier\tviews\tpath\tsamples\tfxaa\ttaa\tautoExposure"
                   "\trenderTime\twindUniformTime\teyeX\teyeY\teyeZ\ttargetX\ttargetY\ttargetZ\tbytes\tfnv1a64\tdiscardedAttempts\n";
            out << std::setprecision(17);
            const unsigned recordCount = studyCapture ? 1u : static_cast<unsigned>(m_records.size());
            for (unsigned i = 0; i < recordCount; ++i) {
                const auto& r = m_records[i];
                const auto name = InspectionViewControl(InspectionTour::views[i]).label();
                out << name << '\t' << name << ".ppm\t" << r.workload.renderer << '\t'
                    << r.width << '\t' << r.height << '\t' << r.workload.sceneWidth << '\t'
                    << r.workload.sceneHeight << '\t' << r.workload.renderRecipe.outputColorFormat << '\t'
                    << r.workload.qualityTier << '\t' << r.workload.views << '\t'
                    << static_cast<unsigned>(r.workload.renderRecipe.presentation.path) << '\t'
                    << r.workload.renderRecipe.presentation.samples << '\t'
                    << r.workload.renderRecipe.presentation.fxaa << '\t'
                    << r.workload.renderRecipe.presentation.taa << '\t'
                    << r.workload.renderRecipe.autoExposureEnabled << '\t'
                    << r.time << '\t' << r.windTime << '\t' << r.camera.eye.x << '\t' << r.camera.eye.y << '\t' << r.camera.eye.z << '\t'
                    << r.camera.target.x << '\t' << r.camera.target.y << '\t' << r.camera.target.z << '\t'
                    << r.bytes << '\t' << r.hash << '\t' << r.discardedAttempts << '\n';
            }
            out.close();
            if (!out) { fail("tour manifest write failed"); return; }
            // Same-directory hard linking publishes a closed complete artifact
            // exclusively. Unlike rename, it cannot replace a late destination.
            std::filesystem::create_hard_link(pending, m_output / (studyCapture ? "capture.tsv" : "tour.tsv"));
            m_published = true;
        } catch (...) { fail("tour manifest publication failed"); }
    }

private:
    static CameraArray prepareCameras(float floorY, float centerZ) {
        if (!std::isfinite(floorY) || !std::isfinite(centerZ))
            throw std::invalid_argument("tour camera frame must be finite");
        CameraArray cameras;
        const auto finite = [](const math::vec3& value) noexcept {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        };
        for (std::size_t i = 0; i < cameras.size(); ++i) {
            auto& camera = cameras[i];
            camera = InspectionViewControl(InspectionTour::views[i]).camera(0, floorY, centerZ);
            if (!finite(camera.eye) || !finite(camera.target) || !finite(camera.up))
                throw std::invalid_argument("tour camera endpoints must remain finite after placement");

            // A look-at basis needs both a view direction and an independent up
            // direction. Finite offsets alone do not preserve these differences
            // in float arithmetic. Reject before normalizing a singular basis.
            const auto forward = camera.target - camera.eye;
            const auto side = glm::cross(forward, camera.up);
            const float forwardSquared = glm::dot(forward, forward);
            const float sideSquared = glm::dot(side, side);
            if (!std::isfinite(forwardSquared) || forwardSquared <= 0 ||
                !std::isfinite(sideSquared) || sideSquared <= 0)
                throw std::invalid_argument("tour camera frame collapses its look-at basis");

            // Also admit the resulting translation terms, not just the axes.
            // This is cold preparation; every stop is checked before filesystem IO.
            const auto view = glm::lookAt(camera.eye, camera.target, camera.up);
            for (int column = 0; column < 4; ++column)
                for (int row = 0; row < 4; ++row)
                    if (!std::isfinite(view[column][row]))
                        throw std::invalid_argument("tour camera view matrix is not representable");
        }
        return cameras;
    }

    struct Record {
        Camera camera{};
        double time = 0;
        float windTime = 0;
        std::uint32_t width = 0, height = 0;
        vk::GpuTimingWorkload workload{};
        std::uint64_t bytes = 0, hash = 0;
        std::uint32_t discardedAttempts = 0;
    };
    static bool writePpm(const std::filesystem::path& target, const vk::CaptureResult& image,
                         const inspection_tour_detail::PpmPlan& plan,
                         std::uint64_t& bytes, std::uint64_t& hash) {
        if (!image.pixels) return false;
        const bool bgra = image.format == VK_FORMAT_B8G8R8A8_SRGB || image.format == VK_FORMAT_B8G8R8A8_UNORM;
        if (!bgra && image.format != VK_FORMAT_R8G8B8A8_SRGB && image.format != VK_FORMAT_R8G8B8A8_UNORM)
            return false;
        const std::string path = target.string(), pending = path + ".pending";
        inspection_tour_detail::PendingArtifactCleanup cleanup(pending);
        std::array<std::uint8_t, kInspectionTourMaxImageEdge * 3> row{};
        auto* file = std::fopen(pending.c_str(), "wbx");
        if (!file) return false;
        cleanup.owned = true;
        bytes = 0; hash = 14695981039346656037ull;
        const auto write = [&](const std::uint8_t* data, std::size_t count) {
            if (std::fwrite(data, 1, count, file) != count) return false;
            bytes += count;
            for (std::size_t i = 0; i < count; ++i) { hash ^= data[i]; hash *= 1099511628211ull; }
            return true;
        };
        bool ok = write(reinterpret_cast<const std::uint8_t*>(plan.header.data()), plan.headerBytes);
        for (unsigned y = 0; y < image.height && ok; ++y) {
            const auto* source = image.pixels + std::size_t(y) * image.width * 4;
            for (unsigned x = 0; x < image.width; ++x) {
                row[x * 3] = source[x * 4 + (bgra ? 2 : 0)];
                row[x * 3 + 1] = source[x * 4 + 1];
                row[x * 3 + 2] = source[x * 4 + (bgra ? 0 : 2)];
            }
            ok = write(row.data(), std::size_t(image.width) * 3);
        }
        ok = (std::fclose(file) == 0) && ok && bytes == plan.bytes;
        if (ok) {
            std::error_code error;
            std::filesystem::create_hard_link(cleanup.path, target, error);
            ok = !error;
        }
        return ok;
    }

    std::filesystem::path m_output;
    std::string m_content;
    InspectionTour m_tour;
    const unsigned m_settleFrames;
    const std::string m_studyMetadata;
    InspectionTourSettings m_settings;
    // One admitted value per authored stop, shared by host draw and readback facts.
    const CameraArray m_cameras;
    std::array<Record, InspectionTour::views.size()> m_records{};
    std::uint64_t m_imageBytes = 0;
    std::optional<double> m_time;
    float m_windTime = 0;
    bool m_submitted = false;
    bool m_retryWanted = false;
    bool m_published = false;
    const char* m_error = "inspection tour did not complete";
};

} // namespace mgfx::proc2b_showcase

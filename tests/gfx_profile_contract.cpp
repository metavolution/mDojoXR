#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <nlohmann/json.hpp>

#include "app/GfxProfileReport.h"
#include "app/SceneWorkloadIdentityJson.h"

namespace {
void expect(bool value, const char* message) {
    if (!value) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
mgfx::vk::FrameTimingSample sample(std::uint64_t submission) {
    mgfx::vk::FrameTimingSample out{};
    out.attempted = true;
    out.submitted = true;
    out.gpuTimingStatus = mgfx::vk::GpuTimingStatus::Ready;
    out.retiredGpu = {
        .identity = {.workload = {1, 3, 2, 1050, 1125}, .submission = submission,
                     .presentation = 2, .slot = static_cast<std::uint32_t>(submission % 3),
                     .width = 1400, .height = 1500},
        .retired = true, .available = true, .seconds = 0.006,
        .renderCoverage = {true, 2},
    };
    return out;
}

void checkGuideProfiles(const std::filesystem::path& root) {
    using namespace mdojo;
    using namespace mgfx::vk;
    GfxProfileWindow window; window.configure(GfxProfileMode::Room01);
    GpuTimingSlot slot;
    for (std::uint64_t n = 1; n <= 1080; ++n) {
        auto timing = sample(n);
        const auto phase = n <= 180 ? 3u : static_cast<unsigned>((n - 181) % 6);
        const GpuGuideDrawRecording guide = phase < 4 ? GpuGuideDrawRecording{true, 2, phase}
            : phase == 4 ? GpuGuideDrawRecording{true, 1, 1} : GpuGuideDrawRecording{};
        expect(slot.accept(timing.retiredGpu.identity, 0, {true, 2}, {}, guide), "guide profile accept");
        timing.retiredGpu = slot.retire(phase != 2, 0, 6000000, {64, 1.0});
        window.observe(timing, 1);
        if (n == 180) expect(window.guideRecordings().knownSamples == 0, "warmup counted guide");
        if (n == 181) {
            timing.retiredGpu.guideDrawRecording = {true, 2, 3};
            window.observe(timing, 1);
            expect(window.measured() == 1 && window.guideRecordings().allViewsSamples == 0,
                   "duplicate altered guide counts");
        }
    }
    const auto& counts = window.guideRecordings();
    expect(window.measured() == 900 && counts.knownSamples == 600 &&
           counts.recordedViewSamples[0] == 300 && counts.recordedViewSamples[1] == 300 &&
           counts.allViewsSamples == 150 && window.unavailable() == 150,
           "guide measured counts or timestamp independence incorrect");
    GfxProfileWindow mono; mono.configure(GfxProfileMode::Room01);
    for (std::uint64_t n = 1; n <= 1080; ++n) {
        auto timing = sample(n);
        timing.retiredGpu.identity.workload.views = 1;
        timing.retiredGpu.renderCoverage = {true, 1};
        timing.retiredGpu.guideDrawRecording = {true, 1, static_cast<std::uint32_t>(n % 2)};
        mono.observe(timing, 1);
    }
    expect(mono.guideRecordings().knownSamples == 900 &&
           mono.guideRecordings().recordedViewSamples[0] == 450 &&
           mono.guideRecordings().recordedViewSamples[1] == 0 &&
           mono.guideRecordings().allViewsSamples == 450,
           "mono guide observations lost known-zero or all-view semantics");
    GfxProfileMetadata metadata; metadata.platform = "cpu-contract"; metadata.gpu = "fixture";
    metadata.graphicsProfile = "mobile"; metadata.graphicsDetail = "high";
    metadata.styleSha256 = std::string(64, 'a'); metadata.roomState = metadata.saberState = "adopted";
    const auto report = nlohmann::json::parse(makeGfxProfileReport(window, metadata));
    const auto& guide = report.at("guideDrawRecording");
    expect(guide["knownSamples"] == 600 && guide["unknownSamples"] == 300 &&
           guide["recordedViewSamples"] == nlohmann::json::array({300, 300}) &&
           guide["allViewsSamples"] == 150, "guide report counts differ from retired evidence");
    expect(publishGfxProfileReport((root / "guide-recording.json").string(), window, metadata),
           "guide profile publication failed");
}

void checkPassSelectionProfiles(const std::filesystem::path& root) {
    using namespace mdojo;
    using namespace mgfx::vk;
    const GpuFramePassSelection raster{true, true, true, true, true, true};
    const GpuFramePassSelection layout{true, true, false, false, false, false};
    const GpuFramePassSelection invalid{true, false, true, true, true, true};
    GfxProfileMetadata metadata;
    metadata.platform = "cpu-contract";
    metadata.gpu = "fixture";
    metadata.graphicsProfile = "mobile";
    metadata.graphicsDetail = "high";
    metadata.styleSha256 = std::string(64, 'a');
    metadata.roomState = metadata.saberState = "adopted";

    // Use the real slot as the producer of copied receipts; no native submission
    // or GPU execution is implied by these synthetic timestamp ticks.
    GpuTimingSlot slot;
    const auto receipt = [&](std::uint64_t n, GpuFramePassSelection selection,
                             bool available = true) {
        auto timing = sample(n);
        expect(slot.accept(timing.retiredGpu.identity, 0, {true, 2}, selection),
               "selection profile slot acceptance");
        timing.retiredGpu = slot.retire(available, 0, 6000000, {64, 1.0});
        return timing;
    };
    GfxProfileWindow mixed, unknown, known;
    for (auto* window : {&mixed, &unknown, &known}) window->configure(GfxProfileMode::Room01);
    for (std::uint64_t n = 1; n <= 1080; ++n) {
        const auto phase = n <= 180 ? 0u : static_cast<unsigned>((n - 181) % 4);
        const auto selection = phase == 0 ? raster : phase == 1 ? layout :
                               phase == 2 ? GpuFramePassSelection{} : invalid;
        mixed.observe(receipt(n, selection, phase != 1), 1);
        unknown.observe(receipt(n, {}), 1);
        known.observe(receipt(n, raster), 1);
        if (n == 180) {
            expect(mixed.measured() == 0 && mixed.passSelections().knownSamples == 0 &&
                       !nlohmann::json::parse(makeGfxProfileReport(mixed, metadata))
                            .contains("framePassSelections"),
                   "warmup contributed pass-selection evidence");
        }
        if (n == 181) {
            // Copied old/duplicate receipts with different observations cannot
            // rewrite the already accepted measurement.
            mixed.observe(receipt(n, layout), 1);
            mixed.observe(receipt(n - 1, layout), 1);
            expect(mixed.measured() == 1 && mixed.passSelections().shadowRasterSamples == 1 &&
                       mixed.passSelections().shadowLayoutOnlySamples == 0,
                   "duplicate/old selections counted or relabeled a measured receipt");
        }
    }
    const auto report = nlohmann::json::parse(makeGfxProfileReport(mixed, metadata));
    const auto& counts = report["framePassSelections"];
    expect(mixed.status() == GfxProfileStatus::Complete && mixed.measured() == 900 &&
               mixed.unavailable() == 225 && !mixed.completeWithAvailableSamples() &&
               counts["knownSamples"] == 450 && counts["unknownSamples"] == 450 &&
               counts["shadowCasterSamples"] == 225 && counts["shadowRasterSamples"] == 225 &&
               counts["shadowLayoutOnlySamples"] == 225 && counts["translucentSamples"] == 225 &&
               counts["genericCullingSamples"] == 225,
           "measured selection coverage/unknown/timestamp independence failed");
    expect(unknown.completeWithAvailableSamples() && known.completeWithAvailableSamples() &&
               unknown.identity().workload == known.identity().workload,
           "optional selections changed timing acceptance or workload identity");
    expect(publishGfxProfileReport((root / "pass-selections-mixed.json").string(), mixed, metadata) &&
               publishGfxProfileReport((root / "pass-selections-unknown.json").string(), unknown, metadata) &&
               publishGfxProfileReport((root / "pass-selections-known.json").string(), known, metadata),
           "pass-selection producer report publication");

    mixed.observe(receipt(1081, layout), 99);
    expect(mixed.passSelections().knownSamples == 450 && mixed.measured() == 900,
           "completed selection cohort mutated");
    for (unsigned failure = 0; failure < 3; ++failure) {
        mixed.configure(GfxProfileMode::Room01);
        expect(mixed.passSelections().knownSamples == 0 && mixed.measured() == 0,
               "configure retained prior selection counts");
        for (std::uint64_t n = 1; n <= 181; ++n) mixed.observe(receipt(n, raster), 1);
        auto changed = receipt(failure == 0 ? 183 : 182, layout);
        if (failure == 1) ++changed.retiredGpu.identity.workload.renderer;
        if (failure == 2) changed.retiredGpu.renderCoverage = {true, 1};
        mixed.observe(changed, 1);
        expect(mixed.status() == GfxProfileStatus::Invalidated && mixed.measured() == 1 &&
                   mixed.passSelections().knownSamples == 1 &&
                   mixed.passSelections().shadowLayoutOnlySamples == 0,
               "gap/cohort/incomplete-view receipt entered selection counts");
    }

    GfxProfileSeries series;
    series.configure(2);
    for (std::uint64_t n = 1; n <= 2160; ++n) {
        series.observe(receipt(n, n <= 1080 ? raster : layout), 1);
        if (n == 1080) {
            series.observe(receipt(n, layout), 1);
            expect(series.window(1).warmed() == 0 &&
                       series.window(1).passSelections().knownSamples == 0,
                   "duplicate crossed selection series boundary");
        }
    }
    const auto seriesReport = nlohmann::json::parse(
        makeGfxProfileReport(series.window(0), metadata, &series));
    expect(series.complete() && series.window(0).passSelections().shadowRasterSamples == 900 &&
               series.window(1).passSelections().shadowLayoutOnlySamples == 900 &&
               series.window(1).passSelections().shadowRasterSamples == 0 &&
               seriesReport["series"]["windows"][0]["framePassSelections"]["shadowRasterSamples"] == 900 &&
               seriesReport["series"]["windows"][1]["framePassSelections"]["shadowLayoutOnlySamples"] == 900,
           "series pooled or omitted individual selection cohorts");
    expect(publishGfxProfileReport((root / "pass-selections-series.json").string(),
                                  series.window(0), metadata, &series),
           "selection series publication");
    series.configure(2);
    expect(series.completed() == 0 && series.window(0).passSelections().knownSamples == 0,
           "series configure retained selection counts");
}
}

int main(int argc, char** argv) {
    using namespace mdojo;
    using namespace mgfx::vk;
    // Empty XR submissions can have valid timestamps. They never start a
    // window; losing views after admission must not silently select a cohort.
    for (const GpuRenderCoverage coverage : {GpuRenderCoverage{}, {true, 0}, {true, 1}}) {
        GfxProfileWindow window;
        window.configure(GfxProfileMode::Room01);
        GfxProfileSeries series;
        series.configure(2);
        for (std::uint64_t i = 1; i <= 1200; ++i) {
            auto empty = sample(i);
            empty.retiredGpu.renderCoverage = coverage;
            window.observe(empty, 1);
            series.observe(empty, 1);
        }
        expect(window.status() == GfxProfileStatus::Waiting && window.warmed() == 0 &&
                   window.lastSubmission() == 0 && !series.terminal(),
               "empty startup became profiling evidence");
        const auto waiting = nlohmann::json::parse(makeGfxProfileReport(window, {}));
        expect(waiting["identity"].is_null() && waiting["metrics"].is_null() &&
                   waiting["renderedSamples"] == 0, "waiting report invented view work");
        for (std::uint64_t i = 1201; i <= 2280; ++i) {
            window.observe(sample(i), 1);
            series.observe(sample(i), 1);
        }
        expect(window.completeWithAvailableSamples() && series.completed() == 1 &&
                   window.firstMeasuredSubmission() == 1381, "valid views failed after startup wait");
        const auto report = nlohmann::json::parse(makeGfxProfileReport(window, {}));
        expect(report["renderCoverageSchema"] == "complete-view-family-v1" &&
                   report["renderedSamples"] == 1080, "view coverage report count");
        auto empty = sample(2281);
        empty.retiredGpu.renderCoverage = coverage;
        series.observe(empty, 1);
        expect(series.terminal() && !series.complete() &&
                   std::string_view(series.reason()) == "incomplete-render-views",
               "missing views crossed series boundary");
        window.observe(empty, 1);
        expect(window.completeWithAvailableSamples(), "later empty frame rewrote completed window");
        for (std::uint64_t validFrames : {1u, 180u, 181u}) {
            window.configure(GfxProfileMode::Room01);
            for (std::uint64_t i = 1; i <= validFrames; ++i) window.observe(sample(i), 1);
            empty = sample(validFrames);
            empty.retiredGpu.renderCoverage = coverage;
            window.observe(empty, 1);
            expect(window.active(), "duplicate empty receipt invalidated window");
            ++empty.retiredGpu.identity.submission;
            window.observe(empty, 1);
            expect(window.status() == GfxProfileStatus::Invalidated &&
                       window.lastSubmission() == validFrames &&
                       std::string_view(window.reason()) == "incomplete-render-views",
                   "missing views accepted during active window");
        }
    }
    for (const bool stereoComplete : {false, true}) {
        GfxProfileWindow bloomWindow;
        bloomWindow.configure(GfxProfileMode::Room01);
        for (std::uint64_t i = 1; i <= 1080; ++i) {
            auto timing = sample(i);
            timing.retiredGpu.bloom.availableMask = stereoComplete ? 3u : 1u;
            timing.retiredGpu.bloom.seconds = {0.001, 0.002};
            bloomWindow.observe(timing, 1);
        }
        expect(bloomWindow.durations().frames() == 900, "bloom invalidated whole frame");
        expect(bloomWindow.bloomSamples() == (stereoComplete ? 900u : 0u), "bloom coverage count");
        const auto report = nlohmann::json::parse(makeGfxProfileReport(bloomWindow, {}));
        expect(report["metrics"].contains("bloomMs") == stereoComplete, "missing bloom fabricated zero");
        if (stereoComplete) expect(std::abs(bloomWindow.averageBloomMs() - 3.0) < 1e-9, "bloom sum");
    }
    {
        GfxProfileSeries series;
        series.configure(2);
        for (std::uint64_t i = 1; i <= 1080; ++i) series.observe(sample(i), 1);
        expect(series.completed() == 1 && !series.complete(), "series first rollover");
        series.observe(sample(1080), 1);
        expect(series.window(1).lastSubmission() == 0, "duplicate entered next window");
        for (std::uint64_t i = 1081; i <= 2160; ++i) series.observe(sample(i), 1);
        expect(series.complete() && series.completed() == 2, "series did not complete");
        expect(series.window(1).firstMeasuredSubmission() == 1261, "series lost warmup boundary");
        const auto report = nlohmann::json::parse(makeGfxProfileReport(series.window(0), {}, &series));
        expect(report["series"]["windows"].size() == 2, "series report dropped window");
        series.interrupt();
        expect(series.complete(), "post-window interrupt invalidated completed evidence");
        for (int failure = 0; failure < 4; ++failure) {
            series.configure(2);
            for (std::uint64_t i = 1; i <= 1080; ++i) series.observe(sample(i), 1);
            auto next = sample(failure == 0 ? 1082 : 1081);
            if (failure == 1) next.retiredGpu.identity.workload.sceneWidth++;
            if (failure == 2) next.submitted = false;
            series.observe(next, failure == 3 ? 2 : 1);
            expect(series.terminal() && !series.complete(), "series boundary failure accepted");
        }
        series.configure(2); series.observe(sample(1), 1); series.finish();
        expect(series.terminal() && !series.complete(), "partial series accepted");
        series.configure(41); expect(series.terminal(), "unbounded series accepted");
        series.configure(40);
        series.interrupt();
        expect(!series.terminal(), "startup without samples invalidated series");
        for (std::uint64_t i = 1; i <= 43200; ++i) series.observe(sample(i), 1);
        expect(series.complete() && series.completed() == 40, "maximum bounded series failed");
        series.configure(5);
        for (std::uint64_t i = 1; i <= 5400; ++i) series.observe(sample(i), 1);
        expect(series.complete() && series.completed() == 5, "one-minute series failed");
        series.configure(1); expect(!series.enabled(), "short mode enabled series");
        expect(questProfileSteps(2) == 2280 && questProfileSteps(5) == 5520 && questProfileSteps(40) == 43320,
               "series termination bounds changed");
    }
    // Optional resources can be adopted yet excluded by the room fallback
    // branch. Report both facts rather than claiming that they were drawn.
    for (bool room : {false, true}) {
        for (bool optional : {false, true}) {
            auto facts = makeSceneAdoptionFacts(
                "forest-lichtung", true, room, false, optional, false);
            facts.forestRecipe = forest::ForestRecipeIdentity{
                .seed = 42, .terrainGridX = 72, .terrainGridZ = 80,
                .textureEdge = 64, .petals = 192, .sunbeams = true};
            GfxProfileMetadata metadata;
            metadata.sceneIdentity = adoptedSceneWorkloadIdentity(
                facts, forest::astra::AstraRenderBudget{});
            GfxProfileWindow waiting;
            waiting.configure(GfxProfileMode::Room01);
            const auto json = nlohmann::json::parse(makeGfxProfileReport(waiting, metadata));
            const auto& scene = json["metadata"]["scene"];
            expect(scene["room"] == "forest-lichtung" &&
                       scene["recipe"]["seed"] == 42 &&
                       scene["recipe"]["generatorRevision"] == 7 &&
                       scene["recipe"]["budget"]["petals"] == 192 &&
                       scene["recipe"]["budget"]["terrainGridX"] == 72 &&
                       scene["recipe"]["features"]["sunbeams"] == true &&
                       scene["recipe"]["features"]["backdrop"] == false,
                   "original forest recipe lost or replaced by Astra demand");
            expect(scene["adoption"]["roomAdopted"] == room &&
                   scene["adoption"]["petalsAdopted"] == optional &&
                   scene["adoption"]["petalsDrawEligible"] == (room && optional),
                   "optional adoption confused with draw eligibility");
            expect(scene["adoption"]["effectiveRoom"] ==
                       (room ? "forest-lichtung" : "deck-fallback"),
                   "forest fallback identity incorrect");
        }
    }
    for (const std::string room : {"room01", "room01s"}) {
        const auto shell = makeSceneAdoptionFacts(room, false, false, true, false, false);
        expect(!shell.roomAdopted && shell.effectiveRoom == "procedural-shell" &&
                   !shell.requestedProceduralUri,
               "imported room shell fallback attributed to the requested room");
        const auto adopted = makeSceneAdoptionFacts(room, false, true, true, false, false);
        expect(adopted.roomAdopted && adopted.effectiveRoom == room,
               "adopted imported room lost its identity when a shell exists");
    }
    for (bool shellAdopted : {false, true}) {
        for (const std::string uri : {
                 "procedural://dojo-room?seed=42&accentEmission=0.5",
                 "procedural://dojo-room?seed=42&accentEmission=2"}) {
            auto facts = makeSceneAdoptionFacts(
                "procedural-room01", false, false, shellAdopted, false, false, uri);
            GfxProfileMetadata metadata;
            metadata.sceneIdentity = adoptedSceneWorkloadIdentity(std::move(facts), {});
            GfxProfileWindow waiting;
            waiting.configure(GfxProfileMode::Room01);
            const auto report = nlohmann::json::parse(makeGfxProfileReport(waiting, metadata));
            const auto completionScene = sceneWorkloadIdentityJson(metadata.sceneIdentity);
            expect(report["metadata"]["scene"] == completionScene,
                   "profile and completion scene projections disagree");
            const auto& adoption = report["metadata"]["scene"]["adoption"];
            expect(adoption["requestedProceduralUri"] == uri &&
                       adoption["roomAdopted"] == shellAdopted &&
                       adoption["effectiveRoom"] ==
                           (shellAdopted ? "procedural-room01" : "deck-fallback"),
                   "procedural request identity or fallback attribution lost");
        }
    }
    const auto unrelated = makeSceneAdoptionFacts(
        "room01", false, false, true, false, false, "procedural://dojo-room?accentEmission=2");
    expect(!unrelated.requestedProceduralUri, "non-procedural room acquired procedural URI evidence");
    const auto astra = adoptedSceneWorkloadIdentity(
        makeSceneAdoptionFacts("forest-astra", true, true, false, false, false),
        forest::astra::AstraRenderBudget{});
    expect(astra.astraBudget.has_value() && astra.adoption->roomAdopted &&
           !astra.adoption->blossomsDrawEligible, "partial Astra adoption lost");
    GfxProfileMode mode = GfxProfileMode::Off;
    expect(!parseGfxProfileMode("ROOM01", mode) && mode == GfxProfileMode::Off,
           "invalid token enabled diagnostics");
    expect(parseGfxProfileMode("room01", mode) && mode == GfxProfileMode::Room01,
           "valid opt-in rejected");
    expect(!parseGfxProfileMode("true", mode) && mode == GfxProfileMode::Room01,
           "invalid override changed previous choice");
    expect(parseGfxProfileMode("off", mode) && mode == GfxProfileMode::Off,
           "explicit off rejected");

    GfxProfileWindow disabled;
    disabled.observe(sample(1), 1); disabled.interrupt(); disabled.finish();
    expect(!disabled.enabled() && disabled.measured() == 0, "default-on profile");
    expect(!disabled.completeWithAvailableSamples(), "disabled window permits diagnostic readback");
    GfxProfileWindow profile;
    profile.configure(GfxProfileMode::Room01);
    profile.interrupt(); // OpenXR can be idle before the first rendering frame.
    expect(profile.active() && profile.status() == GfxProfileStatus::Waiting,
           "pre-first-frame idle invalidated window");
    for (std::uint64_t n = 1; n <= 180; ++n) profile.observe(sample(n), 7);
    expect(profile.warmed() == 180 && profile.measured() == 0,
           "warm-up entered measured distribution");
    profile.observe(sample(180), 7); profile.observe(sample(179), 7);
    expect(profile.warmed() == 180, "duplicate or old receipt counted");
    auto validZero = sample(181); validZero.retiredGpu.seconds = 0;
    profile.observe(validZero, 7);
    auto missing = sample(182); missing.retiredGpu.available = false;
    profile.observe(missing, 7);
    auto invalid = sample(183);
    invalid.retiredGpu.seconds = std::numeric_limits<double>::quiet_NaN();
    profile.observe(invalid, 7);
    for (std::uint64_t n = 184; n <= 1080; ++n) profile.observe(sample(n), 7);
    expect(profile.status() == GfxProfileStatus::Complete && profile.measured() == 900 &&
           profile.unavailable() == 2 && profile.durations().frames() == 898 &&
           profile.firstMeasuredSubmission() == 181 && profile.lastSubmission() == 1080,
           "measurement boundary/count attribution failed");
    profile.observe(sample(1081), 99); profile.workloadChanged(); profile.finish();
    expect(!profile.completeWithAvailableSamples(), "missing durations permit diagnostic readback");
    expect(profile.status() == GfxProfileStatus::Complete && profile.measured() == 900,
           "completed window was overwritten by later gameplay");

    for (unsigned change = 0; change < 10; ++change) {
        GfxProfileWindow window; window.configure(GfxProfileMode::Room01);
        window.observe(sample(1), 7);
        auto changed = sample(2); auto& id = changed.retiredGpu.identity;
        std::uint64_t device = 7;
        switch (change) {
            case 0: device = 8; break;
            case 1: ++id.workload.renderer; break;
            case 2: ++id.workload.qualityTier; break;
            case 3: ++id.workload.views; break;
            case 4: ++id.presentation; break;
            case 5: ++id.width; break;
            case 6: ++id.height; break;
            case 7: ++id.submission; break;
            case 8: ++id.workload.sceneWidth; break;
            case 9: ++id.workload.sceneHeight; break;
        }
        window.observe(changed, device);
        expect(window.status() == GfxProfileStatus::Invalidated,
               "different workload/gapped sample entered window");
    }
    GfxProfileWindow unknownScene; unknownScene.configure(GfxProfileMode::Room01);
    auto unknown = sample(1);
    unknown.retiredGpu.identity.workload.sceneWidth = 0;
    unknown.retiredGpu.identity.workload.sceneHeight = 0;
    unknownScene.observe(unknown, 7);
    expect(nlohmann::json::parse(makeGfxProfileReport(unknownScene, {}))
               ["identity"]["sceneExtent"].is_null(),
           "unknown scene extent inferred from output");
    GfxProfileWindow interrupted; interrupted.configure(GfxProfileMode::Room01);
    interrupted.observe(sample(1), 7); interrupted.interrupt();
    expect(interrupted.status() == GfxProfileStatus::Invalidated, "suspension mixed windows");
    GfxProfileWindow replaced; replaced.configure(GfxProfileMode::Room01);
    replaced.workloadChanged();
    expect(replaced.status() == GfxProfileStatus::Invalidated,
           "startup metadata survived changed generation before first retirement");
    GfxProfileWindow early; early.configure(GfxProfileMode::Room01);
    early.observe(sample(1), 7); early.finish();
    expect(early.status() == GfxProfileStatus::Incomplete, "early exit reported success");
    GfxProfileWindow unavailable; unavailable.configure(GfxProfileMode::Room01);
    auto unsupported = sample(1); unsupported.gpuTimingStatus = GpuTimingStatus::Unsupported;
    unavailable.observe(unsupported, 7);
    expect(unavailable.status() == GfxProfileStatus::Unavailable && unavailable.measured() == 0,
           "unsupported capability contributed zero duration");
    GfxProfileWindow noDurations; noDurations.configure(GfxProfileMode::Room01);
    for (std::uint64_t n = 1; n <= 1080; ++n) {
        auto s = sample(n); s.retiredGpu.available = false; noDurations.observe(s, 7);
    }
    expect(noDurations.measured() == 900 && noDurations.unavailable() == 900 &&
           noDurations.durations().frames() == 0, "unavailable samples became zeros");
    GfxProfileWindow captureWindow;
    captureWindow.configure(GfxProfileMode::Room01);
    for (std::uint64_t n = 1; n < 1080; ++n) {
        captureWindow.observe(sample(n), 7);
        expect(!captureWindow.completeWithAvailableSamples(),
               "unretired final GPU sample permits diagnostic readback");
    }
    captureWindow.observe(sample(1080), 7);
    expect(captureWindow.completeWithAvailableSamples(),
           "fully retired available window withholds diagnostic readback");

    GfxProfileMetadata metadata{};
    {
        auto sceneMetadata = metadata;
        sceneMetadata.sceneIdentity = {"forest-astra", forest::astra::AstraRenderBudget{}};
        const auto sceneReport = nlohmann::json::parse(makeGfxProfileReport(profile,sceneMetadata));
        const auto scene = sceneReport["metadata"]["scene"];
        expect(scene["room"]=="forest-astra" && scene["recipe"]["seed"]==20831 &&
               scene["recipe"]["generatorRevision"]==5 &&
               scene["recipe"]["budget"]["maxTrees"]==30 &&
               scene["recipe"]["budget"].size()==11,"native Astra identity serialization");
        sceneMetadata.sceneIdentity = {"room01",std::nullopt};
        const auto defaultReport = nlohmann::json::parse(makeGfxProfileReport(profile,sceneMetadata));
        expect(defaultReport["metadata"]["scene"]["recipe"].is_null(),"Room01 has no procedural recipe");
    }
    metadata.platform = "test"; metadata.gpu = "GPU \"quoted\"\nnext";
    const auto report = nlohmann::json::parse(makeGfxProfileReport(profile, metadata));
    expect(report["metadata"]["gpu"] == metadata.gpu && report["measurementObserved"] == 900 &&
           report["identity"]["deviceGeneration"] == 7 && report["metrics"].is_object(),
           "JSON metadata escaping/identity failed");
    expect(report["identity"]["sceneExtent"]["width"] == 1050 &&
           report["identity"]["sceneExtent"]["height"] == 1125 &&
           report["identity"]["width"] == 1400,
           "scene extent lost or confused with output extent");
    expect(report["stageSamples"] == 0 && !report["metrics"].contains("stagesMs"),
           "whole-frame-only observations fabricated stage timings");
    const auto unavailableReport =
        nlohmann::json::parse(makeGfxProfileReport(noDurations, metadata));
    expect(unavailableReport["metrics"].is_null() && unavailableReport["stageSamples"] == 0,
           "empty metrics fabricated performance");
    expect(makeGfxProfileReport(profile, metadata).size() < 3500,
           "normal compact report exceeds Android logcat envelope");
    expect(!report["metadata"].contains("automationRunToken") &&
           !report["metadata"].contains("automationOutputDirectory"),
           "ordinary profile gained required diagnostic identity");
    auto diagnostic = metadata;
    diagnostic.platform = "quest-openxr-synthetic-render-test";
    diagnostic.automationRunToken = "0123456789abcdef0123456789abcdef";
    const auto correlated = nlohmann::json::parse(makeGfxProfileReport(profile, diagnostic));
    expect(correlated["metadata"]["automationRunToken"] == diagnostic.automationRunToken &&
           correlated["metadata"]["automationOutputDirectory"] == "automation/" + diagnostic.automationRunToken,
           "native terminal profile lost launch identity or namespace");
    diagnostic.automationRunToken = "../invalid";
    bool rejectedToken = false;
    try { (void)makeGfxProfileReport(profile, diagnostic); }
    catch (const std::runtime_error&) { rejectedToken = true; }
    expect(rejectedToken, "invalid diagnostic token reached profile publication");
    diagnostic.automationRunToken = "0123456789abcdef0123456789abcdef";
    diagnostic.platform = "desktop";
    bool rejectedPlatform = false;
    try { (void)makeGfxProfileReport(profile, diagnostic); }
    catch (const std::runtime_error&) { rejectedPlatform = true; }
    expect(rejectedPlatform, "ordinary platform acquired diagnostic launch authority");

    expect(argc == 2, "test requires repository-local output directory");
    const auto root = std::filesystem::path(argv[1]);
    std::filesystem::create_directories(root);
    checkGuideProfiles(root);
    checkPassSelectionProfiles(root);
    const auto path = root / "report.json";
    expect(publishGfxProfileReport(path.string(), profile, metadata), "report publish failed");
    std::ifstream file(path); nlohmann::json stored; file >> stored;
    expect(stored == report && !std::filesystem::exists(path.string() + ".tmp"),
           "atomic report differs or leaves temporary file");
    const auto blocker = root / "blocker";
    { std::ofstream out(blocker); out << "file"; }
    bool attempted = false, published = true;
    publishTerminalGfxProfileReport((blocker / "report.json").string(), profile,
                                   metadata, attempted, published);
    expect(attempted && !published && profile.status() == GfxProfileStatus::Complete,
           "publication failure rewrote measurement status");
    publishTerminalGfxProfileReport(path.string(), profile, metadata, attempted, published);
    expect(!published, "failed terminal IO retried during normal frames");

    // Verify 4-stage GPU breakdown accumulation and desktop scripted workload provenance.
    {
        GfxProfileWindow stageWindow;
        stageWindow.configure(GfxProfileMode::Room01);
        GfxProfileWindow partialStages;
        partialStages.configure(GfxProfileMode::Room01);
        for (std::uint64_t n = 1; n <= 1080; ++n) {
            auto s = sample(n);
            s.retiredGpu.stages.available = true;
            s.retiredGpu.stages.shadowAndGlobalSeconds = 0.001;
            s.retiredGpu.stages.sceneAndViewPostSeconds = 0.003;
            s.retiredGpu.stages.exposureSeconds = 0.0005;
            s.retiredGpu.stages.compositionAndHudSeconds = 0.0015;
            stageWindow.observe(s, 7);
            // Warm-up stages, invalid stages and missing stages cannot inflate
            // the one measured stage set's coverage or change its averages.
            s.retiredGpu.stages.available = n <= 183;
            if (n == 182) {
                s.retiredGpu.stages.exposureSeconds =
                    std::numeric_limits<double>::quiet_NaN();
            } else if (n == 183) {
                s.retiredGpu.stages.exposureSeconds = -0.001;
            }
            partialStages.observe(s, 7);
        }
        expect(stageWindow.completeWithAvailableSamples() &&
               stageWindow.stageSamples() == 900,
               "stage-attributed profile window failed to accumulate 900 stage samples");
        auto desktopMeta = metadata;
        desktopMeta.platform = "desktop-wsi";
        desktopMeta.desktopWorkloadControl = "scripted-desktop-basic-demo-v1";
        const auto stageReport =
            nlohmann::json::parse(makeGfxProfileReport(stageWindow, desktopMeta));
        expect(stageReport["workloadControl"] == "scripted-desktop-basic-demo-v1",
               "desktop scripted workload control did not propagate to report");
        expect(stageReport["stageSamples"] == 900 && stageReport["metrics"].contains("stagesMs") &&
               std::abs(stageReport["metrics"]["stagesMs"]["shadowsAndGlobal"].get<double>() - 1.0) < 1e-6 &&
               std::abs(stageReport["metrics"]["stagesMs"]["sceneAndViewPost"].get<double>() - 3.0) < 1e-6 &&
               std::abs(stageReport["metrics"]["stagesMs"]["exposure"].get<double>() - 0.5) < 1e-6 &&
               std::abs(stageReport["metrics"]["stagesMs"]["compositionAndHud"].get<double>() - 1.5) < 1e-6,
               "4-stage GPU durations in stagesMs did not match expected ms averages");
        const auto partialReport =
            nlohmann::json::parse(makeGfxProfileReport(partialStages, desktopMeta));
        expect(partialStages.completeWithAvailableSamples() &&
               partialReport["available"] == 900 && partialReport["stageSamples"] == 1 &&
               partialReport["metrics"]["averageMs"] == stageReport["metrics"]["averageMs"],
               "partial stage coverage lost its denominator or altered whole-frame acceptance");
        for (const char* key : {"shadowsAndGlobal", "sceneAndViewPost", "exposure", "compositionAndHud"}) {
            expect(std::abs(partialReport["metrics"]["stagesMs"][key].get<double>() -
                            stageReport["metrics"]["stagesMs"][key].get<double>()) < 1e-6,
                   "invalid or missing stage samples polluted partial averages");
        }
        expect(makeGfxProfileReport(stageWindow, desktopMeta).size() < 3500,
               "stage-attributed compact report exceeds logcat envelope");
    }

    {
        GpuTimingRenderRecipe direct{
            .known = true,
            .presentation = {.path = mgfx::PresentationPath::DirectForward, .samples = 2,
                             .requestedPath = mgfx::PresentationPath::DirectForward,
                             .requestedSamples = 2},
            .sceneColorFormat = VK_FORMAT_R8G8B8A8_SRGB,
            .sceneDepthFormat = VK_FORMAT_D32_SFLOAT,
            .outputColorFormat = VK_FORMAT_R8G8B8A8_SRGB,
        };
        GfxProfileWindow directWindow;
        directWindow.configure(GfxProfileMode::Room01);
        GfxProfileSeries directSeries; directSeries.configure(2);
        for (std::uint64_t n = 1; n <= 1080; ++n) {
            auto s = sample(n);
            s.retiredGpu.identity.workload.renderRecipe = direct;
            s.retiredGpu.identity.workload.sceneWidth = s.retiredGpu.identity.width;
            s.retiredGpu.identity.workload.sceneHeight = s.retiredGpu.identity.height;
            s.retiredGpu.stages = {true, 0.001, 0.004, 0, 0.0005};
            // Even a malformed optional observation must not claim inactive bloom.
            s.retiredGpu.bloom.availableMask = 3;
            s.retiredGpu.bloom.seconds = {0.001, 0.001};
            directWindow.observe(s, 7); directSeries.observe(s, 7);
        }
        const auto directReport = nlohmann::json::parse(makeGfxProfileReport(directWindow, metadata));
        expect(directReport["stageLayout"] == "direct-scene-hud-resolve-v1" &&
                   directReport["renderRecipeSchema"] == "accepted-render-recipe-v1" &&
                   directReport["identity"]["renderRecipe"]["presentation"]["samples"] == 2 &&
                   directReport["metadata"]["presentationPlan"]["effectivePath"] == "direct" &&
                   directReport["bloomSamples"] == 0 && !directReport["metrics"].contains("bloomMs"),
               "retired direct recipe not authoritative or inactive bloom became measured zero");
        const auto stages = directReport["metrics"]["stagesMs"];
        expect(stages.size() == 3 && stages.contains("sceneAndHudResolve") &&
                   stages.contains("transportTransitions") && !stages.contains("exposure") &&
                   !stages.contains("compositionAndHud") && !stages.contains("sceneAndViewPost"),
               "direct stages mislabeled as composite post/HUD work");
        auto stale = metadata; stale.presentationPlan = mgfx::PresentationPathPlan{};
        bool rejected = false;
        try { (void)makeGfxProfileReport(directWindow, stale); }
        catch (const std::runtime_error&) { rejected = true; }
        expect(rejected, "current metadata relabeled a completed retired recipe");
        auto changed = sample(1081);
        changed.retiredGpu.identity = directWindow.identity();
        changed.retiredGpu.identity.submission = 1081;
        changed.retiredGpu.identity.workload.renderRecipe.presentation.samples = 4;
        directSeries.observe(changed, 7);
        expect(directSeries.terminal() && !directSeries.complete(),
               "different recipe crossed a continuous series boundary");
        for (unsigned field = 0; field < 5; ++field) {
            GfxProfileWindow window; window.configure(GfxProfileMode::Room01);
            auto first = sample(1); first.retiredGpu.identity.workload.renderRecipe = direct;
            window.observe(first, 7);
            first.retiredGpu.identity.submission = 2;
            auto& recipe = first.retiredGpu.identity.workload.renderRecipe;
            if (field == 0) ++recipe.sceneColorFormat;
            if (field == 1) ++recipe.sceneDepthFormat;
            if (field == 2) ++recipe.outputColorFormat;
            if (field == 3) recipe.bloomEnabled = true;
            if (field == 4) recipe.autoExposureEnabled = true;
            window.observe(first, 7);
            expect(window.status() == GfxProfileStatus::Invalidated,
                   "recipe mutation did not split a GPU profile window");
        }
        GfxProfileWindow composite; composite.configure(GfxProfileMode::Room01);
        for (std::uint64_t n = 1; n <= 1080; ++n) {
            auto s = sample(n);
            s.retiredGpu.identity.workload.renderRecipe = {
                .known = true, .presentation = {},
                .sceneColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT,
                .sceneDepthFormat = VK_FORMAT_D32_SFLOAT,
                .outputColorFormat = VK_FORMAT_R8G8B8A8_SRGB,
            };
            s.retiredGpu.stages = {true, 0.001, 0.003, 0, 0.001};
            composite.observe(s, 7);
        }
        const auto compositeReport = nlohmann::json::parse(makeGfxProfileReport(composite, metadata));
        expect(compositeReport["stageLayout"] == "composite-view-post-v1" &&
                   compositeReport["metrics"]["stagesMs"]["exposure"].is_null(),
               "inactive composite exposure was claimed as a measured zero");
    }
    std::printf("gfx_profile_contract: OK\n");
}

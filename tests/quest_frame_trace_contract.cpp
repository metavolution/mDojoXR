#include <cassert>
#include <fstream>
#include <stdexcept>
#include "app/QuestFrameTraceReport.h"

int main(int argc, char** argv) {
    using namespace mdojo;
    GfxProfileWindow profile;
    GfxProfileSeries series;
    profile.configure(GfxProfileMode::Room01);
    { QuestFrameTraceScope disabled(nullptr, profile, series); assert(!disabled.row()); }
    QuestFrameTrace trace(3);
    {
        QuestFrameTraceScope frame(&trace, profile, series);
        frame.row()->device = 1;
        frame.row()->completedStep = 1;
        QuestFrameTraceScope::mark(frame.row()->sessionBegin);
        QuestFrameTraceScope::mark(frame.row()->sessionEnd);
        mgfx::vk::FrameTimingSample sample;
        sample.sampled = true;
        sample.submitted = true;
        sample.commandsRecorded = true;
        sample.viewOrigins = {2, {mgfx::vk::RecordedViewOrigin::LiveOpenXr,
                                   mgfx::vk::RecordedViewOrigin::SyntheticDiagnostic}};
        sample.acceptedGpuSubmission = 7;
        sample.retiredGpu.retired = true;
        sample.retiredGpu.identity.submission = 5;
        sample.retiredGpu.available = true;
        sample.retiredGpu.seconds = .003;
        frame.observeRenderer(sample);
        mgfx::vk::XRFrameReceipt xr;
        // A completed synthetic frame has no projection submission.
        xr.disposition = mgfx::vk::XRFrameDisposition::Skipped;
        frame.observeXR(xr);
    }
    try {
        QuestFrameTraceScope unwound(&trace, profile, series);
        unwound.row()->device = 2;
        mgfx::vk::FrameTimingSample sample;
        sample.sampled=true;sample.submitted=true;sample.commandsRecorded=true;
        sample.viewOrigins={1,{mgfx::vk::RecordedViewOrigin::LiveOpenXr,mgfx::vk::RecordedViewOrigin::Unknown}};
        sample.retiredGpu.retired=true;sample.retiredGpu.available=true;
        sample.retiredGpu.identity.submission=4;sample.retiredGpu.seconds=.002;
        unwound.observeRenderer(sample);
        sample.sampled=false; // stale/unsampled observation clears prior value
        sample.retiredGpu={};
        unwound.observeRenderer(sample);
        assert(unwound.row()->retiredSubmission==0 && !unwound.row()->retiredGpuAvailable &&
               unwound.row()->retiredGpuSeconds==0);
        throw std::runtime_error("fixture");
    } catch (const std::runtime_error&) {}
    { QuestFrameTraceScope skipped(&trace, profile, series);
      mgfx::vk::FrameTimingSample failed;failed.sampled=true;failed.submitted=true;
      failed.viewOrigins={1,{mgfx::vk::RecordedViewOrigin::LiveOpenXr,mgfx::vk::RecordedViewOrigin::Unknown}};
      skipped.observeRenderer(failed);assert(skipped.row()->viewOrigins.viewCount==0);
      failed.submitted=false;failed.commandsRecorded=true;
      skipped.observeRenderer(failed); }
    { QuestFrameTraceScope overflow(&trace, profile, series); assert(!overflow.row()); }
    trace.finish();
    const auto firstEnd = trace.endAnchor().monotonicAfterNs;
    trace.finish();
    assert(trace.endAnchor().monotonicAfterNs == firstEnd);
    assert(trace.size() == 3 && trace.dropped() == 1);
    assert(trace.row(0).acceptedSubmission == 7 && trace.row(0).retiredSubmission == 5);
    assert(trace.row(1).unwound && trace.row(1).device == 2);
    assert(trace.row(2).rendererObserved && !trace.row(2).submitted && !trace.row(2).xrObserved);
    assert(trace.row(0).start <= trace.row(0).sessionBegin &&
           trace.row(0).sessionEnd <= trace.row(0).end);
    assert(trace.row(0).end <= trace.row(1).start);
    const auto report = questFrameTraceJson(trace, std::string(32, 'a'));
    assert(report["dropped"] == 1 && report["rows"].size() == 3);
    assert(report["rows"][2]["acceptedSubmission"].is_null());
    assert(report["rows"][2]["xr"].is_null());
    assert(!report["rows"][0]["xr"]["projectionSubmitted"].get<bool>());
    assert(report["rows"][0]["retiredGpu"]["submission"] == 5);
    assert(report["rows"][0]["acceptedSubmission"] == 7);
    const auto live = questFrameTraceJson(trace, std::string(32, 'a'), true);
    assert(live["schema"] == "mdojoxr.questLiveFrameTrace.v2");
    assert(live["scope"] == "live-openxr-projection-no-pixel-evidence");
    assert(live["viewOrigins"] == "per-row-submitted-origins" && live["pixelCoverage"] == "unknown");
    assert(live["rows"][0]["viewOrigins"] == nlohmann::json::array({"live_openxr","synthetic_diagnostic"}));
    assert(live["rows"][1]["viewOrigins"].is_null() && live["rows"][2]["viewOrigins"].is_null());
    assert(!report["rows"][0].contains("viewOrigins"));
    assert(live["rows"][0]["xr"]["locatedViewCount"] == 0);
    assert(!report["rows"][0]["xr"].contains("locatedViewCount"));
    if (argc == 2) std::ofstream(argv[1]) << report.dump() << '\n';
}

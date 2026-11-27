#pragma once

#include <nlohmann/json.hpp>
#include "app/QuestFrameTrace.h"
#include "persistence/SidecarFile.h"

namespace mdojo {

// Cold serialization only, after all frame scopes have closed.
inline nlohmann::json questFrameTraceJson(const QuestFrameTrace& trace,
                                        const std::string& runToken, bool live = false) {
    using nlohmann::json;
    const auto optional = [](auto value) -> json { return value ? json(value) : json(nullptr); };
    const auto anchor = [](const QuestTraceClockAnchor& a) -> json {
        return {a.monotonicBeforeNs, a.realtimeUnixNs, a.monotonicAfterNs};
    };
    const auto profile = [](const QuestTraceProfileState& p) -> json {
        return {gfxProfileStatusName(p.status), p.window, p.warmed, p.measured};
    };
    json rows = json::array();
    for (std::size_t i = 0; i < trace.size(); ++i) {
        const auto& r = trace.row(i);
        const auto& t = r.xr.callTiming;
        json phases = json::object();
        for (std::size_t p = 0; p < r.cpuPhases.size(); ++p) {
            const auto& phase = r.cpuPhases[p];
            if (phase.entered) phases[mgfx::vk::frameCpuPhaseName(
                static_cast<mgfx::vk::FrameCpuPhase>(p))] =
                {phase.seconds, phase.entered, phase.completed};
        }
        json xr = nullptr;
        if (r.xrObserved) xr = {
            {"callsNs", {optional(t.waitBegin), optional(t.waitEnd),
                         optional(t.beginBegin), optional(t.beginEnd),
                         optional(t.endBegin), optional(t.endEnd)}},
            {"predictedDisplayTimeXr", optional(r.xr.predictedDisplayTime)},
            {"predictedDisplayPeriodXr", optional(r.xr.predictedDisplayPeriod)},
            {"shouldRender", r.xr.shouldRender},
            {"projectionSubmitted", r.xr.projectionSubmitted},
            {"disposition", static_cast<unsigned>(r.xr.disposition)},
            {"failureStage", static_cast<unsigned>(r.xr.failureStage)},
            {"nativeResult", r.xr.nativeResult}};
        if (live && r.xrObserved) {
            xr["frameBegun"] = r.xr.frameBegun;
            xr["locatedViewCount"] = r.xr.locatedViewCount;
            xr["acquiredImageCount"] = r.xr.acquiredImageCount;
            xr["waitedImageCount"] = r.xr.waitedImageCount;
            xr["submittedImageCount"] = r.xr.submittedImageCount;
            xr["releasedImageCount"] = r.xr.releasedImageCount;
        }
        json row = {{"attempt", r.attempt}, {"device", optional(r.device)},
            {"completedStep", optional(r.completedStep)},
            {"acceptedSubmission", optional(r.acceptedSubmission)},
            {"hostNs", {r.start, optional(r.sessionBegin), optional(r.sessionEnd),
                        optional(r.renderBegin), optional(r.renderEnd), r.end}},
            {"captureRequestNs", optional(r.captureRequest)},
            {"profileBefore", profile(r.before)}, {"profileAfter", profile(r.after)},
            {"xr", std::move(xr)}, {"rendererObserved", r.rendererObserved},
            {"submitted", r.submitted}, {"unwound", r.unwound},
            {"rendererOutcome", r.rendererOutcomeKnown
                ? json(static_cast<unsigned>(r.rendererOutcome)) : json(nullptr)},
            {"cpuPhases", std::move(phases)},
            {"retiredGpu", r.retiredSubmission ? json{
                {"submission", r.retiredSubmission},
                {"seconds", r.retiredGpuAvailable ? json(r.retiredGpuSeconds) : json(nullptr)}}
                : json(nullptr)}};
        if (live) {
            json origins=nullptr;
            const auto& value=r.viewOrigins;
            bool valid=r.rendererObserved && r.submitted && value.viewCount>0 &&
                       value.viewCount<=value.kMaxViews;
            for(std::uint32_t eye=0;valid && eye<value.kMaxViews;++eye) {
                const auto origin=value.eyes[eye];
                valid=eye>=value.viewCount ? origin==mgfx::vk::RecordedViewOrigin::Unknown :
                    (origin==mgfx::vk::RecordedViewOrigin::Unknown ||
                     origin==mgfx::vk::RecordedViewOrigin::DesktopCamera ||
                     origin==mgfx::vk::RecordedViewOrigin::LiveOpenXr ||
                     origin==mgfx::vk::RecordedViewOrigin::SyntheticDiagnostic);
            }
            if(valid) {
                origins=json::array();
                for(std::uint32_t eye=0;eye<value.viewCount;++eye)
                    origins.push_back(mgfx::vk::recordedViewOriginName(value.eyes[eye]));
            }
            row["viewOrigins"]=std::move(origins);
        }
        rows.push_back(std::move(row));
    }
    json report = {{"schema", live ? "mdojoxr.questLiveFrameTrace.v2" : "mdojoxr.questFrameTrace.v1"}, {"runToken", runToken},
        {"scope", live ? "live-openxr-projection-no-pixel-evidence" : "synthetic-render-only-zero-projection-layers"},
        {"clock", "FrameCpuClock-steady-nanoseconds"},
        {"anchors", {anchor(trace.startAnchor()), anchor(trace.endAnchor())}},
        {"anchorLayout", {"monotonicBeforeNs", "realtimeUnixNs", "monotonicAfterNs"}},
        {"hostLayout", {"start", "sessionBegin", "sessionEnd", "renderBegin", "renderEnd", "end"}},
        {"xrCallLayout", {"waitBegin", "waitEnd", "beginBegin", "beginEnd", "endBegin", "endEnd"}},
        {"profileLayout", {"status", "windowIndex", "warmed", "measured"}},
        {"cpuPhaseLayout", {"seconds", "entered", "completed"}},
        {"capacity", trace.capacity()}, {"dropped", trace.dropped()},
        {"finished", trace.finished()}, {"rows", std::move(rows)},
        {"limits", "Profile transitions observe retired submissions; join measured submission IDs to their original rows. GPU/XrTime clocks are uncalibrated. No physical display/deadline or human-play acceptance."}};
    if (live) {
        // Per-row resolved renderer sources are distinct from XR's located
        // counts and cannot prove capture/readback or physical display.
        report["viewOrigins"] = "per-row-submitted-origins";
        report["pixelCoverage"] = "unknown";
    }
    return report;
}

inline bool publishQuestFrameTrace(const std::string& path, QuestFrameTrace& trace,
                                  const std::string& runToken, bool live = false) noexcept {
    trace.finish();
    try { return writeSidecarText(path, questFrameTraceJson(trace, runToken, live).dump() + "\n"); }
    catch (...) { return false; }
}

} // namespace mdojo

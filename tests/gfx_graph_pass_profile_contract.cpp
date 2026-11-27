// CPU-only contract for retired graph observations; no Vulkan device or GPU.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>

#include <nlohmann/json.hpp>

#include "app/GfxProfileReport.h"

namespace {
bool trackAllocations = false;
std::size_t observedAllocations = 0;
}

void* operator new(std::size_t size) {
    if (trackAllocations) ++observedAllocations;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
void expect(bool condition, const char* message) {
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}
bool near(double a, double b) { return std::abs(a - b) < 1e-9; }

mgfx::vk::FrameTimingSample timing(std::uint64_t n) {
    mgfx::vk::FrameTimingSample result{};
    result.attempted = true;
    result.submitted = true;
    result.gpuTimingStatus = mgfx::vk::GpuTimingStatus::Ready;
    result.retiredGpu = {
        .identity = {.workload = {11, 3, 2, 1050, 1125}, .submission = n,
                     .presentation = 2, .slot = static_cast<std::uint32_t>(n % 3),
                     .width = 1400, .height = 1500, .nativeSubmissionSerial = n + 1000},
        .retired = true, .available = true, .seconds = 0.006,
        .renderCoverage = {true, 2},
    };
    return result;
}

mgfx::RenderFrameGpuTelemetry graph(std::uint64_t n, bool conditional = false) {
    mgfx::RenderFrameGpuTelemetry out{};
    out.sampled = true;
    out.submissionSerial = n + 1000;
    out.targetGeneration = 9;
    out.viewCount = 2;
    out.viewPixelCounts = {1050 * 1125, 1050 * 1125};
    out.graphMilliseconds = 4;
    out.passes.push_back({"EarlyOpaqueScene", 1.5, 2, 1});
    if (conditional) out.passes.push_back({"Bloom", 0.25, 0, 0});
    return out;
}
} // namespace

int main() {
    using namespace mdojo;
    GfxProfileWindow measured, legacy;
    measured.configure(GfxProfileMode::Room01);
    legacy.configure(GfxProfileMode::Room01);
    for (std::uint64_t n = 1; n <= 1080; ++n) {
        const auto t = timing(n);
        auto g = graph(n, n == 181);
        GfxGraphPassSource source{&g, 7, 11};
        const GfxGraphPassSource* supplied = &source;
        if (n > 180) {
            switch (n - 181) {
            case 1: --g.submissionSerial; break; // stale last-good graph sample
            case 2: supplied = nullptr; break;
            case 3: source.device = 8; break;
            case 4: source.renderer = 12; break;
            case 5: g.targetGeneration = 10; break;
            case 6: g.viewCount = 1; break;
            case 7: ++g.viewPixelCounts[1]; break;
            case 8: g.truncated = true; break;
            case 9:
                for (int i = 0; i < 96; ++i) g.passes.push_back({"extra" + std::to_string(i), 0.1});
                break;
            case 10: g.passes.push_back({"bad\nname", 0.1}); break;
            case 11: g.passes.push_back({"EarlyOpaqueScene", 0.1}); break;
            case 12: g.passes.push_back({std::string(128, 'x'), 0.1}); break;
            case 13: g.passes.clear(); break;
            case 14:
                g.passes.clear();
                for (int i = 0; i < 95; ++i) g.passes.push_back({"new" + std::to_string(i), 0.1});
                break; // 95 new names exceed remaining 94 slots, atomically.
            default: break;
            }
        }
        if (n == 196) { observedAllocations = 0; trackAllocations = true; }
        measured.observe(t, 7, supplied);
        trackAllocations = false;
        if (n == 196) expect(observedAllocations == 0, "stable graph hot path allocated");
        legacy.observe(t, 7);
        if (n == 180) expect(measured.graphPasses().knownSamples() == 0, "warmup counted graph timing");
        if (n == 181) {
            g.passes[0].name = "mutated-after-observation";
            g.passes[0].milliseconds = 3.5;
            expect(measured.graphPasses().passes()[0].name() == "EarlyOpaqueScene" &&
                       near(measured.graphPasses().passes()[0].totalMs, 1.5),
                   "borrowed telemetry leaked into retained facts");
            measured.observe(t, 7, &source);
            expect(measured.measured() == 1 && measured.graphPasses().knownSamples() == 1,
                   "duplicate retirement counted graph timing");
        }
        if (n == 195) expect(measured.graphPasses().passes().size() == 2,
                             "invalid/capacity sample partly mutated pass vocabulary");
    }
    const auto& result = measured.graphPasses();
    using Unknown = GfxGraphPassProfile::Unknown;
    const auto& unknown = result.unknownReasons();
    expect(measured.completeWithAvailableSamples() && measured.measured() == 900 &&
               result.knownSamples() == 886 && result.unknownSamples() == 14,
           "measured cohort/graph coverage mismatch");
    expect(unknown[static_cast<std::size_t>(Unknown::Missing)] == 1 &&
               unknown[static_cast<std::size_t>(Unknown::Identity)] == 6 &&
               unknown[static_cast<std::size_t>(Unknown::Truncated)] == 1 &&
               unknown[static_cast<std::size_t>(Unknown::Invalid)] == 3 &&
               unknown[static_cast<std::size_t>(Unknown::Capacity)] == 3 &&
               unknown[static_cast<std::size_t>(Unknown::Allocation)] == 0,
           "unknown-reason attribution mismatch");
    expect(result.targetGeneration() == 9 && result.firstNativeSerial() == 1181 &&
               result.lastNativeSerial() == 2080 && near(result.averageGraphMs(), 4),
           "native submission/target/graph observation mismatch");
    expect(result.passes().size() == 2 && result.passes()[0].samples == 886 &&
               near(result.passes()[0].totalMs / 886, 1.5) &&
               result.passes()[1].name() == "Bloom" && result.passes()[1].samples == 1 &&
               near(result.passes()[1].totalMs, .25),
           "conditional absent passes became zero samples");
    GfxProfileMetadata meta;
    meta.platform = "cpu-contract";
    meta.gpu = "fixture";
    meta.graphicsProfile = "desktop";
    meta.graphicsDetail = "high";
    const auto report = nlohmann::json::parse(makeGfxProfileReport(measured, meta));
    const auto& block = report.at("graphPassTiming");
    expect(block["schema"] == "graph-pass-retired-cohort-v1" && block["knownSamples"] == 886 &&
               block["unknownSamples"] == 14 && block["unknownReasons"]["identity"] == 6 &&
               block["targetGeneration"] == 9 && block["firstNativeSubmissionSerial"] == 1181 &&
               block["lastNativeSubmissionSerial"] == 2080 && block["passes"].size() == 2 &&
               block["passes"][1]["samples"] == 1,
           "JSON report failed to preserve graph cohort facts");
    expect(!nlohmann::json::parse(makeGfxProfileReport(legacy, meta)).contains("graphPassTiming"),
           "legacy optional graph report became present");
    std::puts("gfx_graph_pass_profile_contract: OK");
}

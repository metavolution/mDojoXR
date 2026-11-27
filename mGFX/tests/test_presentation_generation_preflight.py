"""Exercise Engine's actual presentation preflight without a Vulkan device."""
from pathlib import Path
import hashlib
import json
import os
import re
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / 'build-slice-checks/presentation-generation-preflight'
SOURCE = ROOT / 'mGFX/src/Engine.cpp'


def extract(source, marker):
    if source.count(marker) != 1:
        raise AssertionError(f'expected one production boundary: {marker}')
    start = source.index(marker)
    brace = source.index('{', start + len(marker))
    depth = 0
    for token in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', source[brace:], re.S):
        if token.group() == '{':
            depth += 1
        elif token.group() == '}':
            depth -= 1
            if not depth:
                return source[start:brace + token.end()]
    raise AssertionError(f'unclosed production boundary: {marker}')


PREFIX = r'''
#include "mgfx/SceneTargetLifecycle.h"
#include "mgfx/SceneExtentPolicy.h"
#include "mgfx/core/ScopeGuard.h"
#include <cstdlib>
#include <cstdio>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
static void check(bool value, const char* expr, int line) {
    if (!value) { std::cerr << "line " << line << ": " << expr << '\n'; std::exit(1); }
}
#define CHECK(x) check(bool(x), #x, __LINE__)
namespace mgfx {
static std::string events;
namespace vk {
enum class FrameOutcome { SkippedRenderTargetRebuildFailed, SkippedRenderTargetRetirementPending, DeviceReconstructionRequired };
struct VulkanError : std::runtime_error { using std::runtime_error::runtime_error; VkResult result() const { return VK_ERROR_DEVICE_LOST; } };
struct Device {
    mutable int queries = 0; bool supported = true;
    VkSampleCountFlags attachmentSampleCounts(VkFormat, VkImageUsageFlags, VkExtent2D) const { ++queries; events += 'v'; return supported ? VK_SAMPLE_COUNT_4_BIT : 0; }
    bool supportsCompositeTranslucentDepth(VkFormat, VkExtent2D) const { ++queries; events += 'v'; return supported; }
    bool supportsConservativeDepthResolve() const { ++queries; events += 'v'; return supported; }
    VkSampleCountFlags imageSampleCounts(VkFormat, VkImageUsageFlags, VkExtent2D) const { ++queries; events += 'v'; return supported ? VK_SAMPLE_COUNT_1_BIT : 0; }
};
struct Context { Device d; Device& device() { return d; } };
struct XR { std::optional<int> fixedFoveationState() const { return {}; } };
struct FrameLoop {
    enum class SubmissionCompletionPoll { Complete, Pending, DeviceLost, InvalidSerial, Unavailable };
    PresentationSurfaceState surface{1, {100, 80}, VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_D32_SFLOAT};
    SubmissionCompletionPoll poll = SubmissionCompletionPoll::Complete;
    PresentationSurfaceState presentationSurfaceState() const { return surface; }
    unsigned lastSubmittedSerial() const { return 1; }
    SubmissionCompletionPoll pollSubmissionCompletion(unsigned) { events += 'r'; return poll; }
    bool usesDesktopWsi() const { return true; }
    bool usesOpenXrCompositor() const { return false; }
    XR* xrCompositor() const { return nullptr; }
};
}
enum class CompositeRenderMode { Normal, OpaqueMsaa };
struct Quality { CompositeRenderMode compositeRenderMode = CompositeRenderMode::Normal; int presentationPath = 0; };
struct Plan { int path = 0, requestedPath = 0; unsigned samples = 4; bool directForward() const { return path == 1; } };
using PresentationPathPlan = Plan;
struct Support { bool sceneOutputSameExtent = true, autoExposure = false, proceduralHistory = false; };
static Support queryPresentationAttachments(vk::Device&, vk::FrameLoop&, PresentationSurfaceState, int, Support s) { events += 'q'; return s; }
static Plan resolvePresentationPathPlan(Quality q, Support) { Plan p; p.path = q.presentationPath; return p; }
struct PipelinePlan { struct Formats { VkFormat colorFormat, depthFormat; }; Formats scene{}, text{}; };
static PipelinePlan resolvePresentationPipelinePlan(Plan, VkFormat c, VkFormat, VkFormat d, bool) { return {{c, d}, {c, d}}; }
struct DirectForwardTargets {
    struct Config {
        VkExtent2D extent{};
        VkFormat colorFormat = VK_FORMAT_UNDEFINED, depthFormat = VK_FORMAT_D32_SFLOAT;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_2_BIT;
        bool preferTransient = true, subsampled = false;
        std::uint32_t viewCapacity = PresentationResourceKey::kMaxViews;
    };
};
struct Direct {
    DirectForwardTargets::Config candidate{};
    DirectForwardTargets::Config committed{};
    unsigned prepares = 0, commits = 0, discards = 0;
    void prepareTargetsIfNeeded(DirectForwardTargets::Config config) { candidate = config; ++prepares; events += 'p'; }
    void commitPreparedTargets() { committed = candidate; ++commits; }
    void discardPreparedTargets() { ++discards; }
};
struct Pass {
    bool failTargets = false;
    void discardPreparedPipelineFormats() {} void discardPreparedTargets() {} void discardPreparedDepthFormat() {}
    void preparePipelineFormats(VkFormat, VkFormat) { events += 'p'; }
    void prepareDepthFormat(VkFormat) { events += 'p'; }
    void commitPreparedPipelineFormats() {} void commitPreparedDepthFormat() {}
    bool prepareTargetsIfNeeded(VkExtent2D) { events += 'p'; if (failTargets) throw std::runtime_error("injected target failure"); return true; }
    void commitPreparedTargets() {} void invalidatePresentationHistory() {}
};
struct Post {
    SceneTargetShape shape{}; std::uint64_t generation = 1;
    void discardPreparedPresentationColorFormat() {} void discardPreparedTargets() {}
    void preparePresentationColorFormat(VkFormat) { events += 'p'; }
    void commitPreparedPresentationColorFormat() {}
    bool prepareTargetsIfNeeded(VkExtent2D e, VkFormat) { events += 'p'; shape.viewExtents[0] = e; return true; }
    bool preparedHdrTargetsChanged() const { return true; }
    void commitPreparedTargets() { ++generation; }
    SceneTargetShape targetShape() const { return shape; }
    std::uint64_t targetGeneration() const { return generation; }
};
struct Engine {
    vk::FrameLoop loop; vk::FrameLoop* m_loop = &loop;
    vk::Context ctx; vk::Context* m_ctx = &ctx;
    SceneTargetLifecycle m_sceneTargets; RenderTargetRebuildState m_renderTargetRebuildState;
    VkExtent2D m_sceneExtent{100, 80}; Plan m_presentationPathPlan{}; Support m_presentationPathSupport{};
    struct { struct { VkFormat hdrFormat = VK_FORMAT_R16G16B16A16_SFLOAT; } postProcess; unsigned maxCullingDrawsPerFrame = 1; Quality quality; } m_cfg;
    struct { bool autoExposureEnabled = false; } m_runtimePostProcess;
    struct { VkDescriptorSet descriptorSet = VK_NULL_HANDLE; } m_proceduralPayload;
    Direct* m_directTargets = nullptr; Pass* m_planarReflectionPass = nullptr;
    Pass* m_textPass = nullptr; Pass* m_meshPass = nullptr; Pass* m_scenePass = nullptr;
    Post post; Post* m_postPipeline = &post;
    explicit Engine(unsigned capacity = 1) { SceneTargetShape shape; shape.viewCount = capacity; for (unsigned i = 0; i < capacity; ++i) shape.viewExtents[i] = m_sceneExtent; post.shape = shape; m_sceneTargets.initialize(1.f, shape, 1, loop.surface); }
    std::optional<vk::FrameOutcome> preparePresentationGeneration();
};
'''

SUFFIX = r'''
} // namespace mgfx
using namespace mgfx;
static void retained(const Engine& e, PresentationSurfaceState original, SceneTargetShape shape) {
    CHECK(e.m_sceneTargets.generation() == 1); CHECK(e.m_sceneTargets.shape() == shape);
    CHECK(e.m_sceneTargets.acceptedSurface().generation == original.generation);
    CHECK(e.m_sceneTargets.acceptedSurface().extent.width == original.extent.width);
    CHECK(e.m_sceneTargets.acceptedSurface().extent.height == original.extent.height);
    CHECK(e.m_sceneTargets.acceptedSurface().colorFormat == original.colorFormat);
    CHECK(e.m_sceneTargets.acceptedSurface().depthFormat == original.depthFormat);
}
static void unchanged() {
    Engine e; events.clear();
    for (int i = 0; i < 3; ++i) CHECK(!e.preparePresentationGeneration());
    CHECK(e.ctx.d.queries == 0); CHECK(events.empty());
    e.loop.surface.generation = 2; CHECK(!e.preparePresentationGeneration());
    CHECK(e.ctx.d.queries == 0); CHECK(events == "q"); CHECK(e.m_sceneTargets.acceptedSurface().generation == 2);
    events.clear();
    // One-pixel surface rounds both scales to the same dimensions.
    Engine small; small.loop.surface.extent = {1, 1}; small.m_sceneExtent = {1, 1};
    SceneTargetShape shape; shape.viewCount = 1; shape.viewExtents[0] = {1, 1};
    small.post.shape = shape; small.m_sceneTargets.initialize(1.f, shape, 1, small.loop.surface);
    CHECK(small.m_sceneTargets.requestRenderScale(0.9f)); events.clear();
    CHECK(!small.preparePresentationGeneration()); CHECK(small.ctx.d.queries == 0); CHECK(events.empty());
    CHECK(!small.m_sceneTargets.scaleRequestPending()); CHECK(small.m_sceneTargets.generation() == 1);
}
static void replacement(int which) {
    Engine e; auto old = e.loop.surface; auto shape = e.m_sceneTargets.shape();
    if (which == 0) e.loop.surface.extent = {120, 80};
    if (which == 1) CHECK(e.m_sceneTargets.requestRenderScale(0.5f));
    if (which == 2) { e.m_cfg.maxCullingDrawsPerFrame = 0; e.loop.surface.depthFormat = VK_FORMAT_D24_UNORM_S8_UINT; }
    if (which == 3) e.loop.surface.colorFormat = VK_FORMAT_B8G8R8A8_UNORM;
    e.ctx.d.supported = false; events.clear(); auto outcome = e.preparePresentationGeneration();
    CHECK(events == "rv"); CHECK(e.ctx.d.queries == 1); retained(e, old, shape);
    if (which == 1) { CHECK(!outcome); CHECK(e.m_sceneTargets.requestBlocked()); }
    else { CHECK(outcome == vk::FrameOutcome::SkippedRenderTargetRebuildFailed); CHECK(e.m_renderTargetRebuildState.blocked); }
    events.clear(); auto retry = e.preparePresentationGeneration();
    CHECK(which == 1 ? !retry : retry == vk::FrameOutcome::SkippedRenderTargetRebuildFailed);
    CHECK(events.empty()); retained(e, old, shape);
    if (which == 1) CHECK(e.m_sceneTargets.requestRenderScale(0.6f));
    else ++e.loop.surface.generation;
    e.ctx.d.supported = true; events.clear(); CHECK(!e.preparePresentationGeneration());
    CHECK(events.size() >= 4); CHECK(events[0] == 'r'); CHECK(events[1] == 'v');
    CHECK(events.find('p') != std::string::npos); CHECK(events.find('p') > events.find_last_of('v'));
    CHECK(e.m_sceneTargets.acceptedSurface().generation == e.loop.surface.generation);
}
static void retirement() {
    for (auto poll : {vk::FrameLoop::SubmissionCompletionPoll::Pending, vk::FrameLoop::SubmissionCompletionPoll::DeviceLost}) {
        Engine e; auto old = e.loop.surface; auto shape = e.m_sceneTargets.shape();
        e.loop.surface.extent.width = 120; e.loop.poll = poll; events.clear();
        auto outcome = e.preparePresentationGeneration();
        CHECK(outcome == (poll == vk::FrameLoop::SubmissionCompletionPoll::Pending ? vk::FrameOutcome::SkippedRenderTargetRetirementPending : vk::FrameOutcome::DeviceReconstructionRequired));
        CHECK(events == "r"); CHECK(e.ctx.d.queries == 0); retained(e, old, shape);
    }
}
static void direct() {
    for (unsigned capacity : {1u, 2u}) {
        Engine e(capacity); Direct targets; e.m_directTargets = &targets; e.m_postPipeline = nullptr;
        e.m_presentationPathPlan.path = 1; e.loop.surface.generation = 2;
        e.loop.surface.extent.width = 120;
        const auto before = e.m_sceneTargets.shape();
        e.loop.poll = vk::FrameLoop::SubmissionCompletionPoll::Pending; events.clear();
        CHECK(e.preparePresentationGeneration() == vk::FrameOutcome::SkippedRenderTargetRetirementPending);
        CHECK(events == "r" && targets.prepares == 0 && e.m_sceneTargets.shape() == before);
        e.loop.poll = vk::FrameLoop::SubmissionCompletionPoll::Complete; events.clear();
        CHECK(!e.preparePresentationGeneration()); CHECK(e.ctx.d.queries == 0);
        CHECK(events == "rqp"); CHECK(e.m_sceneTargets.generation() == 2);
        CHECK(targets.prepares == 1 && targets.commits == 1);
        CHECK(targets.candidate.viewCapacity == capacity);
        CHECK(targets.candidate.extent.width == 120 && targets.candidate.extent.height == 80);
        CHECK(targets.candidate.colorFormat == e.loop.surface.colorFormat);
        CHECK(targets.candidate.depthFormat == e.loop.surface.depthFormat);
        CHECK(targets.candidate.samples == VK_SAMPLE_COUNT_4_BIT);
        CHECK(targets.candidate.preferTransient && !targets.candidate.subsampled);
        CHECK(e.m_sceneTargets.shape().viewCount == capacity);
        for (unsigned i = 0; i < capacity; ++i)
            CHECK(e.m_sceneTargets.shape().viewExtents[i].width == 120 && e.m_sceneTargets.shape().viewExtents[i].height == 80);

        Engine failed(capacity); Direct oldTargets; Pass failing;
        oldTargets.committed.viewCapacity = capacity; oldTargets.committed.extent = {100, 80};
        failed.m_directTargets = &oldTargets; failed.m_postPipeline = nullptr;
        failing.failTargets = true; failed.m_scenePass = &failing;
        failed.m_presentationPathPlan.path = 1; const auto oldSurface = failed.loop.surface;
        const auto oldShape = failed.m_sceneTargets.shape();
        failed.loop.surface.generation = 2; failed.loop.surface.extent.width = 120; events.clear();
        CHECK(failed.preparePresentationGeneration() == vk::FrameOutcome::SkippedRenderTargetRebuildFailed);
        CHECK(oldTargets.prepares == 1 && oldTargets.commits == 0 && oldTargets.discards == 1);
        CHECK(oldTargets.candidate.viewCapacity == capacity && oldTargets.committed.viewCapacity == capacity);
        CHECK(oldTargets.committed.extent.width == 100 && oldTargets.committed.extent.height == 80);
        retained(failed, oldSurface, oldShape);
    }
}
static void directConfigAdapter() {
    PresentationSurfaceState surface{9, {300, 200}, VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_D24_UNORM_S8_UINT};
    Plan plan; plan.samples = 1;
    for (unsigned capacity : {1u, 2u}) for (bool subsampled : {false, true}) {
        const auto config = directTargetConfig(surface, {120, 80}, plan, capacity, subsampled);
        CHECK(config.viewCapacity == capacity);
        CHECK(config.extent.width == 120 && config.extent.height == 80);
        CHECK(config.colorFormat == surface.colorFormat && config.depthFormat == surface.depthFormat);
        CHECK(config.samples == VK_SAMPLE_COUNT_1_BIT && config.subsampled == subsampled && config.preferTransient);
    }
}
static void singleSample() {
    Engine e; e.m_presentationPathPlan.samples = 1; CHECK(e.m_sceneTargets.requestRenderScale(0.5f));
    events.clear(); CHECK(!e.preparePresentationGeneration()); CHECK(e.ctx.d.queries == 0);
    CHECK(events.find('p') != std::string::npos); CHECK(events[0] == 'r');
}
static void generationRecovery() {
    Engine e; e.m_renderTargetRebuildState.block(2, e.loop.surface.extent, e.m_sceneExtent);
    e.loop.surface.generation = 3; events.clear();
    CHECK(!e.preparePresentationGeneration());
    CHECK(events.size() >= 4); CHECK(events[0] == 'r'); CHECK(events[1] == 'v');
    CHECK(events.find('p') != std::string::npos); CHECK(events.find('p') > events.find_last_of('v'));
    CHECK(e.m_sceneTargets.generation() == 2); CHECK(e.m_sceneTargets.acceptedSurface().generation == 3);
    CHECK(!e.m_renderTargetRebuildState.blocked);
}
int main() { unchanged(); for (int i = 0; i < 4; ++i) replacement(i); retirement(); directConfigAdapter(); direct(); singleSample(); generationRecovery(); }
'''


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    source = SOURCE.read_text()
    helper = extract(source, 'void requireCompositeMultisampleAttachments(')
    direct_helper = extract(source, 'DirectForwardTargets::Config directTargetConfig(')
    method = extract(source, 'std::optional<vk::FrameOutcome> Engine::preparePresentationGeneration()')
    normalized = ' '.join(source.split())
    wiring = [
        'm_presentationPathSupport.outputLayout == PresentationOutputLayout::SingleView ? 1U : PresentationResourceKey::kMaxViews',
        'directTargetConfig(initialPresentation, m_sceneExtent, m_presentationPathPlan, viewCapacity, fixedFoveationActive)',
        'initialSceneShape.viewCount = viewCapacity;',
        'directTargetConfig(m_sceneTargets.acceptedSurface(), m_sceneExtent, m_presentationPathPlan, m_sceneTargets.shape().viewCount, fixedFoveationActive)',
    ]
    for boundary in wiring:
        if normalized.count(boundary) != 1:
            raise AssertionError(f'expected one construction/accepted wiring boundary: {boundary}')
    gate = 'if (replacementRequired && !m_presentationPathPlan.directForward())'
    if method.count(gate) != 1:
        raise AssertionError('expected replacement-gated capability preflight')
    replacement_capacity = 'm_presentationPathPlan, requestedShape.viewCount,\n                                       fixedFoveationActive'
    if method.count(replacement_capacity) != 1:
        raise AssertionError('expected requested-shape capacity in Direct replacement')
    env = os.environ.copy()
    env['TMPDIR'] = str(OUT)
    records = []
    cases = [
        ('current', method, 0, None),
        ('ungated-control', method.replace(gate, 'if (!m_presentationPathPlan.directForward())'), 1, 'e.ctx.d.queries == 0'),
        ('capacity-max-control', method.replace(replacement_capacity, replacement_capacity.replace('requestedShape.viewCount', 'PresentationResourceKey::kMaxViews')), 1, 'targets.candidate.viewCapacity == capacity'),
        ('capacity-one-control', method.replace(replacement_capacity, replacement_capacity.replace('requestedShape.viewCount', '1U')), 1, 'targets.candidate.viewCapacity == capacity'),
    ]
    for name, implementation, expected, diagnostic in cases:
        cpp = OUT / (name + '.cpp')
        binary = OUT / name
        cpp.write_text(PREFIX + direct_helper + '\n' + helper + '\n' + implementation + SUFFIX)
        command = shlex.split(env.get('CXX', 'c++')) + ['-std=c++23', '-Wall', '-Wextra', '-Werror', '-pedantic', '-DNDEBUG', '-fsanitize=undefined', '-fno-sanitize-recover=all', '-I', str(ROOT / 'mGFX/include'), str(cpp), '-o', str(binary)]
        compile_result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=45)
        if compile_result.returncode:
            raise RuntimeError(compile_result.stderr)
        run = subprocess.run([str(binary)], cwd=ROOT, env=env, capture_output=True, text=True, timeout=10)
        records.append({'case': name, 'compile': command, 'compile_returncode': compile_result.returncode, 'run': [str(binary)], 'run_returncode': run.returncode, 'stderr': run.stderr, 'generated_sha256': hashlib.sha256(cpp.read_bytes()).hexdigest()})
        if diagnostic is not None and diagnostic not in run.stderr:
            raise AssertionError(f'control failed for an unrelated reason: {run.stderr}')
        if run.returncode != expected:
            raise AssertionError(f'{name} returned {run.returncode}: {run.stderr}')
    headers = ['SceneTargetLifecycle.h', 'SceneExtentPolicy.h', 'PresentationResourceRefresh.h', 'RenderTargetRebuildPolicy.h']
    hashes = {str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest() for path in [SOURCE, Path(__file__).resolve()] + [ROOT / 'mGFX/include/mgfx' / name for name in headers]}
    (OUT / 'results.json').write_text(json.dumps({'sha256': hashes, 'runs': records}, indent=2) + '\n')
    print('presentation preflight and Direct capacity forwarding passed; three controls failed as expected')


if __name__ == '__main__':
    main()

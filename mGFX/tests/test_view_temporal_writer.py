"""Exercise the actual view writer and settlement with host buffers and the real packer."""
from pathlib import Path
import os
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

root = Path(__file__).resolve().parents[2]
source = (root / "mGFX/src/ViewOrchestrator.cpp").read_text()
header = (root / "mGFX/include/mgfx/ViewOrchestrator.h").read_text()
work = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else root / ".work/view-temporal-writer"
if not work.is_relative_to(root):
    raise ValueError("fixture directory must remain inside the project")
work.mkdir(parents=True, exist_ok=True)


def declaration(name):
    # block() stops at the closing brace; retain the type declaration semicolon.
    return block(header, "struct " + name + " {") + ";"


writer = block(source, "ViewOrchestrator::ViewSnapshot ViewOrchestrator::writeViewUBO(\n"
                       "        const vk::FrameContext& fc, const FrameViews& family,\n"
                       "        uint32_t viewSlot, const FrameInputs& frameInputs,")
prepare = block(source, "FrameView ViewOrchestrator::prepareView(")
settle = block(source, "void ViewOrchestrator::settleTemporalFrame(")
program = r'''
#include "mgfx/Camera.h"
#include "mgfx/FogObservation.h"
#include "mgfx/FrameViews.h"
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/RenderQuality.h"
#include "mgfx/TemporalHistoryAdmission.h"
#include "mgfx/pbr/ViewUniformPacker.h"
#include <vulkan/vulkan_core.h>
#include <array>
#include <cassert>
#include <cmath>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <vector>
using namespace mgfx;
namespace mgfx::vk {
struct FrameContext { std::uint32_t frameIndex = 0; };
struct XRSwapchain { struct ViewPose { float fov[4], orientation[4], position[3]; }; };
struct Buffer { pbr::ViewBlock value{}; void* mapped() { return &value; } };
}
struct ShadowPass {
    std::array<math::mat4, pbr::kMaxShadowedLights> shadow{};
    math::vec3 computeCascadeSplits(float, float) { return {}; }
    std::array<math::mat4, pbr::kNumShadowCascades> computeCascadeLightSpaceMatrices(
        const pbr::LightsBlock*, const Camera&, float) { return {}; }
    const auto& shadowedLightMatrices() const { return shadow; }
};
struct FogPass { bool available = false; bool ready(std::uint32_t, std::uint32_t) const { return available; } };
struct ScenePass { FogPass* fog = nullptr; FogPass* volumetricFogPass() const { return fog; } };
struct ViewOrchestrator {
    static constexpr std::uint32_t kMaxPresentationViews = PresentationResourceKey::kMaxViews;
''' + "\n".join(declaration(n) for n in ("ViewSnapshot", "GenerationPolicy", "RuntimeTuning", "FrameInputs", "TemporalViewState")) + r'''
    struct Sources { ShadowPass* shadowPass = nullptr; ScenePass* scenePass = nullptr; } m_sources;
    GenerationPolicy m_policy{};
    std::uint32_t m_framesInFlight = 2;
    std::uint32_t m_committedViewCount = 0;
    float m_lastCamNear = 0.1f, m_lastCamFar = 100.0f;
    math::vec3 m_cachedSplits{};
    std::array<math::mat4, pbr::kNumShadowCascades> m_cachedCascadeMats{};
    std::array<TemporalViewState, kMaxPresentationViews> m_committedTemporal{};
    std::vector<TemporalViewState> m_pendingTemporal = std::vector<TemporalViewState>(4);
    std::vector<std::unique_ptr<vk::Buffer>> m_viewBuffers;
    std::vector<pbr::ViewBlock> m_uploadedViewBlocks = std::vector<pbr::ViewBlock>(4);
    std::vector<bool> m_uploadedViewBlockValid = std::vector<bool>(4);
    ViewOrchestrator() { for (int i = 0; i < 4; ++i) m_viewBuffers.push_back(std::make_unique<vk::Buffer>()); }
    std::size_t temporalKey(std::uint32_t frame, std::uint32_t view) const {
        return PresentationResourceKey{frame, view}.index(m_framesInFlight);
    }
    FrameView prepareView(const Camera&, std::uint64_t, PresentationExtent,
                          PresentationExtent, const vk::XRSwapchain::ViewPose*, bool) const;
    ViewSnapshot writeViewUBO(const vk::FrameContext&, const FrameViews&, std::uint32_t,
                              const FrameInputs&, const math::vec4&, float,
                              std::uint64_t, bool, std::uint64_t);
    void settleTemporalFrame(std::uint32_t, bool) noexcept;
};
''' + prepare + "\n" + writer + "\n" + settle + r'''
static bool near(float a, float b) { return std::abs(a - b) < 0.0001f; }
static bool same(const math::mat4& a, const math::mat4& b) {
    for (int c = 0; c < 4; ++c) for (int r = 0; r < 4; ++r)
        if (!near(a[c][r], b[c][r])) return false;
    return true;
}
int main() {
    ViewOrchestrator owner;
    Camera cam{};
    const PresentationExtent scene{800, 800}, output{1600, 800};
    const auto current = owner.prepareView(cam, 1, scene, output, nullptr, true);
    const auto expected = pbr::resolveCameraViewMatrices(cam, 2.0f,
        pbr::computeHaltonJitter(0, 800, 800));
    assert(same(current.projection, expected.projection));
    assert(near(current.jitter.y, expected.projection[2][1] - current.unjitteredProjection[2][1]));
    assert(same(owner.prepareView(cam, 1, scene, output, nullptr, true).projection, current.projection));
    assert(!same(owner.prepareView(cam, 2, scene, output, nullptr, true).projection, current.projection));
    FrameViews family{};
    family.count = 1; family.layout = PresentationLayout::DesktopMono;
    family.views[0] = current; family.renderSequence = 1; family.targetGeneration = 3;
    ViewOrchestrator::FrameInputs inputs{};
    inputs.present = {.exposure = 1.75f, .curveId = 2, .ditherAmplitude = 0.02f};
    inputs.hasSecondDir = true; inputs.secondDirToLight = {1.0f, 0.0f, 0.0f};
    inputs.secondDirColor = {0.4f, 0.7f, 0.2f};
    inputs.firstDirToSun = {0.0f, 1.0f, 0.0f}; inputs.firstDirColor = {2.0f, 3.0f, 4.0f};
    vk::FrameContext fc{};
    auto write = [&](const math::vec4& wind, float gust, std::uint64_t epoch = 7,
                     bool enabled = true, std::uint64_t mesh = 5) {
        return owner.writeViewUBO(fc, family, 0, inputs, wind, gust, epoch, enabled, mesh);
    };
    auto snapshot = write({3.0f, 4.0f, 0.0f, 8.0f}, 0.4f);
    auto first = owner.m_viewBuffers[0]->value;
    assert(!snapshot.temporalHistoryValid && same(snapshot.frameView.projection, current.projection));
    assert(near(first.presentParams.x, 1.75f) && near(first.presentParams.y, 2.0f) && near(first.presentParams.z, 0.02f));
    assert(first.shadowAtlasParams.z != 0.0f && first.shadowAtlasParams.w != 0.0f);
    assert(near(first.sunColorScatter.x, 2.0f) && near(first.sunColorScatter.y, 3.0f));
    assert(near(first.windParams.x, 3.0f) && near(first.windParams.y, 4.0f) && near(first.windParams.w, 8.0f));
    assert(near(first.gustParams.x, 0.4f) && first.previousWindParams == first.windParams && first.previousGustParams == first.gustParams);
    owner.settleTemporalFrame(0, true);
    family.renderSequence = 2;
    family.views[0] = owner.prepareView(cam, 2, scene, output, nullptr, true);
    snapshot = write({1.0f, 2.0f, 0.0f, 9.0f}, 0.8f);
    auto second = owner.m_viewBuffers[0]->value;
    assert(snapshot.temporalHistoryValid && same(second.prevViewProjection, first.viewProjection));
    assert(second.previousWindParams == first.windParams && second.previousGustParams == first.gustParams);
    owner.settleTemporalFrame(0, false);
    snapshot = write({0.0f, 1.0f, 0.0f, 10.0f}, 0.7f);
    second = owner.m_viewBuffers[0]->value;
    assert(snapshot.temporalHistoryValid && second.previousWindParams == first.windParams);
    owner.settleTemporalFrame(0, true);
    family.renderSequence = 3;
    assert(!write({0, 0, 0, 11}, 0.5f, 8).temporalHistoryValid); // epoch
    assert(!write({0, 0, 0, 11}, 0.5f, 0).temporalHistoryValid); // lost explicit epoch
    assert(!write({0, 0, 0, 11}, 0.5f, 7, false).temporalHistoryValid);
    assert(!write({0, 0, 0, 11}, 0.5f, 7, true, 6).temporalHistoryValid); // shader generation
    family.targetGeneration = 4;
    assert(!write({0, 0, 0, 11}, 0.5f).temporalHistoryValid);
    family.targetGeneration = 3;
    family.layout = PresentationLayout::XR;
    assert(!write({0, 0, 0, 11}, 0.5f).temporalHistoryValid);
    family.layout = PresentationLayout::DesktopMono;
    family.count = 2;
    assert(!write({0, 0, 0, 11}, 0.5f).temporalHistoryValid); // independent count check
    family.count = 1;
    assert(write({0, 0, 0, 11}, 0.5f).temporalHistoryValid);
    owner.settleTemporalFrame(0, true);
    family.renderSequence = 5; // missing accepted sequence
    assert(!write({0, 0, 0, 11}, 0.5f).temporalHistoryValid);
    // The writer must retain the production wind envelope even for finite extremes.
    write({1.0e30f, 1.0e30f, 0.0f, 12.0f}, 1.0f);
    const auto extreme = owner.m_viewBuffers[0]->value;
    assert(glm::length(math::vec3(extreme.windParams)) <= math::kMaxAdmittedWindSpeed);
    assert(extreme.previousWindParams == extreme.windParams);
    // Independent stereo predecessors, then a one-view family on the same
    // target. Reintroducing the second eye must start both views cold.
    ViewOrchestrator stereo;
    FrameViews xr{};
    xr.layout = PresentationLayout::XR; xr.count = 2;
    xr.targetGeneration = 8; xr.renderSequence = 1;
    xr.views[0] = stereo.prepareView(cam, 1, scene, output, nullptr, true);
    Camera rightCam = cam; rightCam.eye.x += 0.3f; rightCam.target.x += 0.3f;
    xr.views[1] = stereo.prepareView(rightCam, 1, scene, output, nullptr, true);
    auto leftCold = stereo.writeViewUBO(fc, xr, 0, inputs, {0, 0, 0, 1}, 1, 0, true, 5);
    auto rightCold = stereo.writeViewUBO(fc, xr, 1, inputs, {0, 0, 0, 1}, 1, 0, true, 5);
    assert(!leftCold.temporalHistoryValid && !rightCold.temporalHistoryValid);
    const auto leftFirst = stereo.m_viewBuffers[0]->value.viewProjection;
    const auto rightFirst = stereo.m_viewBuffers[1]->value.viewProjection;
    assert(!same(leftFirst, rightFirst));
    stereo.settleTemporalFrame(0, true);
    xr.renderSequence = 2;
    assert(stereo.writeViewUBO(fc, xr, 0, inputs, {0, 0, 0, 2}, 1, 0, true, 5).temporalHistoryValid);
    assert(stereo.writeViewUBO(fc, xr, 1, inputs, {0, 0, 0, 2}, 1, 0, true, 5).temporalHistoryValid);
    assert(same(stereo.m_viewBuffers[0]->value.prevViewProjection, leftFirst));
    assert(same(stereo.m_viewBuffers[1]->value.prevViewProjection, rightFirst));
    stereo.settleTemporalFrame(0, true);
    xr.renderSequence = 3; xr.count = 1;
    assert(!stereo.writeViewUBO(fc, xr, 0, inputs, {0, 0, 0, 3}, 1, 0, true, 5).temporalHistoryValid);
    stereo.settleTemporalFrame(0, true);
    xr.renderSequence = 4; xr.count = 2;
    assert(!stereo.writeViewUBO(fc, xr, 0, inputs, {0, 0, 0, 4}, 1, 0, true, 5).temporalHistoryValid);
    assert(!stereo.writeViewUBO(fc, xr, 1, inputs, {0, 0, 0, 4}, 1, 0, true, 5).temporalHistoryValid);
    // Graph demand and the actual upload must use the same resolved controls,
    // including froxel-only requests, missing producers and zero contribution.
    FogPass fogPass{true};
    ScenePass fogScene{&fogPass};
    owner.m_sources.scenePass = &fogScene;
    inputs.clusteredVolumetricFogEnabled = true;
    inputs.tuning.volumetricStrength = 0.4f;
    inputs.tuning.volumetricDistanceDensity = 0.02f;
    inputs.tuning.volumetricNoiseAmplitude = 2.0f;
    inputs.tuning.volumetricInScatterStrength = 3.0f;
    inputs.tuning.volumetricPhaseG = -2.0f;
    snapshot = write({0, 0, 0, 12}, 1.0f);
    auto fogBlock = owner.m_viewBuffers[0]->value;
    assert(snapshot.fog.needsFroxel() && snapshot.fog.needsLightScattering());
    assert(near(fogBlock.volParams.x, snapshot.fog.strength));
    assert(near(fogBlock.volTint.w, snapshot.fog.scattering.noiseAmplitude));
    assert(near(fogBlock.sunColorScatter.w, snapshot.fog.scattering.inScatterStrength));
    assert(near(fogBlock.sunDirParam.w, snapshot.fog.scattering.phaseG));
    assert(near(fogBlock.sunColorScatter.x, 2.0f)); // preserve production radiance
    fogPass.available = false;
    snapshot = write({0, 0, 0, 12}, 1.0f);
    assert(snapshot.fog.effective == FogMode::Analytical && !snapshot.fog.needsFroxel());
    assert(near(owner.m_viewBuffers[0]->value.volParams.x, 0.4f));
    inputs.tuning.volumetricStrength = 0.0f;
    snapshot = write({0, 0, 0, 12}, 1.0f);
    fogBlock = owner.m_viewBuffers[0]->value;
    assert(snapshot.fog.effective == FogMode::Disabled);
    assert(fogBlock.volParams.x == 0.0f && fogBlock.sunColorScatter.w == 0.0f && fogBlock.volTint.w == 0.0f);
    std::puts("View temporal writer: checks passed");
}
'''
cpp = work / "view_temporal_writer.cpp"
cpp.write_text(program)
binary = work / "view_temporal_writer"
glm = os.environ.get("MGFX_TEST_GLM_INCLUDE", str(root / "build/mgfx-core-system/_deps/glm-src"))
glm_args = [part for path in glm.split(";") if path for part in ("-isystem", path)]
env = dict(os.environ, TMPDIR=str(work))
subprocess.run(["c++", "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-pedantic",
                "-I", str(root / "mGFX/include"), *glm_args, str(cpp), "-o", str(binary)],
               cwd=root, env=env, check=True, timeout=30)
subprocess.run([str(binary)], cwd=root, env=env, check=True, timeout=5)

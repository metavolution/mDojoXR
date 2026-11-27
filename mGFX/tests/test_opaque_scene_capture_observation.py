"""Exercise Engine's actual capture observation with committed-target doubles.

This checks publication and layout identity, not Vulkan allocation, image
contents, submission, or shader sampling. Temporary build artifacts stay in
the project tree.
"""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    for end in range(brace + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if not depth:
            return source[start:end + 1]
    raise AssertionError("unclosed function " + signature)


STUB = r'''
#include <mgfx/OpaqueSceneCapturePolicy.h>
#include <mgfx/SceneTargetShape.h>
#include <cassert>
#include <cstdint>
#include <optional>
#include <vector>

namespace mgfx {
struct Target { VkImage image{}; VkImageView view{}; VkExtent2D extent{}; std::uint32_t mipLevels=0; };
struct HDRPass {
    struct Config { OpaqueSceneCaptureMode opaqueSceneCaptureMode=OpaqueSceneCaptureMode::HalfResolutionPyramid;
                    VkSampleCountFlagBits samples=VK_SAMPLE_COUNT_1_BIT; } cfg;
    std::uint32_t opaqueViewCount=2;
    std::vector<Target> color=std::vector<Target>(4), depth=std::vector<Target>(4), interval=std::vector<Target>(4);
    const Config& config() const { return cfg; }
    bool opaqueViewActive(std::uint32_t view) const noexcept { return view < opaqueViewCount; }
    const Target& opaqueSceneTarget(std::uint32_t f, std::uint32_t v) const {
        assert(opaqueViewActive(v)); return color.at(f*2+v);
    }
    const Target& opaqueDepthTarget(std::uint32_t f, std::uint32_t v) const {
        assert(opaqueViewActive(v));
        return (cfg.samples==VK_SAMPLE_COUNT_4_BIT ? interval : depth).at(f*2+v);
    }
};
struct PostProcessPipeline {
    HDRPass* hdr{}; std::uint64_t generation=0;
    HDRPass* hdrPass() const { return hdr; }
    std::uint64_t targetGeneration() const { return generation; }
};
struct SceneTargets {
    SceneTargetShape targetShape{}; std::uint64_t generationValue=0;
    const SceneTargetShape& shape() const { return targetShape; }
    std::uint64_t generation() const { return generationValue; }
};
struct Engine {
    struct OpaqueSceneCaptureObservation {
        OpaqueSceneCaptureMode requested=OpaqueSceneCaptureMode::HalfResolutionPyramid;
        std::optional<OpaqueSceneCaptureMode> effective;
        bool resourcesAvailable=false; VkExtent2D extent{};
        std::uint32_t mipLevels=0; std::uint64_t targetGeneration=0;
        OpaqueDepthEncoding depthEncoding=OpaqueDepthEncoding::Scalar;
    };
    struct { OpaqueSceneCaptureMode opaqueSceneCaptureMode=OpaqueSceneCaptureMode::HalfResolutionPyramid;
             std::uint32_t framesInFlight=2; } m_cfg;
    struct { bool opaqueSceneCapture=false; } m_presentationAttachmentPlan;
    PostProcessPipeline* m_postPipeline{};
    SceneTargets m_sceneTargets;
    OpaqueSceneCaptureObservation opaqueSceneCaptureObservation(std::uint32_t viewSlot=0) const noexcept;
};
// IMPLEMENTATION
} // namespace mgfx
'''


HARNESS = r'''
using namespace mgfx;
static void unavailable(const Engine::OpaqueSceneCaptureObservation& observation) {
    assert(!observation.resourcesAvailable && !observation.effective &&
           observation.targetGeneration==0 && observation.mipLevels==0 &&
           observation.extent.width==0 && observation.extent.height==0);
}
static void populate(HDRPass& hdr, OpaqueSceneCaptureMode mode) {
    hdr.cfg.opaqueSceneCaptureMode=mode;
    const bool half=mode==OpaqueSceneCaptureMode::HalfResolutionPyramid;
    for (unsigned frame=0;frame<2;++frame) for (unsigned view=0;view<2;++view) {
        auto& c=hdr.color[frame*2+view]; auto& d=hdr.depth[frame*2+view];
        c.image=reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(10+frame*2+view));
        c.view=reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(20+frame*2+view));
        c.extent=half ? VkExtent2D{1788,1006} : VkExtent2D{3577,2013}; c.mipLevels=3;
        d.image=reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(30+frame*2+view));
        d.view=reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(40+frame*2+view));
        d.extent={3577,2013};
        auto& interval=hdr.interval[frame*2+view];
        interval.image=reinterpret_cast<VkImage>(static_cast<std::uintptr_t>(50+frame*2+view));
        interval.view=reinterpret_cast<VkImageView>(static_cast<std::uintptr_t>(60+frame*2+view));
        interval.extent={3577,2013};
    }
}
int main() {
    Engine engine; HDRPass hdr; PostProcessPipeline post{&hdr,7};
    engine.m_presentationAttachmentPlan.opaqueSceneCapture=true;
    engine.m_postPipeline=&post; engine.m_sceneTargets.generationValue=7;
    engine.m_sceneTargets.targetShape.viewCount=2;
    engine.m_sceneTargets.targetShape.viewExtents={VkExtent2D{3577,2013},VkExtent2D{3577,2013}};
    for (auto mode : {OpaqueSceneCaptureMode::HalfResolutionPyramid, OpaqueSceneCaptureMode::FullResolutionReference}) {
        engine.m_cfg.opaqueSceneCaptureMode=mode; populate(hdr,mode);
        const bool half=mode==OpaqueSceneCaptureMode::HalfResolutionPyramid;
        for (unsigned view=0;view<2;++view) {
            auto actual=engine.opaqueSceneCaptureObservation(view);
            assert(actual.resourcesAvailable && actual.requested==mode && actual.effective==mode);
            assert(actual.targetGeneration==7 && actual.mipLevels==3);
            assert(actual.depthEncoding==OpaqueDepthEncoding::Scalar);
            assert(actual.extent.width==(half?1788u:3577u) && actual.extent.height==(half?1006u:2013u));
        }
        unavailable(engine.opaqueSceneCaptureObservation(2));
        hdr.color[2].mipLevels=1;
        unavailable(engine.opaqueSceneCaptureObservation(0));
        populate(hdr,mode); hdr.color[2].extent.width++;
        unavailable(engine.opaqueSceneCaptureObservation(0));
        populate(hdr,mode); hdr.color[2].view=VK_NULL_HANDLE;
        unavailable(engine.opaqueSceneCaptureObservation(0));
        populate(hdr,mode); hdr.depth[2].extent.height--;
        unavailable(engine.opaqueSceneCaptureObservation(0));
        populate(hdr,mode); hdr.depth[2].image=VK_NULL_HANDLE;
        unavailable(engine.opaqueSceneCaptureObservation(0));
    }
    hdr.cfg.samples=VK_SAMPLE_COUNT_4_BIT;
    populate(hdr,OpaqueSceneCaptureMode::HalfResolutionPyramid);
    auto multisampled=engine.opaqueSceneCaptureObservation();
    assert(multisampled.resourcesAvailable && multisampled.depthEncoding==OpaqueDepthEncoding::SampleInterval);
    hdr.opaqueViewCount=1;
    // The base shape and even stale target handles cannot make an inactive
    // optional view observable. Its accessors must never be called.
    unavailable(engine.opaqueSceneCaptureObservation(1));
    assert(engine.opaqueSceneCaptureObservation(0).resourcesAvailable);
    hdr.cfg.samples=VK_SAMPLE_COUNT_1_BIT;
    unavailable(engine.opaqueSceneCaptureObservation(1));
    assert(engine.opaqueSceneCaptureObservation(0).resourcesAvailable);
    hdr.cfg.samples=VK_SAMPLE_COUNT_4_BIT;
    hdr.opaqueViewCount=2;
    hdr.interval[2].view=VK_NULL_HANDLE;
    unavailable(engine.opaqueSceneCaptureObservation());
    populate(hdr,OpaqueSceneCaptureMode::HalfResolutionPyramid);
    hdr.cfg.samples=VK_SAMPLE_COUNT_1_BIT;
    populate(hdr,OpaqueSceneCaptureMode::HalfResolutionPyramid);
    engine.m_cfg.opaqueSceneCaptureMode=OpaqueSceneCaptureMode::FullResolutionReference;
    auto mismatch=engine.opaqueSceneCaptureObservation();
    assert(mismatch.resourcesAvailable && mismatch.requested==OpaqueSceneCaptureMode::FullResolutionReference &&
           mismatch.effective==OpaqueSceneCaptureMode::HalfResolutionPyramid);
    post.generation=8; unavailable(engine.opaqueSceneCaptureObservation());
    post.generation=0; engine.m_sceneTargets.generationValue=0;
    unavailable(engine.opaqueSceneCaptureObservation());
    post.generation=7; engine.m_sceneTargets.generationValue=7;
    post.hdr=nullptr; unavailable(engine.opaqueSceneCaptureObservation());
    post.hdr=&hdr; engine.m_postPipeline=nullptr;
    unavailable(engine.opaqueSceneCaptureObservation());
    engine.m_postPipeline=&post; engine.m_presentationAttachmentPlan.opaqueSceneCapture=false;
    unavailable(engine.opaqueSceneCaptureObservation());
}
'''


class OpaqueSceneCaptureObservation(unittest.TestCase):
    def test_actual_observation(self):
        compiler = shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        source = (ROOT / "mGFX/src/Engine.cpp").read_text()
        body = function(source, "Engine::opaqueSceneCaptureObservation(")
        # Return type is immediately before the extracted method name.
        body = "Engine::OpaqueSceneCaptureObservation\n" + body
        output = ROOT / "build-slice-checks/water-detail/capture-observation"
        output.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="capture-observation-", dir=output) as tmp:
            path = Path(tmp)
            (path / "test.cpp").write_text(STUB.replace("// IMPLEMENTATION", body) + HARNESS)
            subprocess.run([compiler, "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(ROOT / "mGFX/include"),
                            str(path / "test.cpp"), "-o", str(path / "test")], check=True,
                           env=dict(os.environ, TMPDIR=str(path)))
            subprocess.run([str(path / "test")], check=True)


if __name__ == "__main__":
    unittest.main()

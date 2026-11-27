"""Exercise the real post-depth descriptor updater with a native-call sink."""
from pathlib import Path
import os
import subprocess

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 1
    for end in range(brace + 1, len(source)):
        depth += (source[end] == "{") - (source[end] == "}")
        if depth == 0:
            return source[start:end + 1]
    raise AssertionError("unclosed function")


STUB = r'''
#include "mgfx/PresentationResourceKey.h"
#include <vulkan/vulkan.h>
#include <cassert>
#include <vector>

struct Write { VkDescriptorSet set; VkImageView view; VkSampler sampler; VkImageLayout layout; };
std::vector<Write> writes;
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(
    VkDevice, uint32_t count, const VkWriteDescriptorSet* updates,
    uint32_t, const VkCopyDescriptorSet*) {
    assert(count == 1 && updates[0].dstBinding == 2 && updates[0].descriptorCount == 1 &&
           updates[0].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER);
    const auto& info = *updates[0].pImageInfo;
    writes.push_back({updates[0].dstSet, info.imageView, info.sampler, info.imageLayout});
}
namespace mgfx {
namespace pbr { constexpr unsigned kPostDepthBinding = 2; }
struct Device { VkDevice logical() { return {}; } };
struct Context { Device dev; Device& device() { return dev; } };
struct PostProcessPass {
    struct Bound { VkImageView depthView{}; VkSampler depthSampler{}; };
    Context* m_ctx; unsigned m_framesInFlight = 2;
    std::vector<VkDescriptorSet> m_postSets;
    std::vector<Bound> m_boundHandles;
    void updateDepthDescriptor(std::uint32_t, std::uint32_t, VkImageView, VkSampler) noexcept;
};
// IMPLEMENTATION
}
'''

HARNESS = r'''
int main() {
    using namespace mgfx;
    Context ctx; PostProcessPass pass{&ctx};
    for (std::uintptr_t i = 1; i <= 4; ++i)
        pass.m_postSets.push_back(reinterpret_cast<VkDescriptorSet>(i));
    pass.m_boundHandles.resize(4);
    auto stub = reinterpret_cast<VkImageView>(10);
    auto real0 = reinterpret_cast<VkImageView>(11);
    auto real1 = reinterpret_cast<VkImageView>(12);
    auto sampler = reinterpret_cast<VkSampler>(20);
    pass.updateDepthDescriptor(0, 0, stub, sampler);
    pass.updateDepthDescriptor(0, 0, stub, sampler);
    assert(writes.size() == 1 && writes.back().view == stub &&
           writes.back().layout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    pass.updateDepthDescriptor(0, 0, real0, sampler);
    pass.updateDepthDescriptor(1, 0, real1, sampler);
    pass.updateDepthDescriptor(1, 0, real1, sampler);
    assert(writes.size() == 3 && writes[1].set == pass.m_postSets[0] &&
           writes[2].set == pass.m_postSets[2]);
    pass.updateDepthDescriptor(0, 0, stub, sampler);
    assert(writes.size() == 4 && pass.m_boundHandles[2].depthView == real1);
    pass.updateDepthDescriptor(2, 0, real0, sampler);
    pass.updateDepthDescriptor(0, 2, real0, sampler);
    pass.updateDepthDescriptor(0, 0, VK_NULL_HANDLE, sampler);
    assert(writes.size() == 4);
}
'''


def main():
    source = (ROOT / "mGFX/src/PostProcessPass.cpp").read_text()
    body = function(source, "void PostProcessPass::updateDepthDescriptor(")
    out = ROOT / "build-slice-checks/post-depth-descriptor"
    out.mkdir(parents=True, exist_ok=True)
    cpp = out / "fixture.cpp"
    cpp.write_text(STUB.replace("// IMPLEMENTATION", body) + HARNESS)
    exe = out / "fixture"
    subprocess.run(["c++", "-std=c++20", "-I", str(ROOT / "mGFX/include"),
                    str(cpp), "-o", str(exe)], check=True, cwd=ROOT,
                   env={**os.environ, "TMPDIR": str(out)})
    subprocess.run([str(exe)], check=True, cwd=ROOT)
    print("post-depth descriptor slot cache passed")


if __name__ == "__main__":
    main()

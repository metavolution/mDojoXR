"""Exercise actual post normal-descriptor publication and admission without a device."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]

FIXTURE = r'''
#include "mgfx/PresentationResourceKey.h"
#include "mgfx/pbr/RenderSchema.h"
#include <vulkan/vulkan.h>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

template<class T> T fake(std::uintptr_t n) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(n);
    else return static_cast<T>(n);
}
struct CapturedWrite { VkDescriptorSet set; std::uint32_t binding; VkImageView view; VkSampler sampler; VkImageLayout layout; };
static std::vector<CapturedWrite> writes;
extern "C" VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(VkDevice, std::uint32_t count,
        const VkWriteDescriptorSet* info, std::uint32_t, const VkCopyDescriptorSet*) {
    for (std::uint32_t i=0; i<count; ++i) {
        const auto& w=info[i];
        if (w.descriptorCount != 1 || w.descriptorType != VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER || !w.pImageInfo)
            throw std::runtime_error("unexpected descriptor write");
        writes.push_back({w.dstSet, w.dstBinding, w.pImageInfo->imageView, w.pImageInfo->sampler, w.pImageInfo->imageLayout});
    }
}
namespace mgfx {
struct Device { VkDevice logical() const { return fake<VkDevice>(1); } };
struct Context { Device dev; const Device& device() const { return dev; } };
struct PostProcessPass {
    struct BoundDescriptorHandles {
        VkImageView hdrView=VK_NULL_HANDLE; VkSampler hdrSampler=VK_NULL_HANDLE;
        VkImageView depthView=VK_NULL_HANDLE; VkSampler depthSampler=VK_NULL_HANDLE;
        VkImageView normalsView=VK_NULL_HANDLE; VkSampler normalsSampler=VK_NULL_HANDLE;
        VkBuffer exposureBuffer=VK_NULL_HANDLE;
    };
    struct { bool pipeline=true; } m_post;
    std::uint32_t m_framesInFlight=2;
    std::vector<VkDescriptorSet> m_postSets{fake<VkDescriptorSet>(10),fake<VkDescriptorSet>(11),fake<VkDescriptorSet>(12),fake<VkDescriptorSet>(13)};
    std::vector<BoundDescriptorHandles> m_boundHandles=std::vector<BoundDescriptorHandles>(4);
    Context context; Context* m_ctx=&context;
    VkDescriptorSet descriptorSet(std::uint32_t frame,std::uint32_t view) const { return m_postSets[PresentationResourceKey{frame,view}.index(m_framesInFlight)]; }
    bool hasNormalsDescriptor(PresentationResourceKey,VkImageView,VkSampler) const noexcept;
    void updateDepthAndNormalsDescriptor(std::uint32_t,std::uint32_t,VkImageView,VkSampler,VkImageView,VkSampler) noexcept;
    void updateDepthDescriptor(std::uint32_t,std::uint32_t,VkImageView,VkSampler) noexcept;
};
#include "normal_bodies.inc"
}
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int main(int argc,char** argv) try {
    const std::string_view selected = argc>1 ? argv[1] : "";
    const auto run=[&](std::string_view name) { return selected.empty() || selected==name; };
    mgfx::PostProcessPass p;
    const auto d0=fake<VkImageView>(20), d1=fake<VkImageView>(21);
    const auto n0=fake<VkImageView>(30), n1=fake<VkImageView>(31);
    const auto ds0=fake<VkSampler>(40), ds1=fake<VkSampler>(41);
    const auto ns0=fake<VkSampler>(50), ns1=fake<VkSampler>(51);
    p.updateDepthAndNormalsDescriptor(0,1,d0,ds0,n0,ns0);
    p.updateDepthAndNormalsDescriptor(1,0,d1,ds1,n1,ns1);
    check(writes.size()==4 && writes[0].set==p.m_postSets[1] && writes[0].binding==mgfx::pbr::kPostDepthBinding && writes[0].view==d0 && writes[0].sampler==ds0 && writes[1].set==p.m_postSets[1] && writes[1].binding==mgfx::pbr::kPostNormalBinding && writes[1].view==n0 && writes[1].sampler==ns0 && writes[1].layout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL && writes[3].set==p.m_postSets[2] && writes[3].binding==mgfx::pbr::kPostNormalBinding && writes[3].view==n1 && writes[3].sampler==ns1, "descriptor publication");
    check(p.hasNormalsDescriptor({0,1},n0,ns0) && p.hasNormalsDescriptor({1,0},n1,ns1), "published binding rejected");
    if (run("view")) check(!p.hasNormalsDescriptor({0,1},n1,ns0), "wrong view accepted");
    if (run("sampler")) check(!p.hasNormalsDescriptor({0,1},n0,ns1), "wrong sampler accepted");
    if (!selected.empty()) return 0;
    check(!p.hasNormalsDescriptor({1,0},n0,ns0) && !p.hasNormalsDescriptor({0,0},n0,ns0), "wrong slot accepted");
    check(!p.hasNormalsDescriptor({2,0},n0,ns0) && !p.hasNormalsDescriptor({0,2},n0,ns0), "out-of-range key accepted");
    check(!p.hasNormalsDescriptor({0,1},VK_NULL_HANDLE,ns0) && !p.hasNormalsDescriptor({0,1},n0,VK_NULL_HANDLE), "null query accepted");
    p.m_post.pipeline=false; check(!p.hasNormalsDescriptor({0,1},n0,ns0), "missing pipeline accepted"); p.m_post.pipeline=true;
    const auto savedSet=p.m_postSets[1]; p.m_postSets[1]=VK_NULL_HANDLE; check(!p.hasNormalsDescriptor({0,1},n0,ns0), "missing set accepted"); p.m_postSets[1]=savedSet;
    p.m_postSets.resize(1); check(!p.hasNormalsDescriptor({0,1},n0,ns0), "truncated set vector accepted"); p.m_postSets.resize(4); p.m_postSets[1]=savedSet;
    p.m_boundHandles.resize(1); check(!p.hasNormalsDescriptor({0,1},n0,ns0), "truncated cache accepted");
    p.m_boundHandles.resize(4); p.updateDepthAndNormalsDescriptor(0,1,d0,ds0,n0,ns0);
    const auto before=writes.size(); p.updateDepthAndNormalsDescriptor(0,1,d0,ds0,n0,ns0);
    check(writes.size()==before, "unchanged descriptors were rewritten");
    p.updateDepthDescriptor(0,1,d1,ds1);
    check(writes.size()==before+1 && writes.back().set==savedSet && writes.back().binding==mgfx::pbr::kPostDepthBinding && writes.back().view==d1 && writes.back().sampler==ds1 && p.hasNormalsDescriptor({0,1},n0,ns0), "depth-only update changed normal binding");
    std::cout << "normal descriptor admission passed\n"; return 0;
} catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
'''


def run(command, scratch, expected=0, contains=None):
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(scratch)), text=True, capture_output=True, timeout=90)
    if result.returncode != expected or (contains is not None and contains not in result.stderr):
        raise AssertionError(f"unexpected status {result.returncode}: {shlex.join(command)}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip())
    if contains:
        print(f"negative control detected: {contains}")


def main():
    start = time.monotonic()
    source = (ROOT / "mGFX/src/PostProcessPass.cpp").read_text()
    bodies = "\n\n".join(block(source, marker) for marker in [
        "bool PostProcessPass::hasNormalsDescriptor(",
        "void PostProcessPass::updateDepthAndNormalsDescriptor(",
        "void PostProcessPass::updateDepthDescriptor(",
    ]) + "\n"
    controls = [
        ("view", "m_boundHandles[idx].normalsView == normalsView", "true", "wrong view accepted"),
        ("sampler", "m_boundHandles[idx].normalsSampler == normalsSampler", "true", "wrong sampler accepted"),
    ]
    with tempfile.TemporaryDirectory(prefix="normal-descriptor-admission-", dir=ROOT) as directory:
        out = Path(directory)
        (out / "fixture.cpp").write_text(FIXTURE)
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-O0", "-g", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I", str(out), "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "build/mgfx-core-system/_deps/glm-src")]
        def build(name, code):
            (out / "normal_bodies.inc").write_text(code)
            binary = out / name
            run(compiler + flags + [str(out / "fixture.cpp"), "-o", str(binary)], out)
            return str(binary)
        run([build("normal", bodies)], out)
        for name, old, new, message in controls:
            getter = block(source, "bool PostProcessPass::hasNormalsDescriptor(")
            if getter.count(old) != 1:
                raise AssertionError(f"mutation target is not unique: {old}")
            mutant = bodies.replace(getter, getter.replace(old, new, 1), 1)
            run([build(name, mutant), name], out, expected=1, contains=message)
    print(f"normal descriptor admission and {len(controls)} mutation controls passed ({time.monotonic()-start:.1f}s)")


if __name__ == "__main__":
    main()

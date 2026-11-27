"""Compile real pass headers and reject dependencies on their former owners."""
import os
from pathlib import Path
import shlex
import subprocess


root = Path(__file__).resolve().parents[2]
compiler = shlex.split(os.environ.get("CXX", "c++"))
glm = os.environ.get("MGFX_TEST_GLM_INCLUDE", str(root / "build/mgfx-launcher/_deps/glm-src"))
flags = ["-std=c++23", "-DGLM_ENABLE_EXPERIMENTAL", "-DGLM_FORCE_DEPTH_ZERO_TO_ONE",
         "-DGLM_FORCE_RADIANS", "-I", str(root / "mGFX/include"),
         "-I", str(root / "mGFX/src"), "-I", glm]
if native_include := os.environ.get("MGFX_TEST_VULKAN_INCLUDE"):
    flags += ["-I", native_include]

contracts = r'''
#include <type_traits>
static_assert(std::is_same_v<std::underlying_type_t<mgfx::MeshAmbientProbe>, std::uint8_t>);
static_assert(static_cast<unsigned>(mgfx::MeshAmbientProbe::Stable) == 0);
static_assert(static_cast<unsigned>(mgfx::MeshAmbientProbe::Zero) == 1);
static_assert(static_cast<unsigned>(mgfx::MeshAmbientProbe::AnalyticalSky) == 2);
static_assert(static_cast<unsigned>(mgfx::MeshAmbientProbe::EnvironmentIrradiance) == 3);
static_assert(mgfx::MeshPass::DrawBindingState{}.material == mgfx::kInvalidMaterial);
static_assert(mgfx::MeshPass::DrawBindingState{}.instanceBuffer == VK_NULL_HANDLE);
static_assert(!mgfx::MeshPass::DrawBindingState{}.instanceBound);
static_assert(mgfx::MeshPass::DrawBindingState{}.vertexBuffer == VK_NULL_HANDLE);
static_assert(!mgfx::MeshPass::DrawBindingState{}.vertexBound);
static_assert(mgfx::MeshPass::DrawBindingState{}.indexBuffer == VK_NULL_HANDLE);
static_assert(!mgfx::MeshPass::DrawBindingState{}.pushConstantsBound);
'''

for header, forbidden in (
    ("MeshPass.h", [root / "mGFX/include/mgfx/Engine.h"]),
    ("ShadowPass.h", [root / "mGFX/include/mgfx/Engine.h", root / "mGFX/src/MeshPass.h"]),
    ("PlanarReflectionPass.h", [root / "mGFX/include/mgfx/Engine.h",
                               root / "mGFX/src/MeshPass.h", root / "mGFX/include/mgfx/FrameOrchestrator.h"]),
):
    # The first include must stand alone: no preincluded owner can mask a leak.
    source = f'#include "{header}"\n'
    if header == "MeshPass.h":
        source += contracts + '\nstatic_assert(mgfx::MeshPassConfig{}.ambientProbe == mgfx::MeshAmbientProbe::Stable);\n'
    elif header == "ShadowPass.h":
        source += r'''
#include <type_traits>
using ExpectedRegister = void (mgfx::ShadowPass::*)(mgfx::vk::RenderGraph&,
    const mgfx::vk::FrameContext&, VkDescriptorSet, const mgfx::FrameDrawIndex&,
    bool, mgfx::ShadowPass::DrawBucketSource);
static_assert(std::is_same_v<decltype(&mgfx::ShadowPass::registerPasses), ExpectedRegister>);
'''
    else:
        source += r'''
#include <type_traits>
using ExpectedRegister = mgfx::vk::ResourceID (mgfx::PlanarReflectionPass::*)(
    mgfx::vk::RenderGraph&, const std::string&, std::uint32_t, std::uint32_t,
    VkExtent2D, float, float, VkDescriptorSet, const mgfx::pbr::ViewBlock&,
    VkImageView, VkSampler, const std::vector<mgfx::Drawable::Item>&,
    mgfx::MaterialLibrary*,
    const std::array<mgfx::vk::ResourceID, mgfx::pbr::kNumShadowCascades>&,
    mgfx::vk::ResourceID, mgfx::vk::ResourceID, mgfx::vk::ResourceID, std::uint64_t);
static_assert(std::is_same_v<decltype(&mgfx::PlanarReflectionPass::registerPass), ExpectedRegister>);
static_assert(std::is_constructible_v<mgfx::PlanarReflectionPass,
    mgfx::vk::Context&, mgfx::vk::DescriptorAllocator&, VkDescriptorSetLayout,
    VkDescriptorSetLayout, VkFormat, VkFormat, std::uint32_t>);
static_assert(std::is_constructible_v<mgfx::PlanarReflectionPass,
    mgfx::vk::Context&, mgfx::vk::DescriptorAllocator&, VkDescriptorSetLayout,
    VkDescriptorSetLayout, VkFormat, VkFormat, std::uint32_t, bool, bool,
    mgfx::IndirectDrawRecordingPolicy>);
'''
    subprocess.run(compiler + flags + ["-fsyntax-only", "-x", "c++", "-"],
                   input=source, text=True, cwd=root, check=True)
    dependencies = subprocess.run(compiler + flags + ["-MM", "-MT", "boundary", "-x", "c++", "-"],
                                  input=source, text=True, cwd=root, check=True,
                                  capture_output=True).stdout
    paths = {Path(p).resolve() for p in shlex.split(dependencies.replace("\\\n", " "))[1:]}
    for path in forbidden:
        if path in paths:
            raise AssertionError(f"{header} regained forbidden dependency: {path.relative_to(root)}")
    local_paths = {p for p in paths if p.is_relative_to(root / "mGFX")}
    print(f"{header}: standalone contract and dependency closure passed ({len(local_paths)} local headers)", flush=True)

# The Engine API retains its existing spelling without a duplicate enum.
subprocess.run(compiler + flags + ["-fsyntax-only", "-x", "c++", "-"], input=r'''
#include "mgfx/Engine.h"
#include <type_traits>
static_assert(std::is_same_v<mgfx::Engine::MeshAmbientProbe, mgfx::MeshAmbientProbe>);
''', text=True, cwd=root, check=True)
print("Engine ambient alias: identical shared type", flush=True)

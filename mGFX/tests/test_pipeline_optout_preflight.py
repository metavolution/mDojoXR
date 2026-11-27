"""Exercise Engine's actual construction preflight with native operations doubled."""
from pathlib import Path
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "mGFX/src/Engine.cpp").read_text()
header = (ROOT / "mGFX/include/mgfx/Engine.h").read_text()


def function(text, marker):
    assert text.count(marker) == 1, marker
    start = text.index(marker)
    brace = text.index("{", start)
    depth = 0
    for token in re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{}]', text[brace:], re.S):
        if token.group() == "{":
            depth += 1
        elif token.group() == "}":
            depth -= 1
            if depth == 0:
                return text[start:brace + token.end()]
    raise AssertionError("unclosed function")


preflight = function(source, "[[nodiscard]] const Engine::Config& requireCompatibleNativeShading(")
rate_policy = function((ROOT / "mGFX/include/mgfx/RenderQuality.h").read_text(),
                       "constexpr bool resolveVariableRateShadingEnabled(")
defaults = []
for field in ("compactInstancePipelines", "opaqueAlphaMaskPipelines"):
    matches = re.findall(rf"\bbool\s+{field}\s*=\s*(?:true|false)\s*;", header)
    assert len(matches) == 1, field
    defaults.append(matches[0])

# Check the real constructor feeds cfg into the preflight before its context and
# native-owner initializers, and forwards both choices to the draw index.
ctor_start = source.index("Engine::Engine(vk::Context& ctx, vk::FrameLoop& loop, const Config& cfg)")
ctor_end = source.index(" {", ctor_start)
ctor = source[ctor_start:ctor_end]
assert re.search(r":\s*m_cfg\(requireCompatibleNativeShading\(ctx, cfg\)\)", ctor)
assert ctor.index("m_cfg(") < ctor.index("m_ctx(") < ctor.index("m_asyncUploader(")
assert re.search(r"m_frameDrawIndex\(.*?cfg\.compactInstancePipelines\s*,\s*cfg\.opaqueAlphaMaskPipelines\s*,", ctor, re.S)
assert "declaredOpaqueAlphaMaskRecipes(cfg.meshRecipes).lanes" in ctor
assert re.search(r"\bConfig\s+m_cfg\s*;", header)
assert re.search(r"\bMeshRecipeCapabilities\s+meshRecipes\s*\{\s*\}\s*;", header)
assert header.index("Config                            m_cfg;") < header.index("vk::Context*                      m_ctx")

prefix = r'''
#include "mgfx/MeshRecipeReport.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>
namespace mgfx {
constexpr int VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT = 1;
namespace vk {
struct Plan { bool fragmentDensityMap = false; };
enum class FragmentDensityUnavailableReason { ShadingRateDeviceConflict, DensityRenderPathIncomplete };
struct FragmentDensityUnavailable : std::runtime_error {
    FragmentDensityUnavailableReason reason;
    FragmentDensityUnavailable(FragmentDensityUnavailableReason r, const char* text)
        : std::runtime_error(text), reason(r) {}
};
bool fragmentDensityConflictsWithShadingRate(Plan p, bool shading) { return p.fragmentDensityMap && shading; }
struct Device {
    mutable int queries = 0;
    Plan plan{};
    bool supports = false;
    Plan fragmentDensityDevicePlan() const { ++queries; return plan; }
    bool supportsFragmentShadingRate() const { ++queries; return supports; }
};
struct Foveation { int requestedColorImageFlags = 0; };
struct XR { Foveation state{}; const Foveation* fixedFoveationState() const { return &state; } };
struct Context {
    mutable int queries = 0;
    Device d{};
    const XR* xr = nullptr;
    const Device& device() const { ++queries; return d; }
    const XR* xrSwapchain() const { ++queries; return xr; }
};
}
''' + rate_policy + r'''
struct Quality {
    bool variableRateShadingEnabled = false;
    bool translucentEnabled = false;
    bool invalid = false;
    void validateProductionPolicy() const { if (invalid) throw std::logic_error("quality"); }
};
struct Engine { struct Config {
    Quality quality{};
    MeshRecipeCapabilities meshRecipes{};
'''+ "\n".join(defaults) + r'''
}; };
void requireValidEngineConfig(const Engine::Config&) {}
'''

checks = r'''
void check(bool ok, const char* message) { if (!ok) { std::cerr << message << '\n'; std::exit(1); } }
int run() {
    Engine::Config defaults{};
    check(defaults.compactInstancePipelines && defaults.opaqueAlphaMaskPipelines, "production defaults must enable both families");
    check(!defaults.meshRecipes.selectOpaqueAlphaMaskRecipes, "selected mask default changed");
    // Cold solid modes require an allowed declaration, an initial subset and
    // opaque-only/non-authoring ownership. All refusals precede device access.
    for (auto mode : {OpaqueSolidPreparationStrategy::ExperimentalRequests,
                      OpaqueSolidPreparationStrategy::CompiledDemand}) {
        Engine::Config cold{};
        cold.meshRecipes.enabled = true;
        cold.meshRecipes.selectOpaqueSolidRecipes = true;
        cold.meshRecipes.opaqueSolidPreparation = mode;
        cold.meshRecipes.opaqueSolidRecipeLanes = 3u;
        for (unsigned initial : {0u, 1u, 3u}) {
            cold.meshRecipes.initialOpaqueSolidRecipeLanes = initial;
            vk::Context context{};
            check(&requireCompatibleNativeShading(context, cold) == &cold, "valid cold selection refused");
            check(initialOpaqueSolidRecipes(cold.meshRecipes).lanes == initial, "initial solid selection lost");
            check(context.queries > 0 && context.d.queries > 0, "valid cold selection skipped device policy");
        }
        cold.meshRecipes.initialOpaqueSolidRecipeLanes = 1u;
        const auto refuse = [&](const Engine::Config& cfg, const char* message) {
            vk::Context context{};
            bool rejected = false;
            try { (void)requireCompatibleNativeShading(context, cfg); }
            catch (const std::invalid_argument&) { rejected = true; }
            check(rejected, message);
            check(context.queries == 0 && context.d.queries == 0, "cold refusal queried native state");
        };
        auto bad = cold; bad.meshRecipes.initialOpaqueSolidRecipeLanes = 4u; refuse(bad, "initial superset admitted");
        bad = cold; bad.meshRecipes.enabled = false; refuse(bad, "disabled cold mode admitted");
        bad = cold; bad.meshRecipes.selectOpaqueSolidRecipes = false; refuse(bad, "unselected cold mode admitted");
        bad = cold; bad.meshRecipes.literalAuthoring = true; refuse(bad, "authoring cold mode admitted");
        bad = cold; bad.quality.translucentEnabled = true; refuse(bad, "translucent cold mode admitted");
    }
    {
        Engine::Config bad{};
        bad.meshRecipes.opaqueSolidPreparation = static_cast<OpaqueSolidPreparationStrategy>(255);
        vk::Context context{};
        bool rejected = false;
        try { (void)requireCompatibleNativeShading(context, bad); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected && context.queries == 0 && context.d.queries == 0, "invalid cold strategy admission");
        bad.meshRecipes.opaqueSolidPreparation = OpaqueSolidPreparationStrategy::DeclaredGeneration;
        bad.meshRecipes.initialOpaqueSolidRecipeLanes = 1u;
        rejected = false;
        try { (void)requireCompatibleNativeShading(context, bad); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected && context.queries == 0 && context.d.queries == 0, "initial lanes in declared mode admitted");
    }
    // Selected construction has an independent budget and rejects before
    // context queries; literal-reload maxNewPipelines remains independent.
    for (bool enabled : {false, true}) for (bool compact : {false, true})
    for (unsigned budget : {0u, 3u, 4u, 7u, 8u}) {
        Engine::Config selected{};
        selected.meshRecipes.enabled = enabled;
        selected.meshRecipes.selectOpaqueAlphaMaskRecipes = true;
        selected.meshRecipes.alphaMask = true;
        selected.meshRecipes.compact = compact;
        selected.meshRecipes.maxNewOpaqueAlphaMaskPipelines = budget;
        selected.meshRecipes.maxNewPipelines = 0;
        vk::Context context{};
        bool rejected = false;
        try { (void)requireCompatibleNativeShading(context, selected); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected == (!enabled || budget < (compact ? 8u : 4u)), "selected budget admission");
        if (rejected) check(context.queries == 0 && context.d.queries == 0, "selected rejection queried native state");
    }
    for (int compact = 0; compact != 2; ++compact)
    for (int mask = 0; mask != 2; ++mask)
    for (int enabled = 0; enabled != 2; ++enabled)
    for (int declaredCompact = 0; declaredCompact != 2; ++declaredCompact)
    for (int declaredMask = 0; declaredMask != 2; ++declaredMask) {
        Engine::Config cfg{};
        cfg.compactInstancePipelines = compact;
        cfg.opaqueAlphaMaskPipelines = mask;
        cfg.meshRecipes.enabled = enabled;
        cfg.meshRecipes.compact = declaredCompact;
        cfg.meshRecipes.alphaMask = declaredMask;
        vk::Context context{};
        const bool badCompact = enabled && declaredCompact && !compact;
        const bool badMask = enabled && declaredMask && !mask;
        bool rejected = false;
        try {
            const auto& result = requireCompatibleNativeShading(context, cfg);
            check(&result == &cfg, "preflight changed config identity");
        } catch (const std::invalid_argument& e) {
            rejected = true;
            const std::string expected = badCompact ? "declared compact mesh recipes" : "declared opaque alpha-mask recipes";
            check(std::string(e.what()).find(expected) != std::string::npos, "wrong preflight diagnostic");
        }
        check(rejected == (badCompact || badMask), "incompatible declaration admission");
        if (rejected) check(context.queries == 0 && context.d.queries == 0, "native query before rejection");
        else check(context.queries > 0 && context.d.queries > 0, "compatible path skipped native policy");
    }
    // Retain the independent quality and XR density policy boundaries.
    vk::Context context{};
    Engine::Config cfg{};
    cfg.quality.invalid = true;
    try { (void)requireCompatibleNativeShading(context, cfg); check(false, "quality admitted"); }
    catch (const std::logic_error&) { check(context.queries == 0, "quality queried context"); }
    cfg.quality.invalid = false;
    vk::XR xr{};
    context.xr = &xr;
    try { (void)requireCompatibleNativeShading(context, cfg); check(false, "density path admitted"); }
    catch (const vk::FragmentDensityUnavailable& e) {
        check(e.reason == vk::FragmentDensityUnavailableReason::DensityRenderPathIncomplete, "wrong density refusal");
    }
    context.d.plan.fragmentDensityMap = true;
    try { (void)requireCompatibleNativeShading(context, cfg); check(false, "nonsubsampled density admitted"); }
    catch (const vk::FragmentDensityUnavailable& e) {
        check(e.reason == vk::FragmentDensityUnavailableReason::DensityRenderPathIncomplete, "wrong subsampling refusal");
    }
    xr.state.requestedColorImageFlags = VK_IMAGE_CREATE_SUBSAMPLED_BIT_EXT;
    check(&requireCompatibleNativeShading(context, cfg) == &cfg, "valid density path refused");
    return 0;
}
} // namespace mgfx
int main() { return mgfx::run(); }
'''

guards = [
    r'    if \(!config\.compactInstancePipelines && config\.meshRecipes\.enabled &&\s*config\.meshRecipes\.compact\) \{\s*throw std::invalid_argument\([^;]+;\s*\}\n',
    r'    if \(!config\.opaqueAlphaMaskPipelines && config\.meshRecipes\.enabled &&\s*config\.meshRecipes\.alphaMask\) \{\s*throw std::invalid_argument\([^;]+;\s*\}\n',
]
with tempfile.TemporaryDirectory(prefix="pipeline-preflight-", dir=ROOT) as tmp:
    tmp = Path(tmp)
    cases = [("baseline", None), ("compact control", guards[0]), ("mask control", guards[1])]
    if os.environ.get("MGFX_PREFLIGHT_BASELINE_ONLY") == "1":
        cases = cases[:1]
    for name, guard in cases:
        body = preflight
        if guard:
            body, count = re.subn(guard, "", body)
            assert count == 1, name
        cpp, binary = tmp / "fixture.cpp", tmp / "fixture"
        cpp.write_text(prefix + body + checks)
        command = ["c++", "-std=c++23", "-DNDEBUG", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I", str(ROOT / "mGFX/include"), str(cpp), "-o", str(binary)]
        env = {**os.environ, "TMPDIR": str(tmp)}
        subprocess.run(command, check=True, timeout=45, cwd=ROOT, env=env)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10, cwd=ROOT, env=env)
        if guard:
            assert result.returncode == 1 and "incompatible declaration admission" in result.stderr, (name, result.returncode, result.stderr)
        else:
            assert result.returncode == 0, (name, result.returncode, result.stderr)
        print(f"{name}: {'expected rejection detected' if guard else 'passed'}")

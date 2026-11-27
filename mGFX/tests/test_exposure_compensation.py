"""Exercise manual EV packing and the finite sample's options without a GPU."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "build-slice-checks/exposure-compensation"
GLM = ROOT / "build/mgfx-core-system/_deps/glm-src"

CLI = r'''
#include "mgfx/RenderQuality.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string_view>
// SAMPLE OPTIONS
Options parse(std::initializer_list<const char*> values) {
    std::vector<char*> args{const_cast<char*>("sample")};
    for (const char* value : values) args.push_back(const_cast<char*>(value));
    return parseOptions(static_cast<int>(args.size()), args.data());
}
int main() {
    if (parse({}).exposureEV != 0 || parse({"--exposure-ev", "+1"}).exposureEV != 1 ||
        parse({"--exposure-ev", "-0.5"}).exposureEV != -0.5f ||
        parse({"--exposure-ev", "25"}).exposureEV != 25) return 1;
    for (const auto* bad : {"nan", "inf", "-inf", "+", "+-1", "++1", "1x", "1e100"}) {
        bool rejected = false;
        try { (void)parse({"--exposure-ev", bad}); }
        catch (const std::invalid_argument&) { rejected = true; }
        if (!rejected) return 2;
    }
    bool rejected = false;
    try { (void)parse({"--exposure-ev"}); } catch (const std::invalid_argument&) { rejected = true; }
    return rejected ? 0 : 3;
}
'''


def run(command, scratch):
    result = subprocess.run([str(part) for part in command], cwd=ROOT,
                            env=dict(os.environ, TMPDIR=str(scratch)),
                            text=True, capture_output=True, timeout=60)
    if result.returncode:
        raise RuntimeError(f"{shlex.join(map(str, command))}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip(), flush=True)


def check_wiring():
    engine = (ROOT / "mGFX/src/Engine.cpp").read_text()
    pipeline = (ROOT / "mGFX/src/PostProcessPipeline.cpp").read_text()
    frame = block(engine, "vk::FrameOutcome Engine::runFrameFamily(")
    required = ["if (!postIntent.valid())", "const auto framePost = postIntent.resolve(m_runtimePostProcess);",
                "m_postPipeline->setRuntimeSettings(framePost)",
                "pbr::packPostProcessPushConstants(m_cfg.quality, framePost, 0.0f)",
                ".exposure = ppc.exposure"]
    positions = [frame.index(token) for token in required]
    if positions != sorted(positions):
        raise AssertionError("frame intent/DirectForward source wiring order changed")
    noarg = block(pipeline, "pbr::PostProcessPushConstantBlock PostProcessPipeline::resolvePushConstants() const")
    with_config = block(pipeline, "pbr::PostProcessPushConstantBlock PostProcessPipeline::resolvePushConstants(\n    const PostProcessConfig& post) const")
    family = block(pipeline, "void PostProcessPipeline::prepareCompositionFamily(")
    if ("resolvePushConstants(m_runtimeSettings)" not in noarg or
        "pbr::packPostProcessPushConstants(" not in with_config or
        "m_config.quality, post, activeBloomStrength" not in with_config or
        "const auto push = resolvePushConstants();" not in family or
        "prepareView(key, view, push, viewSettings)" not in family):
        raise AssertionError("HDR composition source wiring changed")
    print("PASS DirectForward and HDR source wiring (static inspection)", flush=True)


def main():
    check_wiring()
    demo = (ROOT / "mGFX/demo/post_colorvision/main.cpp").read_text()
    if demo.index("const auto options = parseOptions(argc, argv);") > demo.index("vk::Context context(info);"):
        raise AssertionError("sample must parse EV before native initialization")
    if "cfg.postProcess.exposureCompensationEV = options.exposureEV;" not in demo:
        raise AssertionError("sample EV is not passed to config")
    helpers = demo.split("namespace {\n", 1)[1].split("\n} // namespace", 1)[0]
    WORK.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="run-", dir=WORK) as directory:
        out = Path(directory)
        cli = out / "sample-options.cpp"
        cli.write_text(CLI.replace("// SAMPLE OPTIONS", "#include <vector>\n" + helpers))
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler:
            raise RuntimeError("CXX is empty")
        flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-pedantic", "-fsanitize=undefined,float-cast-overflow", "-fno-sanitize-recover=all",
                 "-DMGFX_ENABLE_COLOR_VISION_POST=1", "-I", str(ROOT / "mGFX/include"),
                 "-isystem", str(GLM)]
        for name, source in (("numeric", ROOT / "mGFX/tests/test_exposure_compensation.cpp"),
                             ("sample-options", cli)):
            binary = out / name
            run(compiler + flags + [source, "-o", binary], out)
            run([binary], out)
            print(f"PASS {name} (UBSan)", flush=True)
        run(compiler + flags + ["-fsyntax-only", ROOT / "mGFX/demo/post_colorvision/main.cpp"], out)
        print("PASS color-vision consumer syntax", flush=True)


if __name__ == "__main__":
    main()

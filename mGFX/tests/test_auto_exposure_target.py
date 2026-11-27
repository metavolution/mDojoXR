"""Check the auto-exposure target, frame intent and sample CLI without a GPU."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "build-slice-checks/auto-exposure-target"
GLM = ROOT / "build/mgfx-core-system/_deps/glm-src"

CLI = r'''
#include "mgfx/RenderQuality.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>
// SAMPLE OPTIONS
Options parse(std::initializer_list<const char*> values) {
    std::vector<char*> args{const_cast<char*>("sample")};
    for (const char* value : values) args.push_back(const_cast<char*>(value));
    return parseOptions(static_cast<int>(args.size()), args.data());
}
int main() {
    if (parse({}).autoExposureTarget || parse({}).exposureEV != 0.0f) return 1;
    for (const auto& [text, expected] : {std::pair{"0.0001", 0.0001f},
                                        std::pair{"0.18", 0.18f}, std::pair{"1", 1.0f}}) {
        auto options = parse({"--auto-exposure-target", text});
        if (!options.autoExposureTarget || *options.autoExposureTarget != expected) return 2;
    }
    auto first = parse({"--auto-exposure-target", "0.4", "--exposure-ev", "+1"});
    auto second = parse({"--exposure-ev", "+1", "--auto-exposure-target", "0.4"});
    if (!first.autoExposureTarget || !second.autoExposureTarget ||
        *first.autoExposureTarget != 0.4f || *second.autoExposureTarget != 0.4f ||
        first.exposureEV != 1.0f || second.exposureEV != 1.0f) return 3;
    for (const auto* bad : {"nan", "inf", "-inf", "0", "-0", "-1", "0.000099", "1.001", "1x", "1e100", ""}) {
        bool rejected = false;
        try { (void)parse({"--auto-exposure-target", bad}); }
        catch (const std::invalid_argument&) { rejected = true; }
        if (!rejected) return 4;
    }
    bool rejected = false;
    try { (void)parse({"--auto-exposure-target"}); }
    catch (const std::invalid_argument&) { rejected = true; }
    return rejected ? 0 : 5;
}
'''


def run(command, scratch):
    command = [str(part) for part in command]
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(scratch)),
                            text=True, capture_output=True, timeout=60)
    if result.returncode:
        raise RuntimeError(f"{shlex.join(command)}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip(), flush=True)


def check_source_wiring(demo):
    engine = (ROOT / "mGFX/src/Engine.cpp").read_text()
    frame = block(engine, "vk::FrameOutcome Engine::runFrameFamily(")
    tokens = ["if (!postIntent.valid())", "const auto framePost = postIntent.resolve(m_runtimePostProcess);",
              "m_postPipeline->setRuntimeSettings(framePost)", "cb(drawable);"]
    positions = [frame.index(token) for token in tokens]
    if positions != sorted(positions):
        raise AssertionError("frame validation/resolution must precede application drawing")
    if demo.index("const auto options = parseOptions(argc, argv);") > demo.index("vk::Context context(info);"):
        raise AssertionError("sample must parse target before native initialization")
    for token in ("cfg.postProcess.autoExposureEnabled = options.autoExposureTarget.has_value();",
                  "cfg.postProcess.autoExposureTargetLuminance = *options.autoExposureTarget;",
                  "cfg.postProcess.exposureCompensationEV = options.exposureEV;"):
        if token not in demo:
            raise AssertionError(f"sample configuration wiring missing: {token}")
    print("PASS frame and sample source wiring (static inspection)", flush=True)


def main():
    demo = (ROOT / "mGFX/demo/post_colorvision/main.cpp").read_text()
    check_source_wiring(demo)
    helpers = demo.split("namespace {\n", 1)[1].split("\n} // namespace", 1)[0]
    WORK.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="run-", dir=WORK) as directory:
        out = Path(directory)
        cli = out / "sample-options.cpp"
        cli.write_text(CLI.replace("// SAMPLE OPTIONS", helpers))
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        if not compiler:
            raise RuntimeError("CXX is empty")
        flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-pedantic", "-fsanitize=undefined,float-cast-overflow", "-fno-sanitize-recover=all",
                 "-DMGFX_ENABLE_COLOR_VISION_POST=1", "-I", str(ROOT / "mGFX/include"),
                 "-isystem", str(GLM)]
        for name, source in (("numeric", ROOT / "mGFX/tests/test_auto_exposure_target.cpp"),
                             ("sample-options", cli)):
            binary = out / name
            run(compiler + flags + [source, "-o", binary], out)
            run([binary], out)
            print(f"PASS {name} (UBSan)", flush=True)
        run(compiler + flags + ["-fsyntax-only", ROOT / "mGFX/demo/post_colorvision/main.cpp"], out)
        print("PASS color-vision consumer syntax", flush=True)


if __name__ == "__main__":
    main()

"""Compile focused, device-free time-demand and real post-pass write tests."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / "build-slice-checks/post-time-demand"


def run(command, timeout):
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(OUT)),
                            capture_output=True, text=True, timeout=timeout)
    if result.returncode:
        raise AssertionError(f"command failed: {shlex.join(command)}\n{result.stdout}{result.stderr}")


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    pipeline = (ROOT / "mGFX/src/PostProcessPipeline.cpp").read_text()
    (OUT / "post_time_composition.inc").write_text(
        block(pipeline, "void PostProcessPipeline::prepareCompositionFamily(") + "\n")
    view = (ROOT / "mGFX/src/ViewOrchestrator.cpp").read_text()
    engine = (ROOT / "mGFX/src/Engine.cpp").read_text()
    packer = (ROOT / "mGFX/include/mgfx/pbr/ViewUniformPacker.h").read_text()
    assert "snapshot.postTime = observePostProcessWeatherTime(\n        vb.weatherParams.y, vb.weatherParams.z, vb.weatherParams.w);" in view
    assert "viewCtx.postTime = viewSnapshot.postTime;" in engine
    assert "const float cloudCoverage = policy.volumetricClouds\n        ? std::clamp(finiteOr(input.weather.cloudCoverage, 0.0f), 0.0f, 1.0f)\n        : 0.0f;" in packer
    assert "        cloudCoverage);" in packer
    assert pipeline.count("selectedPostEffectsNeedPresentationTime(m_config.quality)") == 1
    common = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-UNDEBUG", "-ffunction-sections", "-fdata-sections",
        "-I" + str(OUT), "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
        "-I" + str(ROOT / "mGFX/include"), "-I" + str(ROOT / "mGFX/src"),
        "-I" + str(ROOT / "build/mgfx-core-system/_deps/glm-src"),
        "-I" + str(ROOT / "build/mgfx-core-system/_deps/stb-src")]
    for name, sources in [
        ("demand", ["mGFX/tests/test_post_time_demand.cpp"]),
        ("owner", ["mGFX/tests/test_post_pipeline_owner.cpp", "mGFX/src/PostProcessPass.cpp", "mGFX/src/RenderQuality.cpp"]),
    ]:
        binary = OUT / name
        run(common + [str(ROOT / source) for source in sources] + ["-Wl,--gc-sections", "-lvulkan", "-o", str(binary)], 90)
        run([str(binary)], 5)
    print("post time demand and real pass writes passed")


if __name__ == "__main__":
    main()

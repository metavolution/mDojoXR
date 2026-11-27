"""Check the production descriptor writer at its native update boundary."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    out = ROOT / "build-slice-checks/water-detail/opaque-scene-descriptor-binding"
    out.mkdir(parents=True, exist_ok=True)
    source = (ROOT / "mGFX/src/ViewOrchestrator.cpp").read_text()
    refresh = block(source, "void ViewOrchestrator::updateDescriptorSetsForFrame(")
    # The same generation-refresh write list initializes base, translucent,
    # and sky sets. None may name an unproduced opaque capture. An active
    # translucent slot must also bypass the base-handle cache on refresh.
    assert "opaqueSceneTarget(" not in refresh
    assert "w[5].pImageInfo      = &sceneStub;" in refresh
    assert "w[13].pImageInfo      = &sceneStub;" in refresh
    assert "!hadOpaqueSceneSampling" in refresh
    assert "m_opaqueSceneSamplingActive[frameIndex] = false;" in refresh
    assert "w[j].dstSet = transSet;" in refresh
    assert "w[j].dstSet = candidate.skySet;" in refresh
    (out / "opaque_scene_descriptor_binding.inc").write_text(
        block(source, "void ViewOrchestrator::setOpaqueSceneSampling(") + "\n")
    command = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-Wall", "-Wextra", "-fsanitize=undefined",
        "-fno-sanitize-recover=undefined", "-I" + str(out),
        "-I" + str(ROOT / "mGFX/include"),
        "-I" + str(ROOT / "build/mgfx-core-system/_deps/glm-src"),
        str(ROOT / "mGFX/tests/test_opaque_scene_descriptor_binding.cpp"),
        "-o", str(out / "contract")]
    subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(out)), check=True, timeout=30)
    subprocess.run([str(out / "contract")], cwd=ROOT, check=True, timeout=5)
    print("PASS: opaque descriptors for mono, stereo, retired slots and generation refresh")


if __name__ == "__main__":
    main()

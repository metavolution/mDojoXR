"""Exercise the actual ScenePass shader report without building the renderer."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError(f"production mutation boundary changed: {old!r}")
    return source.replace(old, new, 1)


def main():
    started = time.monotonic()
    body = block((ROOT / "mGFX/src/ScenePass.cpp").read_text(),
                 "ShaderArtifactReport ScenePass::shaderArtifactReport() const")
    guard = ('else if (!m_opaqueDepthIntervalPass->hasCommittedShaderArtifacts())\n'
             '        report.addUnreported("scene/opaque-depth-interval");')
    committed = 'else report.add("scene/opaque-depth-interval", m_opaqueDepthIntervalPass->shaderArtifacts());'
    fog_guard = ('else if (!m_volumetricFogPass->hasCommittedShaderArtifacts())\n'
                 '        report.addUnreported("scene/volumetric-fog");')
    fog_committed = 'else report.add("scene/volumetric-fog", m_volumetricFogPass->shaderArtifacts());'
    mutants = [
        ("missing commitment guard", replace_once(body, guard, ""),
         "present uncommitted interval is unreported"),
        ("pending interval called absent", replace_once(body, guard, guard.replace("addUnreported", "addAbsent")),
         "present uncommitted interval is unreported"),
        ("wrong interval module", replace_once(body, committed,
         'else report.add("scene/opaque-depth-interval", {1, {"shaders/taa.comp.spv"}});'),
         "interval contributes its exact compute module and one slot"),
        ("wrong interval slot count", replace_once(body, committed,
         'else report.add("scene/opaque-depth-interval", {2, {"shaders/opaque_depth_interval.comp.spv"}});'),
         "interval contributes its exact compute module and one slot"),
        ("missing fog commitment guard", replace_once(body, fog_guard, ""),
         "present uncommitted fog is unreported and never queried"),
        ("pending fog called absent", replace_once(body, fog_guard, fog_guard.replace("addUnreported", "addAbsent")),
         "present uncommitted fog is unreported and never queried"),
        ("pending fog called shader-free", replace_once(body, fog_guard,
         fog_guard.replace('report.addUnreported("scene/volumetric-fog");',
                           'report.add("scene/volumetric-fog", {});')),
         "present uncommitted fog is unreported and never queried"),
        ("wrong fog module", replace_once(body, fog_committed,
         'else { auto artifacts = m_volumetricFogPass->shaderArtifacts(); '
         'artifacts.paths = {"shaders/taa.comp.spv"}; report.add("scene/volumetric-fog", artifacts); }'),
         "fog contributes its exact sorted compute modules and two slots"),
        ("wrong fog slot count", replace_once(body, fog_committed,
         'else { auto artifacts = m_volumetricFogPass->shaderArtifacts(); '
         'artifacts.pipelineCount = 1; report.add("scene/volumetric-fog", artifacts); }'),
         "fog contributes its exact sorted compute modules and two slots"),
    ]
    with tempfile.TemporaryDirectory(prefix="scene-interval-report-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        env = dict(os.environ, TMPDIR=str(scratch))
        include = scratch / "scene_interval_artifact_report.inc"
        obj, binary = scratch / "fixture.o", scratch / "test"
        cxx = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror", "-pedantic",
                 "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-I", str(scratch), "-I", str(ROOT / "mGFX/include")]
        for name, variant, diagnostic in [("baseline", body, None), *mutants]:
            include.write_text(variant + "\n")
            subprocess.run(cxx + flags + ["-c", str(ROOT / "mGFX/tests/test_scene_interval_artifact_report.cpp"),
                           "-o", str(obj)], cwd=ROOT, env=env, timeout=45, check=True)
            subprocess.run(cxx + flags + [str(obj), "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=45, check=True)
            result = subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=10, text=True, capture_output=True)
            expected = 0 if diagnostic is None else 1
            if result.returncode != expected or (diagnostic and diagnostic not in result.stderr):
                raise AssertionError(f"{name}: unexpected exit {result.returncode}: {result.stdout}{result.stderr}")
            print(f"{name}: {'passed' if diagnostic is None else 'expected runtime failure: ' + result.stderr.strip()}", flush=True)
    print(f"isolated ScenePass aggregation duration: {time.monotonic() - started:.2f}s", flush=True)


if __name__ == "__main__":
    main()

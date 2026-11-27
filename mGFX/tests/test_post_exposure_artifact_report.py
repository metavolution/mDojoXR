"""Compile the actual post report aggregation against device-free owner doubles."""
from pathlib import Path
import os
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/PostProcessPipeline.cpp"
FIXTURE = ROOT / "mGFX/tests/test_post_exposure_artifact_report.cpp"


def run(command, scratch, expected=0, diagnostic=None):
    result = subprocess.run(command, cwd=ROOT, text=True, capture_output=True, timeout=45,
                            env=dict(os.environ, TMPDIR=str(scratch)))
    if result.returncode != expected or (diagnostic is not None and diagnostic not in result.stderr):
        raise AssertionError(f"unexpected exit {result.returncode}: {shlex.join(map(str, command))}\n"
                             f"{result.stdout}{result.stderr}")
    return result


def main():
    body = block(SOURCE.read_text(), "ShaderArtifactReport PostProcessPipeline::shaderArtifactReport() const")
    guard = 'else if (!m_autoExposurePass->prepared()) report.addUnreported("post/auto-exposure");'
    committed = 'else report.add("post/auto-exposure", m_autoExposurePass->shaderArtifacts());'
    assert body.count(guard) == 1 and body.count(committed) == 1, "exposure branch changed; update mutation controls"
    bloom_guard = 'else if (!m_bloomPass->hasCommittedShaderArtifacts()) report.addUnreported("post/bloom");'
    bloom_committed = 'else report.add("post/bloom", m_bloomPass->shaderArtifacts());'
    assert body.count(bloom_guard) == 1 and body.count(bloom_committed) == 1, "bloom branch changed; update mutation controls"
    taa_guard = 'else if (!m_taaPass->hasCommittedShaderArtifacts()) report.addUnreported("post/taa");'
    taa_committed = 'else report.add("post/taa", m_taaPass->shaderArtifacts());'
    assert body.count(taa_guard) == 1 and body.count(taa_committed) == 1, "TAA branch changed; update mutation controls"
    mutants = {
        "skip-prepared-guard": (body.replace(guard, ''), "unprepared exposure is unreported"),
        "unprepared-is-absent": (body.replace(guard, guard.replace('addUnreported', 'addAbsent')),
                                 "unprepared exposure is unreported"),
        "drop-exposure-path": (body.replace(committed, 'else report.add("post/auto-exposure", {1, {"shaders/exposure_average.comp.spv"}});'),
                               "exposure owner contributes its exact two requirements"),
        "runtime-toggle-erases-owner": (body.replace('if (!m_autoExposurePass) report.addAbsent',
                                                      'if (!m_autoExposurePass || !autoExposureEnabled()) report.addAbsent'),
                                         "prepared exposure is committed"),
        "skip-bloom-guard": (body.replace(bloom_guard, ''), "unprepared bloom is unreported"),
        "pending-bloom-is-absent": (body.replace(bloom_guard, bloom_guard.replace('addUnreported', 'addAbsent')),
                                    "unprepared bloom is unreported"),
        "drop-bloom-path": (body.replace(bloom_committed, 'else report.add("post/bloom", {2, {"shaders/post.vert.spv"}});'),
                            "bloom owner contributes its exact two requirements"),
        "bloom-toggle-erases-owner": (body.replace('if (!m_bloomPass) report.addAbsent',
                                                   'if (!m_bloomPass || !m_bloomPass->config().enabled) report.addAbsent'),
                                      "prepared bloom is committed"),
        "skip-taa-guard": (body.replace(taa_guard, ''), "unprepared TAA is unreported"),
        "pending-taa-is-absent": (body.replace(taa_guard, taa_guard.replace('addUnreported', 'addAbsent')),
                                  "unprepared TAA is unreported"),
        "wrong-taa-path": (body.replace(taa_committed, 'else report.add("post/taa", {1, {"shaders/taa_depth.comp.spv"}});'),
                           "TAA owner contributes its exact requirement"),
        "wrong-taa-count": (body.replace(taa_committed, 'else report.add("post/taa", {2, {"shaders/taa.comp.spv"}});'),
                            "TAA owner contributes its exact requirement"),
    }
    with tempfile.TemporaryDirectory(prefix="post-exposure-report-", dir=ROOT) as scratch:
        tmp = Path(scratch)
        include = tmp / "post_exposure_artifact_report.inc"
        binary = tmp / "fixture"
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        for name, (variant, diagnostic) in [("production", (body, None)), *mutants.items()]:
            include.write_text(variant + "\n")
            run(compiler + ["-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror",
                            "-I" + str(tmp), "-I" + str(ROOT / "mGFX/include"),
                            str(FIXTURE), "-o", str(binary)], tmp)
            run([str(binary)], tmp, expected=0 if name == "production" else 1, diagnostic=diagnostic)
            print(f"{name}: {'passed' if name == 'production' else 'detected'}")


if __name__ == "__main__":
    main()

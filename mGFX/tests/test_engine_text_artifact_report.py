"""Exercise actual Engine text aggregation without compiling the native engine."""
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
    body = block((ROOT / "mGFX/src/Engine.cpp").read_text(),
                 "ShaderArtifactReport Engine::shaderArtifactReport() const")
    guard = 'if (m_textPass && !m_textPass->hasCommittedShaderArtifacts()) report.addUnreported("text");'
    committed = 'else if (m_textPass) report.add("text", m_textPass->shaderArtifacts());'
    mutants = [
        ("missing commitment guard", replace_once(body, guard, 'if (false) report.addUnreported("text");'),
         "uncommitted text is unreported"),
        ("pending text called absent", replace_once(body, guard, guard.replace("addUnreported", "addAbsent")),
         "uncommitted text is unreported"),
        ("missing text module", replace_once(body, committed,
         'else if (m_textPass) report.add("text", {1, {"shaders/text.vert.spv"}});'),
         "text contributes its exact paths and one pipeline slot"),
        ("wrong text slot count", replace_once(body, committed,
         'else if (m_textPass) report.add("text", {2, {"shaders/text.frag.spv", "shaders/text.vert.spv"}});'),
         "text contributes its exact paths and one pipeline slot"),
        ("glyph demand erases resident text", replace_once(body, committed,
         'else if (m_textPass && m_textPass->hasGlyphs(0)) report.add("text", m_textPass->shaderArtifacts());'),
         "resident text is committed without glyph demand"),
    ]
    with tempfile.TemporaryDirectory(prefix="engine-text-report-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        env = dict(os.environ, TMPDIR=str(scratch))
        source, obj, binary = scratch / "engine_text_artifact_report.inc", scratch / "fixture.o", scratch / "test"
        cxx = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror", "-pedantic",
                 "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-I", str(scratch), "-I", str(ROOT / "mGFX/include")]
        for name, variant, diagnostic in [("baseline", body, None), *mutants]:
            source.write_text(variant + "\n")
            subprocess.run(cxx + flags + ["-c", str(ROOT / "mGFX/tests/test_engine_text_artifact_report.cpp"),
                           "-o", str(obj)], cwd=ROOT, env=env, timeout=45, check=True)
            subprocess.run(cxx + flags + [str(obj), "-o", str(binary)], cwd=ROOT, env=env, timeout=45, check=True)
            result = subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=10, text=True, capture_output=True)
            expected = 0 if diagnostic is None else 1
            if result.returncode != expected or (diagnostic and diagnostic not in result.stderr):
                raise AssertionError(f"{name}: unexpected exit {result.returncode}: {result.stdout}{result.stderr}")
            print(f"{name}: {'passed' if diagnostic is None else 'expected runtime failure: ' + result.stderr.strip()}", flush=True)
    print(f"isolated Engine aggregation duration: {time.monotonic() - started:.2f}s", flush=True)


if __name__ == "__main__":
    main()

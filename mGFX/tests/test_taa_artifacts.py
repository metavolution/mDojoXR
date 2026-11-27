"""Host-only checks for the real TAA owner and its committed shader path."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError(f"mutation anchor must occur exactly once: {old!r}")
    return source.replace(old, new, 1)


def main():
    start = time.monotonic()
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("fixture requires the repository build's GLM headers")
    with tempfile.TemporaryDirectory(prefix="taa-artifacts-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        env = dict(os.environ, TMPDIR=str(scratch))
        flags = ["-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-ffunction-sections", "-fdata-sections", "-I", str(ROOT / "mGFX/tests/buffer_fixture"),
                 "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-isystem", str(glm)]
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        source = (ROOT / "mGFX/src/TAAPass.cpp").read_text()
        local = scratch / "TAAPass.cpp"
        shutil.copy2(ROOT / "mGFX/src/TAAPass.h", scratch / "TAAPass.h")

        def compile_object(src, out, variant):
            subprocess.run(compiler + flags + variant + ["-c", str(src), "-o", str(out)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        def link(fixture, owner, binary):
            subprocess.run(compiler + flags + [str(fixture), str(owner), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        for name, variant in (("default", []), ("depth", ["-DMGFX_ENABLE_DEPTH_TAA=1"])):
            fixture = scratch / f"fixture-{name}.o"
            owner = scratch / f"owner-{name}.o"
            binary = scratch / f"fixture-{name}"
            local.write_text(source)
            compile_object(ROOT / "mGFX/tests/test_taa_artifacts.cpp", fixture, variant)
            compile_object(local, owner, variant)
            link(fixture, owner, binary)
            subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=20, check=True)
            print(f"{name} baseline: passed", flush=True)

        mutations = [
            ("commit before fallback",
             replace_once(source, "    if (m_zeroVelocityFallback.image == VK_NULL_HANDLE) {",
                          "    m_shaderArtifacts = artifacts;\n    if (m_zeroVelocityFallback.image == VK_NULL_HANDLE) {"),
             "failed full initialization must not commit TAA artifacts", "default"),
            ("wrong depth-mode report path",
             replace_once(source, "        artifacts.paths = {cpci.computeShaderPath};",
                          "        artifacts.paths = {\"shaders/taa.comp.spv\"};"),
             "committed TAA path and pipeline count", "depth"),
            ("bypassed one-shot guard",
             replace_once(source, "    if (m_initializationAttempted) {",
                          "    if (false && m_initializationAttempted) {"),
             "TAA initialization must reject a repeated native attempt", "default"),
        ]
        for name, mutant, diagnostic, variant_name in mutations:
            fixture = scratch / f"fixture-{variant_name}.o"
            owner = scratch / f"owner-{variant_name}.o"
            binary = scratch / f"fixture-{variant_name}"
            local.write_text(mutant)
            variant = ["-DMGFX_ENABLE_DEPTH_TAA=1"] if variant_name == "depth" else []
            compile_object(local, owner, variant)
            link(fixture, owner, binary)
            result = subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=20, capture_output=True, text=True)
            if result.returncode == 0 or diagnostic not in result.stderr:
                raise RuntimeError(f"{name}: expected runtime failure containing {diagnostic!r}; "
                                   f"exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
            print(f"{name}: expected runtime failure: {result.stderr.strip()}", flush=True)
    print(f"TAA artifact runner duration: {time.monotonic() - start:.2f}s", flush=True)


if __name__ == "__main__":
    main()

"""Host-only checks for the real Bloom owner and committed shader paths."""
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
    with tempfile.TemporaryDirectory(prefix="bloom-artifacts-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        env = dict(os.environ, TMPDIR=str(scratch))
        flags = ["-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-ffunction-sections", "-fdata-sections", "-I", str(ROOT / "mGFX/tests/buffer_fixture"),
                 "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-isystem", str(glm)]
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        source = (ROOT / "mGFX/src/BloomPass.cpp").read_text()
        # The local copy keeps mutation controls away from production files.
        local = scratch / "BloomPass.cpp"
        shutil.copy2(ROOT / "mGFX/src/BloomPass.h", scratch / "BloomPass.h")
        # EnginePrivate is a quoted include; it remains the real source header.
        def compile_object(src, out, platform):
            subprocess.run(compiler + flags + platform + ["-c", str(src), "-o", str(out)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        def link(fixture, owner, binary):
            subprocess.run(compiler + flags + [str(fixture), str(owner), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        for name, platform in (("desktop", []), ("android", ["-D__ANDROID__"])):
            fixture = scratch / f"fixture-{name}.o"
            owner = scratch / f"owner-{name}.o"
            binary = scratch / f"fixture-{name}"
            local.write_text(source)
            compile_object(ROOT / "mGFX/tests/test_bloom_artifacts.cpp", fixture, platform)
            compile_object(local, owner, platform)
            link(fixture, owner, binary)
            subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=20, check=True)
            print(f"{name} baseline: passed", flush=True)

        mutations = [
            ("early report publication",
             replace_once(source, "    pci.colorFormat        = m_bloomFormat;", "    if (commitArtifacts) m_shaderArtifacts = artifacts;\n    pci.colorFormat        = m_bloomFormat;"),
             "initial pipeline or descriptor failure must not commit"),
            ("wrong pipeline count",
             replace_once(source, "        artifacts.pipelineCount = 2;", "        artifacts.pipelineCount = 1;"),
             "committed Bloom paths and pipeline count"),
            ("failed target drops report",
             replace_once(source, "    } catch (...) {\n        destroyGeneration(*pending);", "    } catch (...) {\n        m_shaderArtifacts = {};\n        destroyGeneration(*pending);"),
             "failed target candidate must preserve report"),
        ]
        fixture = scratch / "fixture-desktop.o"
        owner = scratch / "owner-desktop.o"
        binary = scratch / "fixture-desktop"
        for name, mutant, diagnostic in mutations:
            local.write_text(mutant)
            compile_object(local, owner, [])
            link(fixture, owner, binary)
            result = subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=20, capture_output=True, text=True)
            if result.returncode == 0 or diagnostic not in result.stderr:
                raise RuntimeError(f"{name}: expected runtime failure containing {diagnostic!r}; "
                                   f"exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
            print(f"{name}: expected runtime failure: {result.stderr.strip()}", flush=True)
    print(f"Bloom artifact runner duration: {time.monotonic() - start:.2f}s", flush=True)


if __name__ == "__main__":
    main()

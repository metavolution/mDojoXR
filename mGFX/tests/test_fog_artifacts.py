"""Run the actual fog owner against native doubles and runtime mutation controls."""
import os
from pathlib import Path
import resource
import shlex
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
INJECT = "shaders/volumetric_fog_inject.comp.spv"
ACCUM = "shaders/volumetric_fog_accum.comp.spv"
ALTERNATE = "shaders/alternate_fog_inject.comp.spv"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError(f"mutation anchor must occur exactly once: {old!r}")
    return source.replace(old, new, 1)


def main():
    started = time.monotonic()
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("fixture requires the repository build's GLM headers")
    with tempfile.TemporaryDirectory(prefix="fog-artifacts-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        env = dict(os.environ, TMPDIR=str(scratch))
        flags = ["-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-ffunction-sections", "-fdata-sections", "-I", str(ROOT / "mGFX/tests/buffer_fixture"),
                 "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-isystem", str(glm)]
        compiler = shlex.split(os.environ.get("CXX", "c++"))

        def compile_object(source, output):
            subprocess.run(compiler + flags + ["-c", str(source), "-o", str(output)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        fixture, owner, binary = (scratch / name for name in ("fixture.o", "owner.o", "fixture"))
        compile_object(ROOT / "mGFX/tests/test_fog_artifacts.cpp", fixture)
        source = (ROOT / "mGFX/src/VolumetricFogPass.cpp").read_text()
        local = scratch / "VolumetricFogPass.cpp"
        shutil.copy2(ROOT / "mGFX/src/VolumetricFogPass.h", scratch / "VolumetricFogPass.h")

        def build_and_run(name, variant, expected_inject, diagnostic=None):
            begin = time.monotonic()
            local.write_text(variant)
            compile_object(local, owner)
            subprocess.run(compiler + flags + [str(fixture), str(owner), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=90, check=True)
            result = subprocess.run([str(binary), expected_inject, ACCUM], cwd=ROOT, env=env, timeout=20,
                                    capture_output=True, text=True)
            if diagnostic is None:
                if result.returncode:
                    raise RuntimeError(f"{name}: exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
                print(f"{name}: passed ({time.monotonic() - begin:.2f}s)", flush=True)
            else:
                if result.returncode == 0 or diagnostic not in result.stderr:
                    raise RuntimeError(f"{name}: expected runtime failure containing {diagnostic!r}; "
                                       f"exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
                print(f"{name}: expected runtime failure: {result.stderr.strip()} ({time.monotonic() - begin:.2f}s)", flush=True)

        build_and_run("baseline", source, INJECT)
        build_and_run("alternate create-info provenance", replace_once(source, INJECT, ALTERNATE), ALTERNATE)
        anchor = "m_injectPipeline = std::make_unique<vk::Pipeline>(*m_ctx, cpci);\n        artifacts.paths.push_back(cpci.computeShaderPath);"
        early = anchor + "\n        m_shaderArtifacts.paths = artifacts.paths; m_shaderArtifacts.pipelineCount = 1;"
        build_and_run("early partial commitment", replace_once(source, anchor, early), INJECT,
                      "unfinished fog must not expose a partial report")
        wrong = anchor.replace("artifacts.paths.push_back(cpci.computeShaderPath);", 'artifacts.paths.push_back("shaders/wrong.comp.spv");')
        build_and_run("wrong reported path", replace_once(source, anchor, wrong), INJECT, "committed fog paths")
        build_and_run("wrong pipeline count", replace_once(source, "artifacts.pipelineCount = 2;", "artifacts.pipelineCount = 3;"),
                      INJECT, "committed fog pipeline count")
    print(f"fog artifact runner duration: {time.monotonic() - started:.2f}s", flush=True)


if __name__ == "__main__":
    main()

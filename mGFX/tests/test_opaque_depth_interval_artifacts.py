"""Run the real interval owner with device-free native sinks and mutation controls."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
CANONICAL = "shaders/opaque_depth_interval.comp.spv"
ALTERNATE = "shaders/alternate_interval.comp.spv"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError(f"mutation anchor must occur exactly once: {old!r}")
    return source.replace(old, new, 1)


def main():
    started = time.monotonic()
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("fixture requires the repository build's GLM headers")
    with tempfile.TemporaryDirectory(prefix="interval-artifacts-", dir=ROOT / "mGFX/tests") as directory:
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

        fixture, descriptor, owner, binary = (scratch / name for name in ("fixture.o", "descriptor.o", "owner.o", "fixture"))
        compile_object(ROOT / "mGFX/tests/test_opaque_depth_interval_artifacts.cpp", fixture)
        compile_object(ROOT / "mGFX/src/vk/Descriptor.cpp", descriptor)
        source = (ROOT / "mGFX/src/OpaqueDepthIntervalPass.cpp").read_text()
        local = scratch / "OpaqueDepthIntervalPass.cpp"
        shutil.copy2(ROOT / "mGFX/src/OpaqueDepthIntervalPass.h", scratch / "OpaqueDepthIntervalPass.h")

        def build_and_run(name, text, expected_path, diagnostic=None):
            local.write_text(text)
            compile_object(local, owner)
            subprocess.run(compiler + flags + [str(fixture), str(descriptor), str(owner),
                           "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=90, check=True)
            result = subprocess.run([str(binary), expected_path], cwd=ROOT, env=env, timeout=20,
                                    capture_output=True, text=True)
            if diagnostic is None:
                if result.returncode:
                    raise RuntimeError(f"{name}: exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
                print(f"{name}: passed", flush=True)
            else:
                if result.returncode == 0 or diagnostic not in result.stderr:
                    raise RuntimeError(f"{name}: expected runtime failure containing {diagnostic!r}; "
                                       f"exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
                print(f"{name}: expected runtime failure: {result.stderr.strip()}", flush=True)

        build_and_run("baseline", source, CANONICAL)
        build_and_run("alternate create-info provenance", replace_once(source, CANONICAL, ALTERNATE), ALTERNATE)
        build_and_run("wrong reported path", replace_once(source, "artifacts.paths.push_back(pipelineInfo.computeShaderPath);",
                      'artifacts.paths.push_back("shaders/wrong.comp.spv");'), CANONICAL, "committed interval path")
        build_and_run("wrong pipeline count", replace_once(source, "artifacts.pipelineCount = 1;", "artifacts.pipelineCount = 2;"),
                      CANONICAL, "committed interval pipeline count")
    print(f"interval artifact runner duration: {time.monotonic() - started:.2f}s", flush=True)


if __name__ == "__main__":
    main()

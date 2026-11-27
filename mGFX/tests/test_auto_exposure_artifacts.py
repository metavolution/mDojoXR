"""Exercise the actual exposure owner without a Vulkan device or shader files."""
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
    started = time.monotonic()
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("fixture requires the repository build's GLM headers")
    with tempfile.TemporaryDirectory(prefix="exposure-artifacts-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        flags = ["-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-Wno-missing-field-initializers", "-fsanitize=undefined",
                 "-fno-sanitize-recover=undefined", "-ffunction-sections", "-fdata-sections",
                 "-I", str(ROOT / "mGFX/tests/buffer_fixture"), "-I", str(ROOT / "mGFX/include"),
                 "-I", str(ROOT / "mGFX/src"), "-isystem", str(glm)]
        cxx = shlex.split(os.environ.get("CXX", "c++"))
        env = dict(os.environ, TMPDIR=str(scratch))

        def compile_object(source, output):
            subprocess.run(cxx + flags + ["-c", str(source), "-o", str(output)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        def link(owner, binary):
            subprocess.run(cxx + flags + [str(fixture), str(owner), "-Wl,--gc-sections",
                                           "-lvulkan", "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=90, check=True)

        fixture = scratch / "fixture.o"
        compile_object(ROOT / "mGFX/tests/test_auto_exposure_artifacts.cpp", fixture)
        owner_source = ROOT / "mGFX/src/AutoExposurePass.cpp"
        source = owner_source.read_text()
        shutil.copy2(ROOT / "mGFX/src/AutoExposurePass.h", scratch / "AutoExposurePass.h")
        local_source = scratch / "AutoExposurePass.cpp"
        local_source.write_text(source)
        owner = scratch / "owner.o"
        binary = scratch / "fixture"
        compile_object(local_source, owner)
        link(owner, binary)
        subprocess.run([str(binary)], cwd=ROOT, env=env, timeout=20, check=True)
        print("baseline: passed", flush=True)

        mutations = [
            ("ignored sampler failure",
             replace_once(source, "if (result != VK_SUCCESS)", "if (false && result != VK_SUCCESS)"),
             "sampler", "sampler failure must throw VulkanError"),
            ("adopted failed sampler output",
             replace_once(source, "    if (result != VK_SUCCESS)\n", "    m_defaultSampler = sampler;\n    if (result != VK_SUCCESS)\n"),
             "sampler", "sampler failed output must never be destroyed"),
            ("omitted descriptor release",
             replace_once(source, "    m_descriptorSets.clear();", "    // Mutant: descriptor release omitted."),
             "descriptor", "descriptor release before sampler destruction"),
        ]
        for name, mutant, scenario, diagnostic in mutations:
            local_source.write_text(mutant)
            compile_object(local_source, owner)
            link(owner, binary)
            result = subprocess.run([str(binary), scenario], cwd=ROOT, env=env, timeout=20,
                                    text=True, capture_output=True)
            if result.returncode == 0 or diagnostic not in result.stderr:
                raise RuntimeError(f"{name}: expected runtime failure containing {diagnostic!r}; "
                                   f"exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
            print(f"{name}: expected runtime failure: {result.stderr.strip()}", flush=True)
    print(f"isolated runner duration: {time.monotonic() - started:.2f}s", flush=True)


if __name__ == "__main__":
    main()

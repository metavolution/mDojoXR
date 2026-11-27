"""Run the real validator against a copied shader subset and synthetic mtimes."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / "mGFX/include"
TESTS = ROOT / "mGFX/tests"
SOURCES = ROOT / "mGFX/shaders"
GLM = ROOT / "mGFX/build/_deps/glm-src"
FILES = ("mobile/post_quest.frag", "mobile/bloom_quest.frag",
         "implicit_gbuffer.frag", "bloom.frag", "lib/atmosphere.glsl")

with tempfile.TemporaryDirectory(prefix="shader-artifact-contract-", dir=ROOT) as scratch:
    tmp = Path(scratch)
    src, spv = tmp / "shaders", tmp / "spv"
    spv.mkdir()
    for name in FILES:
        target = src / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(SOURCES / name, target)
    env = {**os.environ, "TMPDIR": str(tmp)}
    flags = ["-std=c++23", "-DNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I", str(INCLUDE),
             "-I", str(GLM)]

    def run(command, expected=0, timeout=45):
        result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True,
                                text=True, timeout=timeout)
        if result.returncode != expected:
            raise AssertionError(f"{command}: exit {result.returncode}\n{result.stdout}\n{result.stderr}")
        return result

    obj = tmp / "validator.o"
    run(["c++", *flags, "-c", str(ROOT / "mGFX/src/pbr/RenderSchemaValidator.cpp"), "-o", str(obj)])
    fixture = tmp / "fixture"
    run(["c++", *flags, str(TESTS / "test_shader_artifact_requirements.cpp"), str(obj), "-o", str(fixture)])
    print(run([str(fixture), str(src), str(spv)], timeout=20).stdout.strip())

    # The fixture leaves optional binaries absent and ordinary bloom fresh.
    for required in (0, 1):
        cli = tmp / f"schema-{required}"
        run(["c++", *flags, f"-DMGFX_TEST_ANDROID_POST_SHADERS={required}",
             f"-DMGFX_TEST_IMPLICIT_GBUFFER={required}", str(TESTS / "test_schema.cpp"),
             str(obj), "-o", str(cli)])
        result = run([str(cli), str(src), str(spv)], expected=required, timeout=20)
        if required:
            for name in FILES[:3]:
                assert name in result.stderr and "missing-spv" in result.stderr
        else:
            assert "All schema parity tests passed" in result.stdout
        print(f"schema CLI optional requirements {required}: passed")

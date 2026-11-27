"""Execute the production HZB shader body against a bounded CPU oracle.

This checks source logic using GLM and image shims; it does not replace a GPU test.
"""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
GLM = ROOT / "mGFX/build/_deps/glm-src"
SHADER = ROOT / "mGFX/shaders/hzb_reduce.comp"
FIXTURE = ROOT / "mGFX/tests/test_hzb_fast_paths.cpp"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    if not (GLM / "glm/glm.hpp").is_file():
        raise SystemExit("project-local GLM headers are unavailable")
    shader = SHADER.read_text()
    marker = "} pc;"
    if shader.count(marker) != 1 or shader.count("void main()") != 1:
        raise SystemExit("shader extraction boundary changed")
    body = shader.split(marker, 1)[1]
    if body.count("gl_GlobalInvocationID.xy") != 1:
        raise SystemExit("shader invocation expression changed")
    body = body.replace("gl_GlobalInvocationID.xy", "gl_GlobalInvocationID.x, gl_GlobalInvocationID.y")
    body = body.replace("void main()", "void shaderMain()")
    # GLSL unsuffixed real literals are floats; preserve that type in C++.
    body = re.sub(r"\b(\d+\.\d+)(?![\w.])", r"\1f", body)
    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="hzb-fast-paths-", dir=work_root) as tmp:
        work = Path(tmp)
        (work / "hzb_shader.inc").write_text(body)
        binary = work / "hzb-fast-paths"
        env = dict(os.environ, TMPDIR=str(work))
        cmd = shlex.split(args.compiler) + [
            "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror", "-pedantic",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I" + str(work), "-isystem", str(GLM), str(FIXTURE), "-o", str(binary),
        ]
        subprocess.run(cmd, cwd=ROOT, env=env, check=True, timeout=60)
        subprocess.run([str(binary)], cwd=ROOT, env=env, check=True, timeout=20)


if __name__ == "__main__":
    main()

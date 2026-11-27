"""Run the actual light-culling owner and descriptor wrapper with native doubles."""
import os
from pathlib import Path
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / ".work/resource-preparation-core"


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("fixture requires the repository build's GLM headers")
    binary = OUT / "light-culling-ownership-ubsan"
    command = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
        "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
        "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
        "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
        "-I" + str(ROOT / "mGFX/include"), "-I" + str(ROOT / "mGFX/src"),
        "-isystem", str(glm),
        str(ROOT / "mGFX/tests/test_light_culling_ownership.cpp"),
        str(ROOT / "mGFX/src/LightCullingPass.cpp"),
        str(ROOT / "mGFX/src/vk/Descriptor.cpp"), "-o", str(binary),
    ]
    env = dict(os.environ, TMPDIR=str(OUT))
    records = []
    for cmd in (command, [str(binary)]):
        records.append("$ " + shlex.join(cmd) + "\n")
        result = subprocess.run(cmd, cwd=ROOT, env=env, text=True, capture_output=True, timeout=90)
        records.append(result.stdout + result.stderr + f"[exit {result.returncode}]\n")
        (OUT / "light-culling-ownership.log").write_text("".join(records))
        if result.returncode:
            sys.stderr.write("".join(records))
            return result.returncode
    print("".join(records), end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

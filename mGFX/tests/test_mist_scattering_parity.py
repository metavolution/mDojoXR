"""Execute production GLSL mist math on the CPU and compare the reference.

Example: python3 mGFX/tests/test_mist_scattering_parity.py --glm-include build/mgfx-core-system/_deps/glm-src
The runner adapts GLSL syntax and instruments shader exp calls; it compiles
and runs the actual shared shader function bodies.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "mGFX/shaders"


def array_initializers(source):
    for typename in ("float", "vec3"):
        marker = typename + "[]("
        while marker in source:
            start = source.index(marker)
            index = start + len(marker)
            depth = 1
            while depth and index < len(source):
                depth += (source[index] == "(") - (source[index] == ")")
                index += 1
            if depth:
                raise ValueError("Unclosed GLSL array constructor")
            source = source[:start] + "{" + source[start + len(marker):index - 1] + "}" + source[index:]
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--glm-include", type=Path, help="GLM source/include root if not on the compiler search path")
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    # Validate each call site: the CPU reference multiplies sunlight exactly once,
    # and its broad phase uses incoming propagation dot outgoing-to-camera.
    for name in ("mist_volume.frag", "procedural_world.frag"):
        source = (SHADERS / name).read_text()
        for pattern in (r'#include\s+"lib/mist_scattering.glsl"',
                        r'float\s+cosine\s*=\s*dot\(sunDirection,\s*rd\)',
                        r'primaryRainbowRadiance\([^;]+\)\s*\*\s*liquidWater\s*\*\s*sunRadiance\s*;'):
            if not re.search(pattern, source):
                raise AssertionError(f"{name}: missing shared helper or solar direction/radiance contract")
    helper = array_initializers((SHADERS / "lib/mist_scattering.glsl").read_text())
    # Count only calls in the shader body; the shim delegates to std::exp.
    helper, replaced = re.subn(r'\bexp\s*\(', 'countedShaderExp(', helper)
    if replaced != 1:
        raise AssertionError("expected exactly one shader exp call site")
    # GLSL arithmetic literals are floats; C++ decimal literals default to double.
    helper = re.sub(r'(?<![\w.])(\d+\.\d*(?:[eE][+-]?\d+)?|\d+[eE][+-]?\d+)(?![\w.])', r'\1f', helper)
    with tempfile.TemporaryDirectory(prefix="mist-scattering-", dir=ROOT / ".work") as tmp:
        tmp = Path(tmp)
        (tmp / "mist_scattering_cpu.hpp").write_text(helper)
        cmd = [args.cxx, "-std=c++20", "-I", str(tmp), "-I", str(ROOT / "3dEpiSculpTMorph")]
        if args.glm_include:
            cmd += ["-I", str(args.glm_include)]
        cmd += [str(ROOT / "mGFX/tests/test_mist_scattering_parity.cpp"),
                str(ROOT / "3dEpiSculpTMorph/ExperimentMistOptics.cpp"),
                str(ROOT / "3dEpiSculpTMorph/ExperimentMistFieldAbi.cpp"), "-o", str(tmp / "fixture")]
        child_env = os.environ.copy()
        scratch_root = ROOT / ".work/TMPDIR"
        scratch_root.mkdir(parents=True, exist_ok=True)
        child_env["TMPDIR"] = str(scratch_root)
        subprocess.run(cmd, cwd=ROOT, check=True, env=child_env)
        subprocess.run([str(tmp / "fixture")], cwd=ROOT, check=True, env=child_env)


if __name__ == "__main__":
    (ROOT / ".work").mkdir(exist_ok=True)
    main()

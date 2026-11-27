#!/usr/bin/env python3
"""Execute the real background GLSL functions against packed host atmospheres.

GLM supplies the equivalent vector operations. This is a host semantic probe,
not a Vulkan or Android frame test. The dry-weather restriction is the lean
recipe's existing view admission contract.
"""
from pathlib import Path
import re
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "mGFX/shaders"
OUTPUT = ROOT / ".work/wave1-audit"


def function(source, signature):
    start = source.index(signature)
    brace = source.index("{", start)
    depth = 0
    for pos in range(brace, len(source)):
        depth += (source[pos] == "{") - (source[pos] == "}")
        if depth == 0:
            return source[start:pos + 1]
    raise ValueError(f"unbalanced function: {signature}")


def host_glsl(source):
    # The selected functions use only vec4-to-vec3 read swizzles. Fail closed
    # if additional swizzle syntax appears rather than misrepresenting it.
    source = re.sub(r"\b((?:(?:atmos|view)\.)?\w+)\.(?:xyz|rgb)\b", r"vec3(\1)", source)
    if re.search(r"\.(?:xyz|rgb)\b", source):
        raise ValueError("unrecognized GLSL swizzle")
    return re.sub(r"(?<![\w.])(\d+\.\d+)(?![\w.])", r"\1f", source)


def generated_functions():
    atmosphere = (SHADERS / "lib/atmosphere.glsl").read_text()
    quest = (SHADERS / "lib/sky_analytic.glsl").read_text()
    full = (SHADERS / "lib/postfx_background.glsl").read_text()
    lean = (SHADERS / "mobile/post_quest.frag").read_text()
    gradient = function(atmosphere, "vec3 sampleAnalyticalSky(")
    helper = function(quest, "vec3 questSkyRadiance(")
    full = function(full, "vec3 fxaaBackgroundRadiance(").replace(
        "fxaaBackgroundRadiance", "fullBackgroundRadiance", 1)
    lean = function(lean, "vec3 fxaaBackgroundRadiance(")
    guard = "if (atmos.horizonTint.a <= 0.0) return vec3(0.0);"
    tint = "vec4(atmos.groundTint.rgb, 0.0)"
    if lean.count(guard) != 1 or lean.count(tint) != 1:
        raise ValueError("lean background contract changed; update regression deliberately")
    broken = lean.replace(guard, "", 1).replace(tint, "atmos.groundTint", 1)
    lean = lean.replace("fxaaBackgroundRadiance", "leanBackgroundRadiance", 1)
    broken = broken.replace("fxaaBackgroundRadiance", "preFixBackgroundRadiance", 1)
    return "\n\n".join(host_glsl(part) for part in (gradient, helper, full, lean, broken))


class LeanPostBackground(unittest.TestCase):
    def test_packed_background_matches_full_shader_and_detects_old_behavior(self):
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix="scene-post-", dir=OUTPUT) as tmp:
            tmp = Path(tmp)
            (tmp / "scene_post_glsl.h").write_text(generated_functions())
            binary = tmp / "probe"
            command = ["c++", "-std=c++23", "-O0", f"-I{tmp}",
                       f"-I{ROOT / 'mGFX/include'}",
                       f"-I{ROOT / 'build/mgfx-core-system/_deps/glm-src'}",
                       str(ROOT / "mGFX/tests/test_lean_post_background.cpp"), "-o", str(binary)]
            subprocess.run(command, cwd=ROOT, check=True, timeout=40)
            subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=5)


if __name__ == "__main__":
    unittest.main()

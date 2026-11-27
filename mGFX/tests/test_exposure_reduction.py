"""Run production exposure reduction logic in a 256-lane host barrier model.

This exercises extracted GLSL arithmetic and a double-precision oracle, not GPU
execution, compiler equivalence, synchronization, or native shader qualification.
"""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SHADER = ROOT / "mGFX/shaders/exposure_average.comp"
FIXTURE = ROOT / "mGFX/tests/test_exposure_reduction.cpp"


def body_after(source, marker):
    """Extract one balanced braced block after a unique anchor."""
    if source.count(marker) != 1:
        raise ValueError(f"expected exactly one {marker!r}")
    opening = source.index("{", source.index(marker) + len(marker))
    depth = 0
    for position in range(opening, len(source)):
        if source[position] == "{":
            depth += 1
        elif source[position] == "}":
            depth -= 1
            if depth == 0:
                return source[opening + 1:position], opening, position + 1
    raise ValueError(f"unbalanced braces after {marker!r}")


def generate(shader):
    # Comments cannot influence anchor or brace recognition.
    shader = re.sub(r"/\*.*?\*/|//[^\n]*", "", shader, flags=re.DOTALL)
    if shader.count("layout(local_size_x = 256) in;") != 1:
        raise ValueError("shader workgroup size changed")
    shared_types = {}
    for name in ("sharedWeightedBins", "sharedCounts"):
        matches = re.findall(rf"\bshared\s+(float|uint)\s+{name}\s*\[\s*256\s*\]\s*;", shader)
        if len(matches) != 1:
            raise ValueError(f"shared declaration changed: {name}")
        shared_types[name] = matches[0]
    main, _, _ = body_after(shader, "void main()")
    if main.count("barrier();") != 2:
        raise ValueError("expected initialization and reduction barriers")
    initial, after_initial = main.split("barrier();", 1)
    loop = "for (uint cutoff = 128; cutoff > 0; cutoff /= 2)"
    reduction, _, reduction_end = body_after(main, loop)
    if after_initial[:after_initial.index(loop)].strip():
        raise ValueError("unexpected code before reduction")
    if reduction.count("barrier();") != 1:
        raise ValueError("expected one barrier per reduction stage")
    if reduction.split("barrier();", 1)[1].strip():
        raise ValueError("unexpected code after reduction barrier")
    reduction = reduction.replace("barrier();", "")
    tail_marker = "if (localIndex == 0)"
    tail, _, tail_end = body_after(main, tail_marker)
    if main[reduction_end:main.index(tail_marker)].strip() or main[tail_end:].strip():
        raise ValueError("unexpected code between reduction and tail")
    # GLSL's unsuffixed floating-point literals have float type, unlike C++.
    def as_float(text):
        return re.sub(r"\b(\d+\.\d+)(?![\w.])", r"\1f", text)
    initial, reduction, tail = map(as_float, (initial, reduction, tail))
    return f"""
std::array<{shared_types['sharedCounts']}, 256> sharedCounts{{}};
std::array<{shared_types['sharedWeightedBins']}, 256> sharedWeightedBins{{}};
void shaderMain() {{
    for (uint gl_LocalInvocationIndex = 0; gl_LocalInvocationIndex < 256; ++gl_LocalInvocationIndex) {{
        {initial}
    }}
    // Every lane completes each stage before the next barrier stage starts.
    for (uint cutoff = 128; cutoff > 0; cutoff /= 2) {{
        for (uint localIndex = 0; localIndex < 256; ++localIndex) {{
            {reduction}
        }}
    }}
    {tail}
}}
"""


def mutate(shader, kind):
    if kind == "none":
        return shader
    if kind == "uint":
        replacements = {
            "shared float sharedCounts[256];": "shared uint sharedCounts[256];",
            "shared float sharedWeightedBins[256];": "shared uint sharedWeightedBins[256];",
            "sharedCounts[localIndex] = float(count);": "sharedCounts[localIndex] = count;",
            "sharedWeightedBins[localIndex] = float(count) * float(localIndex);":
                "sharedWeightedBins[localIndex] = count * localIndex;",
            "sharedWeightedBins[0] / sharedCounts[0]":
                "float(sharedWeightedBins[0]) / float(sharedCounts[0])",
        }
        for before, after in replacements.items():
            if shader.count(before) != 1:
                raise ValueError(f"mutation anchor changed: {before}")
            shader = shader.replace(before, after)
        return shader
    if kind == "empty":
        marker = "if (sharedCounts[0] == 0.0)"
        _, start, end = body_after(shader, marker)
        anchor = shader.rfind(marker, 0, start)
        if anchor < 0:
            raise ValueError("empty mutation anchor changed")
        return shader[:anchor] + shader[end:]
    if kind == "speed":
        before = "exp(-max(pc.timeDelta, 0.0) * speed)"
        after = "exp(-max(pc.timeDelta, 0.0) * 2.0)"
        if shader.count(before) != 1:
            raise ValueError("speed mutation anchor changed")
        return shader.replace(before, after)
    if kind == "direction":
        before = "targetExposure > exposure ? pc.adaptationSpeed : pc.darkeningSpeed"
        after = "targetExposure > exposure ? pc.darkeningSpeed : pc.adaptationSpeed"
        if shader.count(before) != 1:
            raise ValueError("direction mutation anchor changed")
        return shader.replace(before, after)
    if kind == "target":
        before = "float keyValue = pc.targetLuminance;"
        if shader.count(before) != 1:
            raise ValueError("target mutation anchor changed")
        return shader.replace(before, "float keyValue = 0.18;")
    if kind in ("gain", "gain-target", "gain-final"):
        replacements = {
            "clamp(keyValue / max(avgLum, 0.0001), pc.minimumGain, pc.maximumGain)":
                "clamp(keyValue / max(avgLum, 0.0001), 0.01, 64.0)",
            "clamp(exposure, pc.minimumGain, pc.maximumGain)":
                "clamp(exposure, 0.01, 64.0)",
        }
        selected = list(replacements) if kind == "gain" else [list(replacements)[0 if kind == "gain-target" else 1]]
        for before in selected:
            if shader.count(before) != 1:
                raise ValueError("gain mutation anchor changed")
            shader = shader.replace(before, replacements[before])
        return shader
    raise ValueError(f"unknown mutation: {kind}")


def main():
    shader = SHADER.read_text(encoding="utf-8")
    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="exposure-reduction-", dir=work_root) as tmp:
        work = Path(tmp)
        environment = dict(os.environ, TMPDIR=str(work))
        for mutant, selected, expected_error in (
            ("none", "all", None),
            ("uint", "arithmetic", "arithmetic-product"),
            ("empty", "empty", "empty-history"),
            ("speed", "speed", "speed-warm"),
            ("direction", "direction", "direction-bright"),
            ("gain", "gain", "gain-cold-upper"),
            ("gain-target", "gain", "gain-warm-upper"),
            ("gain-final", "gain", "gain-active-history-upper"),
            ("target", "target", "target-half-cold"),
        ):
            (work / "exposure_shader.inc").write_text(generate(mutate(shader, mutant)), encoding="utf-8")
            binary = work / f"exposure-{mutant}"
            command = shlex.split(os.environ.get("CXX", "c++")) + [
                "-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror", "-pedantic",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I", str(work), "-I", str(ROOT / "mGFX/include"), str(FIXTURE), "-o", str(binary),
            ]
            subprocess.run(command, cwd=ROOT, env=environment, check=True, timeout=60)
            result = subprocess.run([str(binary), selected], cwd=ROOT, env=environment,
                                    text=True, capture_output=True, timeout=20)
            if expected_error is None:
                if result.returncode:
                    raise RuntimeError(f"production shader model failed: {result.stderr}")
                print(result.stdout.strip())
            else:
                if result.returncode != 1 or expected_error not in result.stderr:
                    raise RuntimeError(f"{mutant} mutation did not fail as intended: "
                                       f"status={result.returncode}, stderr={result.stderr!r}")
                print(f"{mutant} mutation rejected: {result.stderr.strip()}")


if __name__ == "__main__":
    main()

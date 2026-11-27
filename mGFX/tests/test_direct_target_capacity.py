"""Run the actual direct-target owner with controlled image/device doubles."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]


def replace_once(text, old, new):
    if text.count(old) != 1:
        raise AssertionError(f"mutation target is not unique: {old}")
    return text.replace(old, new, 1)


def run(command, *, scratch, expected=0, contains=None):
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(scratch)),
                            text=True, capture_output=True, timeout=90)
    if result.returncode != expected or (contains is not None and contains not in result.stderr):
        raise AssertionError(f"unexpected result {result.returncode}: {shlex.join(command)}\n{result.stdout}{result.stderr}")
    if result.stdout:
        print(result.stdout.strip())
    if contains:
        print(f"negative control detected: {contains}")


def main():
    started = time.monotonic()
    owner = (ROOT / "mGFX/src/DirectForwardTargets.cpp").read_text()
    with tempfile.TemporaryDirectory(prefix="direct-target-capacity-", dir=ROOT) as directory:
        out = Path(directory)
        for name in ("mgfx/FrameRenderTypes.h", "mgfx/vk/Image.h", "mgfx/vk/Context.h", "mgfx/vk/Common.h"):
            path = out / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text("#pragma once\n")
        flags = ["-std=c++23", "-O0", "-g", "-DNDEBUG", "-Wall", "-Wextra", "-Werror",
                 # Existing owner colorUsage mixes a Vulkan enum and flags in
                 # a conditional; GCC diagnoses that under its broad -Wextra.
                 "-Wno-error=extra",
                 "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-I", str(out), "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src")]
        compiler = shlex.split(os.environ.get("CXX", "c++"))

        def build(name, body):
            (out / "direct_owner.inc").write_text(body)
            binary = out / name
            run(compiler + flags + [str(ROOT / "mGFX/tests/test_direct_target_capacity.cpp"), "-o", str(binary)], scratch=out)
            return str(binary)

        run([build("baseline", owner)], scratch=out)
        loop = "viewSlot < config.viewCapacity; ++viewSlot"
        maximum = replace_once(owner, loop, "viewSlot < PresentationResourceKey::kMaxViews; ++viewSlot")
        run([build("maximum-lanes", maximum), "counts"], scratch=out, expected=1,
            contains="active image allocation count")
        guard = '    if (key.viewSlot >= config.viewCapacity)\n        throw std::invalid_argument("DirectForwardTargets: incompatible acquired output");\n'
        # Remove the guard and add a safe witness at the dereference: this mutant
        # reports the missing target instead of letting a null pointer invoke UB.
        dormant = replace_once(owner, guard, "")
        target = "    const auto& target = m_live->targets.at(index);\n"
        dormant = replace_once(dormant, target, target +
                               '    if (!target.depth) throw std::runtime_error("mutant dormant dereference");\n')
        run([build("unguarded-dormant", dormant), "counts"], scratch=out, expected=1,
            contains="dormant view refusal")
        equality = replace_once(owner, " && a.viewCapacity == b.viewCapacity", "")
        run([build("capacity-ignored", equality), "replacement"], scratch=out, expected=1,
            contains="capacity change requires candidate")
    print(f"direct target capacity checks and 3 mutation controls passed ({time.monotonic() - started:.1f}s)")


if __name__ == "__main__":
    main()

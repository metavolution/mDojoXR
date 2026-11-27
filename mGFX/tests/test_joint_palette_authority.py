#!/usr/bin/env python3
"""Run actual joint-arena input transactions and Engine authority checks on CPU."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
ENGINE = ROOT / "mGFX/src/Engine.cpp"
ARENA = ROOT / "mGFX/include/mgfx/scene/JointMatrixArena.h"
GLM = ROOT / "mGFX/build/_deps/glm-src"
WORK = ROOT / ".work"


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError("mutation boundary changed: " + old)
    return source.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", action="store_true")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    if not (GLM / "glm/glm.hpp").is_file():
        raise SystemExit("project-local GLM dependency is unavailable")
    WORK.mkdir(exist_ok=True)
    method = block(ENGINE.read_text(), "void Engine::updateSkinning(")
    header = ARENA.read_text()

    with tempfile.TemporaryDirectory(prefix="joint-palette-authority-", dir=WORK) as tmp:
        output = Path(tmp)
        environment = dict(os.environ, TMPDIR=tmp)

        def run(name, method_text, header_text=None, expected=None):
            (output / "update_skinning.inc").write_text(method_text + "\n")
            shadow = output / "mgfx/scene/JointMatrixArena.h"
            if header_text is None:
                shadow.unlink(missing_ok=True)
            else:
                shadow.parent.mkdir(parents=True, exist_ok=True)
                shadow.write_text(header_text)
            executable = output / "fixture"
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + tmp, "-I" + str(ROOT / "mGFX/include"),
                "-isystem", str(GLM), str(ROOT / "mGFX/tests/test_joint_palette_authority.cpp"),
                "-o", str(executable)]
            built = subprocess.run(command, cwd=ROOT, env=environment,
                                   capture_output=True, text=True, timeout=30)
            if built.returncode:
                raise AssertionError(name + " compile failed:\n" + built.stdout + built.stderr)
            result = subprocess.run([str(executable)], cwd=ROOT, env=environment,
                                    capture_output=True, text=True, timeout=5)
            if expected is None:
                if result.returncode:
                    raise AssertionError(name + " failed:\n" + result.stdout + result.stderr)
                print(result.stdout.strip(), flush=True)
            elif result.returncode == 0 or "FAIL: " + expected not in result.stderr:
                raise AssertionError(name + " missed intended runtime failure:\n" + result.stdout + result.stderr)
            else:
                print(name + ": targeted defect rejected", flush=True)

        run("production", method)
        if args.control:
            run("arena-owner", method, replace_once(
                header, "if (palette.m_owner.get() != this) {", "if (false) {"),
                "foreign lease accepted by arena")
            run("engine-metadata", replace_once(
                method,
                "if (h.jointOffset != h.jointPalette.offset() || h.numJoints != h.jointPalette.count())",
                "if (false)"), expected="tampered offset accepted")
            run("engine-material-owner", replace_once(
                method, "if (h.m_matLib != m_materialLibrary.get())", "if (false)"),
                expected="foreign material owner accepted")
            run("finite-update", method, replace_once(
                header, "\n            validateMatrices(matrices);\n", "\n"),
                "nonfinite update accepted")
            run("finite-allocation", method, replace_once(
                header, "\n        validateMatrices(matrices);\n", "\n"),
                "nonfinite tail allocation accepted")
            run("finite-hole-allocation", method, replace_once(
                header, "\n        validateMatrices(matrices);\n",
                "\n        if (m_free.empty()) validateMatrices(matrices);\n"),
                "nonfinite hole allocation accepted")

            # Permit only hole-backed aliases: its disjoint source/destination
            # copy is defined. Never execute a vector self-insert tail mutant.
            run("alias-allocation", method, replace_once(
                header,
                "if (source != m_matrices.end() && std::addressof(*source) == matrices.data()) {",
                "if (source != m_matrices.end() && std::addressof(*source) == matrices.data() && m_free.empty()) {"),
                "self-backed hole allocation accepted")

            # std::copy may use memmove for this type, masking wrong direction.
            # This explicit defective loop deterministically destroys unread input.
            run("overlap-direction", method, replace_once(
                header,
                "std::copy_backward(matrices.begin(), matrices.end(), destination + matrices.size());",
                "for (std::size_t i = 0; i < matrices.size(); ++i) destination[i] = matrices[i];"),
                "right overlap corrupted source")

            late_owner = replace_once(header, "auto owner = shared_from_this();",
                                      "std::shared_ptr<JointMatrixArena> owner;")
            lease_return = "return JointPaletteLease(std::move(owner), offset, count);"
            if late_owner.count(lease_return) != 2:
                raise AssertionError("allocation lease-return boundaries changed")
            late_owner = late_owner.replace(
                lease_return,
                "owner = shared_from_this();\n        " + lease_return)
            run("ownership-preflight", method, late_owner,
                "unowned allocation mutated arena")


if __name__ == "__main__":
    main()

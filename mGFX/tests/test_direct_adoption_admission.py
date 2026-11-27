#!/usr/bin/env python3
"""Exercise the actual direct-adoption admission with CPU-only later sinks."""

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
GLM = ROOT / "mGFX/build/_deps/glm-src"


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
    source = (ROOT / "mGFX/src/Engine_Scene.cpp").read_text()
    method = block(source, "scene::SceneHandle Engine::adopt(")
    decoder = (ROOT / "mGFX/src/scene/TextureDecode.cpp").read_text()
    prefix = 'constexpr std::string_view kEmbeddedPrefix = "embedded://";'
    if decoder.count(prefix) != 1:
        raise AssertionError("embedded URI prefix extraction changed")
    release = ("namespace {\n" + prefix + "\n" +
               block(decoder, "bool startsWith(std::string_view s,") + "\n}\n" +
               block(decoder, "void releaseEmbeddedSourceIfAny("))
    work = ROOT / ".work"
    work.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="direct-adoption-", dir=work) as tmp:
        output = Path(tmp)
        environment = dict(os.environ, TMPDIR=tmp)
        (output / "embedded_release.inc").write_text(release + "\n")

        def run(name, actual, expected=None):
            (output / "engine_adopt.inc").write_text(actual + "\n")
            executable = output / "fixture"
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-pthread",
                "-I" + tmp, "-I" + str(ROOT / "mGFX/include"), "-isystem", str(GLM),
                str(ROOT / "mGFX/tests/test_direct_adoption_admission.cpp"), "-o", str(executable)]
            built = subprocess.run(command, cwd=ROOT, env=environment,
                                   capture_output=True, text=True, timeout=30)
            if built.returncode:
                raise AssertionError(name + " compile failed:\n" + built.stdout + built.stderr)
            result = subprocess.run([str(executable)], cwd=ROOT, env=environment,
                                    capture_output=True, text=True, timeout=5)
            if expected is None:
                if result.returncode:
                    raise AssertionError(name + " failed:\n" + result.stdout + result.stderr)
                print(name + ": " + result.stdout.strip(), flush=True)
            elif result.returncode == 0 or "FAIL: " + expected not in result.stderr:
                raise AssertionError(name + " missed intended runtime failure:\n" + result.stdout + result.stderr)
            else:
                print(name + ": targeted runtime assertion rejected mutation", flush=True)

        run("production", method)
        if args.control:
            guard = "    scene::EmbeddedSceneSourcesGuard embeddedSourcesGuard(s);\n"
            active = ('    if (m_loop->frameActive())\n'
                      '        throw std::logic_error("Engine::adopt must run outside frame recording");\n')
            health = ('    if (completion != Completion::Complete && completion != Completion::Pending)\n'
                      '        throw std::runtime_error("Engine::adopt: unsafe renderer state for resource publication");\n')
            without_guard = replace_once(method, guard, "")
            run("guard after active refusal", replace_once(without_guard, active, active + guard),
                "active refusal leaked candidate sources")
            run("guard after health refusal", replace_once(without_guard, health, health + guard),
                "health refusal leaked candidate sources")
            run("remove active gate", replace_once(method, active, '    (void)m_loop->frameActive();\n'),
                "active recording precedence changed")
            run("remove health gate", replace_once(method, health, '    (void)completion; (void)sizeof(Completion);\n'),
                "unsafe health admission changed")


if __name__ == "__main__":
    main()

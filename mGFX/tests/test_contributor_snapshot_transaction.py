#!/usr/bin/env python3
"""Qualify real contributor snapshot ownership with a CPU-only adoption sink."""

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
    engine_source = (ROOT / "mGFX/src/Engine.cpp").read_text()
    methods = "\n".join(block(engine_source, marker) for marker in (
        "void Engine::addSceneContributor(", "void Engine::removeSceneContributor(",
        "scene::Scene Engine::snapshotSceneContributors(",
        "scene::SceneHandle Engine::adoptSceneContributors("))
    decoder = (ROOT / "mGFX/src/scene/TextureDecode.cpp").read_text()
    prefix = 'constexpr std::string_view kEmbeddedPrefix = "embedded://";'
    if decoder.count(prefix) != 1:
        raise AssertionError("embedded URI prefix extraction changed")
    release = ("namespace {\n" + prefix + "\n" +
               block(decoder, "bool startsWith(std::string_view s,") + "\n}\n" +
               block(decoder, "void releaseEmbeddedSourceIfAny("))
    work = ROOT / ".work"
    work.mkdir(exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="contributor-snapshot-", dir=work) as tmp:
        output = Path(tmp)
        environment = dict(os.environ, TMPDIR=tmp)
        (output / "embedded_release.inc").write_text(release + "\n")

        def run(name, source, no_elide, expected=None):
            (output / "engine_contributors.inc").write_text(source + "\n")
            executable = output / "fixture"
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-pthread"]
            if no_elide:
                command.append("-fno-elide-constructors")
            command += ["-I" + tmp, "-I" + str(ROOT / "mGFX/include"),
                        "-isystem", str(GLM),
                        str(ROOT / "mGFX/tests/test_contributor_snapshot_transaction.cpp"),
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
                print(name + ": " + result.stdout.strip(), flush=True)
            elif result.returncode == 0 or "FAIL: " + expected not in result.stderr:
                raise AssertionError(name + " missed intended runtime failure:\n" + result.stdout + result.stderr)
            else:
                print(name + ": targeted defect rejected", flush=True)

        run("production non-elided", methods, True)
        run("production normal elision", methods, False)
        if args.control:
            run("rollback-cleanup", replace_once(
                methods, "    scene::EmbeddedSceneSourcesGuard sourcesGuard(combined);",
                "    scene::EmbeddedSceneSourcesGuard sourcesGuard(combined);\n    sourcesGuard.dismiss();"),
                True, "rollback leaked appended source")
            run("success-dismissal", replace_once(methods, "    sourcesGuard.dismiss();", ""),
                False, "snapshot released transferred source")
            run("live-membership", replace_once(
                methods,
                "    const auto contributors = m_sceneContributors;\n"
                "    for (scene::ISceneContributor* contributor : contributors) {",
                "    for (std::size_t i = 0; i < m_sceneContributors.size(); ++i) {\n"
                "        scene::ISceneContributor* contributor = m_sceneContributors[i];"),
                True, "entry-time contributor order changed")


if __name__ == "__main__":
    main()

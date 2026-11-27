#!/usr/bin/env python3
"""Exercise the exact main.cpp completion loop and real replay policy on CPU.

The extracted loop uses controlled scene, adoption, preparation, and RAII owner
stand-ins. This verifies its state/cost/ownership transaction, not Vulkan/GPU
safety, native SceneHandle implementation, asynchronous preparation, or Engine's
embedded-source cleanup. Refusal follows adoption: the local fake token's
release does not prove native resources are freed, since the real transfer queue
can retain owners. Adoption and estimation exceptions propagate; no retry behavior
is claimed. No full renderer or native session is executed.
"""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
DEMO = ROOT / "mGFX/demo/streaming_showcase"
MAIN = DEMO / "main.cpp"
FIXTURE = ROOT / "mGFX/tests/test_streaming_publication_handoff.cpp"


def extract(text, marker, start=0):
    position = text.index(marker, start)
    brace = text.index("{", position)
    depth = 1
    end = brace + 1
    while depth:
        if text[end] == "{":
            depth += 1
        elif text[end] == "}":
            depth -= 1
        end += 1
    return text[position:end]


def run(command, env, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=env, capture_output=True, text=True, timeout=120)
    output = result.stdout + result.stderr
    if expected is None:
        if result.returncode:
            raise AssertionError(f"command failed: {shlex.join(command)}\n{output}")
        print(output.strip(), flush=True)
    elif result.returncode == 0 or expected not in output:
        raise AssertionError(f"control did not reach {expected!r}:\n{output}")
    else:
        print(f"control detected: {expected}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    text = MAIN.read_text()
    enum = extract(text, "enum class StreamState")
    loop = extract(text, "for (auto& chunk : chunks)", text.index("// Check for completed streams"))
    source = FIXTURE.read_text().replace("@ENUM@", enum).replace("@LOOP@", loop)
    workroot = ROOT / ".work"
    workroot.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="streaming-publication-handoff-", dir=workroot) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))
        generated, binary, deps = work / "fixture.cpp", work / "fixture", work / "fixture.d"
        poison = work / "poison"
        for name in ("glm/glm.hpp", "vulkan/vulkan.h", "vulkan/vulkan_core.h"):
            path = poison / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "completion policy fixture must not include SDK headers"\n')

        def compile_and_run(content, expected=None):
            generated.write_text(content)
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + str(poison), "-I" + str(DEMO), "-I" + str(ROOT / "mGFX/include"),
                "-MD", "-MF", str(deps), str(generated), "-o", str(binary)]
            run(command, environment)
            dependencies = {Path(dep).resolve() for dep in shlex.split(
                deps.read_text().replace("\\\n", " ").split(":", 1)[1])}
            for dependency in dependencies:
                if {part.lower() for part in dependency.parts} & {"glm", "vulkan"}:
                    raise AssertionError(f"unexpected SDK dependency: {dependency}")
            for required in (DEMO / "ReplayPublication.h", DEMO / "ReplayBounds.h"):
                if required.resolve() not in dependencies:
                    raise AssertionError(f"production header missing from dependencies: {required}")
            run([str(binary)], environment, expected)

        compile_and_run(source)
        if args.control:
            install = "            chunk.handle = std::move(handle);"
            drop = "                chunks[activeReplayIndices[i]].state = StreamState::Dormant;"
            condition = "            if (!publication) {"
            nearest = "            chunk.state = nearestReplayCapacity != 0 ? StreamState::Dormant : StreamState::Loaded;"
            for boundary in (install, drop, condition, nearest):
                if source.count(boundary) != 1:
                    raise AssertionError(f"mutation boundary changed: {boundary!r}")
            compile_and_run(source.replace(install, "            (void)handle;", 1),
                            "accepted candidate installed before loaded")
            compile_and_run(source.replace(drop, "                (void)i;", 1),
                            "window drops oldest only after successful install")
            premature = source.replace(install, "            (void)handle;", 1).replace(
                condition, install + "\n" + condition, 1)
            compile_and_run(premature, "refused candidate must be destroyed")
            compile_and_run(source.replace(nearest, "            chunk.state = StreamState::Loaded;", 1),
                            "nearest publishes dormant without changing selected total")
            drop_loop = ("            for (std::size_t i = 0; i < publication->dropCount; ++i)\n" + drop)
            if source.count(drop_loop) != 1:
                raise AssertionError("oldest-drop loop mutation boundary changed")
            early_drop = source.replace(drop_loop, "", 1).replace(install, drop_loop + "\n" + install, 1)
            compile_and_run(early_drop, "candidate installation precedes state and cost publication")


if __name__ == "__main__":
    main()

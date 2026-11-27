#!/usr/bin/env python3
"""Exercise preparation policy and the actual showcase selection helper."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
DEMO = ROOT / "mGFX/demo/streaming_showcase"
MAIN = DEMO / "main.cpp"
HEADER = DEMO / "NearestPreparation.h"
FIXTURE = ROOT / "mGFX/tests/test_streaming_nearest_preparation.cpp"


def extract(text, start):
    position = text.index(start)
    # A condition may contain a lambda (the pending-work predicate). Its braces
    # are inside the condition's parentheses, before the actual dispatch body.
    tokens = re.finditer(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[(){}]',
                         text[position:], re.DOTALL)
    parentheses = 0
    depth = 0
    for token in tokens:
        value = token.group()
        if depth == 0:
            if value == "(": parentheses += 1
            elif value == ")": parentheses -= 1
            elif value == "{" and parentheses == 0: depth = 1
        elif value == "{": depth += 1
        elif value == "}":
            depth -= 1
            if depth == 0:
                return text[position:position + token.end()]
    raise AssertionError("unclosed production block: " + start)


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError("mutation boundary changed: " + old)
    return source.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    text = MAIN.read_text()
    enum = extract(text, "enum class StreamState")
    helper = extract(text, "std::optional<std::size_t> findNextPreparationChunk(")
    gate = extract(text, "if (timeline.dispatchDue(frameTime) &&")
    selected = extract(gate, "if (selectedWaiting)")
    required = ("std::none_of(chunks.begin(), chunks.end()", "chunk.state == StreamState::Pending",
                "findNextPreparationChunk(", "chunks, currentEye, prepareNearest, preparationCandidates, nearestPreparationRadiusSquared")
    if any(part not in gate for part in required):
        raise AssertionError("preparation dispatch gate lost timing, pending or selection input")
    sequence = ("auto& chunk = chunks[*selectedWaiting];", "auto future = streamWorker.enqueue(",
                "chunk.futurePrepared = std::move(future);", "chunk.state = StreamState::Pending;",
                "timeline.didDispatch(preparationStarted);")
    indices = [selected.index(part) for part in sequence]
    if indices != sorted(indices) or gate.count("timeline.didDispatch(") != 1 or gate.count("streamWorker.enqueue(") != 1:
        raise AssertionError("dispatch publication is not gated by selected waiting work")
    loop, eye, dispatch, orbit = (text.index("while (!ctx.shouldClose())"), text.index("const math::vec3 currentEye"),
                                  text.index("if (timeline.dispatchDue(frameTime) &&"), text.index("// Camera orbit"))
    if not loop < eye < dispatch < orbit or "cam.eye = currentEye;" not in text[orbit:]:
        raise AssertionError("preparation and camera do not share current eye")
    if "options->prepareNearest" not in text:
        raise AssertionError("preparation flag not wired")
    if "const auto nearestPreparationRadiusSquared = options->nearestPreparationRadiusSquared;" not in text:
        raise AssertionError("independent preparation radius not wired from parsed options")
    if "const auto preparationLookaheadSeconds = options->preparationLookaheadSeconds;" not in text or \
       "preparationLookaheadSeconds, preparationVelocity)" not in gate:
        raise AssertionError("preparation lookahead not forwarded from parsed options")
    if "0.2f * currentEye.z, 0.0f, -0.2f * currentEye.x" not in gate:
        raise AssertionError("preparation velocity no longer matches the authored camera orbit")
    replay = text[text.index("// Camera orbit"):text.index("engine.runFrame(cam,")]
    if "chunks, cam.eye, replayLimits" not in replay or "preparationEye" in replay:
        raise AssertionError("predicted preparation eye leaked into resident replay")

    with tempfile.TemporaryDirectory(prefix="streaming-nearest-preparation-", dir=ROOT / ".work") as tmp:
        work = Path(tmp)
        overlay = work / "overlay"
        overlay.mkdir()
        # Quoted sibling includes must resolve to the same header instance as
        # the fixture's direct include, including under mutation overlays.
        (overlay / "StreamingOptions.h").write_text((DEMO / "StreamingOptions.h").read_text())
        poison = work / "poison"
        for name in ("glm/glm.hpp", "vulkan/vulkan.h"):
            path = poison / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text('#error "preparation policy must not include SDK headers"\n')
        environment = dict(os.environ, TMPDIR=tmp)
        fixture_header = work / "preparation_fixture.inc"
        binary, deps = work / "fixture", work / "fixture.d"
        original_header = HEADER.read_text()

        def execute(name, selected_helper, selected_header=None, expected=None):
            fixture_header.write_text(enum + ";\nstruct StreamedChunk { math::vec3 position{}; StreamState state{}; std::shared_ptr<int> owner; };\n" + selected_helper + "\n")
            shadow = overlay / "NearestPreparation.h"
            if selected_header is None:
                shadow.unlink(missing_ok=True)
            else:
                shadow.write_text(selected_header)
            command = shlex.split(args.compiler) + ["-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-I" + str(poison), "-I" + str(work),
                "-I" + str(overlay), "-I" + str(DEMO), "-I" + str(ROOT / "mGFX/include"),
                "-MD", "-MF", str(deps), str(FIXTURE), "-o", str(binary)]
            built = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True, text=True, timeout=90)
            if built.returncode:
                raise AssertionError(name + " compile failed:\n" + built.stdout + built.stderr)
            for dep in shlex.split(deps.read_text().replace("\\\n", " ").split(":", 1)[1]):
                if {part.lower() for part in Path(dep).parts} & {"glm", "vulkan"}:
                    raise AssertionError("unexpected SDK dependency: " + dep)
            result = subprocess.run([str(binary)], cwd=ROOT, env=environment, capture_output=True, text=True, timeout=10)
            output = result.stdout + result.stderr
            if expected is None:
                if result.returncode: raise AssertionError(name + " failed:\n" + output)
                print(output.strip(), flush=True)
            elif result.returncode == 0 or "FAIL: " + expected not in output:
                raise AssertionError(name + " missed its runtime assertion:\n" + output)
            else:
                print(name + ": expected runtime failure observed", flush=True)

        execute("production", helper)
        if args.control:
            execute("ignore radius", helper, replace_once(original_header,
                "if (candidate.distanceSquared > maxDistanceSquared) continue;", "(void)maxDistanceSquared;"),
                "radius excludes all waiting")
            execute("ignore waiting", helper, replace_once(original_header,
                "if (!candidate.waiting) continue;", "(void)candidate.waiting;"), "waiting nearest stable tie")
            boundary = "scratch.first(chunks.size()), maxDistanceSquared)"
            ignored = "(std::isnan(maxDistanceSquared) || maxDistanceSquared < 0 ? maxDistanceSquared : std::numeric_limits<double>::infinity())"
            execute("helper ignores radius", replace_once(helper, boundary,
                "scratch.first(chunks.size()), " + ignored + ")"), expected="helper radius excludes all waiting")
            execute("helper ignores prediction", replace_once(helper,
                "const auto& preparationEye = *prediction;",
                "const std::array<double, 3> preparationEye{double(eye.x), double(eye.y), double(eye.z)};"),
                expected="prediction did not select ahead chunk")
    print("preparation source wiring passed", flush=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Exercise the production panel factory with controlled CPU-only sinks."""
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
    factory = block((ROOT / "mGFX/src/Engine.cpp").read_text(),
                    "std::shared_ptr<DigitalPanel> Engine::createDigitalPanel(")
    source = (ROOT / "mGFX/src/DigitalPanelValidation.cpp").read_text()
    validation = "namespace {\n" + "\n".join(block(source, marker) for marker in (
        "bool powerOfTwo(", "bool validColor(")) + "\n}\n" + block(source, "bool validDigitalPanelDescription(")
    work = ROOT / ".work"
    work.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="digital-panel-admission-", dir=work) as tmp:
        output = Path(tmp)
        environment = dict(os.environ, TMPDIR=tmp)
        (output / "panel_validation.inc").write_text(validation + "\n")

        def run(name, actual, case=None, expected=None):
            (output / "panel_factory.inc").write_text(actual + "\n")
            executable = output / "fixture"
            command = shlex.split(args.compiler) + [
                "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                "-I" + tmp, "-I" + str(ROOT / "mGFX/include"), "-isystem", str(GLM),
                str(ROOT / "mGFX/tests/test_digital_panel_admission.cpp"), "-o", str(executable)]
            built = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True, text=True, timeout=30)
            if built.returncode:
                raise AssertionError(name + " compile failed:\n" + built.stdout + built.stderr)
            result = subprocess.run([str(executable)] + ([case] if case else []), cwd=ROOT, env=environment,
                                    capture_output=True, text=True, timeout=5)
            if expected is None:
                if result.returncode:
                    raise AssertionError(name + " failed:\n" + result.stdout + result.stderr)
                print(name + ": " + result.stdout.strip(), flush=True)
            elif result.returncode != 1 or result.stderr != "FAIL: " + expected + "\n":
                raise AssertionError(name + " missed first intended runtime assertion:\n" + result.stdout + result.stderr)
            else:
                print(name + ": intended first runtime assertion failed", flush=True)

        run("production", factory)
        if args.control:
            gate = ('    using Completion = vk::FrameLoop::SubmissionCompletionPoll;\n'
                    '    const auto completion = m_loop->pollSubmissionCompletion(m_loop->lastSubmittedSerial());\n'
                    '    if (completion != Completion::Complete && completion != Completion::Pending)\n'
                    '        throw std::runtime_error("digital panel creation requires a healthy, known submission boundary");\n')
            refusal = ('    if (completion != Completion::Complete && completion != Completion::Pending)\n'
                       '        throw std::runtime_error("digital panel creation requires a healthy, known submission boundary");\n')
            run("remove health gate", replace_once(factory, gate, ""), "unsafe-empty",
                "unsafe empty refuses before construction")
            no_gate = replace_once(factory, gate, "")
            after_wait = '    if(available==m_digitalPanels.end())throw std::length_error("digital panel generation capacity");\n'
            run("health gate after reuse wait", replace_once(no_gate, after_wait, gate + after_wait), "unsafe-full",
                "unsafe full refuses before wait")
            run("reject Pending", replace_once(factory, refusal,
                refusal.replace(' && completion != Completion::Pending', '')), "pending", "pending admitted and published")
            assignment = '    *available=panel;\n'
            before_import = '    if (m_ctx->device().queueFamilies().transfer != m_ctx->device().queueFamilies().graphics) {\n'
            early = replace_once(replace_once(factory, assignment, ""), before_import, assignment + before_import)
            run("publish before late refusal", early, "late", "late refusal preserves old slot and destroys candidate")
    print("CPU sink coverage only; native construction, GPU work, and real import ledger are not tested.")


if __name__ == "__main__":
    main()

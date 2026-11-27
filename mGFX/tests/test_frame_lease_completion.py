"""Qualify Engine's actual frame-lease callback and collector without native code."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def production_fragments():
    source = (ROOT / "mGFX/src/Engine.cpp").read_text()
    header = (ROOT / "mGFX/include/mgfx/Engine.h").read_text()
    loop_source = (ROOT / "mGFX/src/vk/FrameLoop.cpp").read_text()
    attempt = block(loop_source, "FrameOutcome FrameLoop::drawFrameOutcomeErased(\n    const void* recordObject, RecordInvokeFn invoke, Preparation preparation)")
    milestones = ("m_queueSubmissionAttempted = false;", "invoke(recordObject, fc);",
                  "m_queueSubmissionAttempted = true;", "submitResult = vkQueueSubmit2(",
                  "m_queueSubmissionAccepted = true;")
    if any(attempt.count(mark) != 1 for mark in milestones):
        raise AssertionError("FrameLoop submission-attempt milestones changed")
    positions = [attempt.index(mark) for mark in milestones]
    if positions != sorted(positions):
        raise AssertionError("FrameLoop submission-attempt milestones out of order")
    # The callback borrows runFrameFamily's submission candidate. FrameLoop must
    # settle it on both successful submission and exceptional/early exit before
    # drawFrameOutcome returns and ends the candidate's lifetime.
    for mark in ("loop.resolveSubmitCommits(false);", "resolveSubmitCommits(true);"):
        if attempt.count(mark) != 1:
            raise AssertionError("FrameLoop callback settlement boundary changed: " + mark)
    if attempt.index("m_lastSubmittedSerial = submissionSerial;") > attempt.index("resolveSubmitCommits(true);"):
        raise AssertionError("FrameLoop settles acceptance before publishing its serial")
    records = "\n".join(block(header, "    struct " + name + " {") + ";"
                        for name in ("FrameImageLeases", "FramePayloadLeases"))
    collector = block(source, "void Engine::collectCompletedFrameLeases(")
    # Keep the real callback, refusal guard and safe-slot reset in their real order.
    # Fail closed if either boundary stops being unique; no copied policy model.
    candidate = "    RenderFrameSubmissionObservation submissionCandidate{};"
    start = "        if (!m_loop->enqueueSubmitCommit([this, &submissionCandidate, frameSlot = fc.frameIndex]"
    end = "        // This slot's fence wait may have advanced completion since preflight."
    if source.count(candidate) != 1 or source.count(start) != 1 or source.count(end) != 1:
        raise AssertionError("production recording boundary changed")
    begin, finish = source.index(start), source.index(end)
    if not source.index(candidate) < begin < finish:
        raise AssertionError("production recording boundary reversed")
    return {"lease_records.inc": records, "lease_collector.inc": collector,
            "submission_publication.inc": block(source, "void publishRenderSubmission("),
            "temporal_settlement.inc": block(source, "void Engine::settleTemporalFrame("),
            "record_slot.inc": source[begin:finish]}


def replace_once(fragments, filename, old, new):
    changed = dict(fragments)
    if changed[filename].count(old) != 1:
        raise AssertionError("defect-control boundary changed: " + old)
    changed[filename] = changed[filename].replace(old, new, 1)
    return changed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=ROOT / "build-slice-checks/frame-lease-completion")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--negative-controls", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    production = production_fragments()

    def write(fragments):
        for name, text in fragments.items():
            (output / name).write_text(text + "\n")

    def run(name, fragments, expected=None):
        write(fragments)
        binary = output / ("control" if expected else "contract")
        command = shlex.split(args.compiler) + [
            "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I" + str(output), str(ROOT / "mGFX/tests/test_frame_lease_completion.cpp"),
            "-o", str(binary)]
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(name + " compile failed:\n" + result.stdout + result.stderr)
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=5)
        if expected:
            if result.returncode == 0 or "FAIL: " + expected not in result.stderr:
                raise AssertionError(name + " missed its targeted defect:\n" + result.stdout + result.stderr)
            print(name + ": targeted defect rejected", flush=True)
        elif result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        else:
            print(result.stdout.strip(), flush=True)

    try:
        run("production", production)
        if args.negative_controls:
            controls = [
                ("zero-serial-guard", "lease_collector.inc", "slot.submissionSerial == 0 || ", "",
                 "incomplete owners released"),
                ("completion-boundary", "lease_collector.inc", "> completedSubmission", ">= completedSubmission",
                 "completed image list retained"),
                ("image-list", "lease_collector.inc", "collect(m_frameImageLeases);", "",
                 "completed image list retained"),
                ("payload-list", "lease_collector.inc", "collect(m_framePayloadLeases);", "",
                 "completed payload list retained"),
                ("rejected-submit", "record_slot.inc", "if (accepted) {", "if (true) {",
                 "rejection stamped an unrelated submission"),
                ("unknown-materials", "record_slot.inc", "(accepted || !m_loop->queueSubmissionAttempted())", "true",
                 "unknown submission settled materials"),
                ("image-slot-reset", "record_slot.inc", "imageLeases.submissionSerial = 0;", "",
                 "completed serial retained"),
                ("payload-slot-reset", "record_slot.inc", "payloadLeases.submissionSerial = 0;", "",
                 "completed serial retained"),
            ]
            for name, filename, old, new, expected in controls:
                run(name, replace_once(production, filename, old, new), expected)
    finally:
        # Keep the inspectable fragments and baseline binary separate from controls.
        write(production)


if __name__ == "__main__":
    main()

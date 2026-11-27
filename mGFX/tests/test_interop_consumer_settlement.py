"""Exercise actual compact/relief/flat consumer settlement without native linking."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block
from test_external_read_handoff import frame_contract, once

ROOT = Path(__file__).resolve().parents[2]


def sources():
    sculpt = ROOT / "3dEpiSculpTMorph"
    bridge = (sculpt / "SculptureRenderBridge.cpp").read_text()
    relief = block(bridge, "ReliefDrawOutcome SculptureRenderBridge::drawRelief(")
    return {
        "frame_contract.inc": frame_contract(
            (ROOT / "mGFX/include/mgfx/vk/FrameLoop.h").read_text(),
            (ROOT / "mGFX/src/vk/FrameLoop.cpp").read_text()),
        "compact_handoff.inc": block(bridge,
            "void SculptureRenderBridge::enqueueAcquiredExternalDeliveryHandoff("),
        "relief_handoff.inc": block(relief, "        if (needsReadyWait) {"),
        "flat_select.inc": block(
            (ROOT / "src/presentation/vulkan_feedback_presenter.cpp").read_text(),
            "    ExternalSelection selectExternal(Slot& slot, const FeedbackFieldDelivery& field)"),
        "sync_helper.inc": block((sculpt / "VulkanOpenCLSyncHelper.h").read_text(),
                                  "class VulkanOpenCLSyncHelper {") + ";",
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=ROOT / ".work/interop-consumer-settlement")
    args = parser.parse_args()
    scratch = args.output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    baseline = sources()
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    if not compiler:
        raise AssertionError("CXX must name a compiler; no build fallback")

    def variant(name, replacements=None, expected_failure=None):
        for path, body in baseline.items():
            (scratch / path).write_text((replacements or {}).get(path, body))
        binary = scratch / ("fixture" if expected_failure is None else "negative")
        command = compiler + ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'include'}", f"-I{ROOT / 'mGFX/include'}",
            f"-I{ROOT / '3dEpiSculpTMorph'}", f"-I{scratch}",
            str(ROOT / "mGFX/tests/test_interop_consumer_settlement.cpp"), "-o", str(binary)]
        result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=30)
        if result.returncode:
            raise AssertionError(f"{name}: compile failed\n{result.stdout}{result.stderr}")
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True,
                                text=True, timeout=10)
        if expected_failure is None:
            if result.returncode:
                raise AssertionError(f"{name}: {result.stdout}{result.stderr}")
            print(result.stdout.strip(), flush=True)
        elif result.returncode != 1 or expected_failure not in result.stderr:
            raise AssertionError(f"{name}: negative control failed for the wrong reason\n"
                                 f"{result.stdout}{result.stderr}")
        print(f"PASS {name}", flush=True)

    variant("baseline")
    key = "compact_handoff.inc"
    variant("compact-double-cancel", {key: once(baseline[key],
        "if (!commitQueued) {", "if (!commitQueued) {\n        externalProducer_->cancelExternalDelivery(delivery);")},
        "compact single cleanup")
    key = "relief_handoff.inc"
    variant("relief-double-quarantine", {key: once(baseline[key],
        "if (!commitQueued) {", "if (!commitQueued) {\n                static_cast<void>(transport->quarantine(field));")},
        "relief single cleanup")
    key = "flat_select.inc"
    variant("flat-double-quarantine", {key: once(baseline[key],
        "if (!commitQueued) return ExternalSelection::Budget;",
        "if (!commitQueued) { (void)externalTransport->quarantine(field); return ExternalSelection::Budget; }")},
        "flat single cleanup")
    variant("flat-exception-stale-markers", {key: once(baseline[key],
        "settleExternal(false);\n            throw;",
        "(void)externalTransport->quarantine(field);\n            throw;")},
        "flat pending identity cleared")
    variant("flat-premature-acquisition", {key: once(baseline[key],
        "slot.externalPending = true;",
        "slot.externalPending = true;\n        ++externalAcquisitions;")},
        "flat pending acquisition count")
    resident = block(baseline[key],
        "        if (probe == VulkanFeedbackExternalTransport::VulkanReadState::Resident) {")
    variant("flat-lost-resident-reuse", {key: once(baseline[key], resident, "/* lost resident path */")},
        "resident reuse selected")
    for path, body in baseline.items():
        (scratch / path).write_text(body)
    print("PASS baseline and 6 compiled negative controls; actual consumer and FrameLoop bodies", flush=True)


if __name__ == "__main__":
    main()

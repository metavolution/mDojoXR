"""Execute WaterExternalChannel arm/read ownership without native resources."""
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
    channel = ROOT / "3dEpiSculpTMorph/water/WaterExternalChannel"
    header = channel.with_suffix(".h").read_text()
    source = channel.with_suffix(".cpp").read_text()
    declarations = block(header, "class WaterExternalChannel final :") + ";"
    # Expose state to the fixture; no production decision or lifetime is rewritten.
    declarations = once(declarations, "private:", "public:")
    declarations = block(header, "struct WaterNativeRead {") + ";\n" + declarations
    methods = [
        ("class WaterExternalChannel::ReadPreparation final {", ";"),
        ("bool WaterExternalChannel::contains(", ""),
        ("bool WaterExternalChannel::pushArmed(", ""),
        ("void WaterExternalChannel::quarantineLease(", ""),
        ("void WaterExternalChannel::quarantineTicket(", ""),
        ("bool WaterExternalChannel::commitVulkanRelease(", ""),
        ("bool WaterExternalChannel::arm(", ""),
        ("std::optional<WaterNativeRead> WaterExternalChannel::acquire(", ""),
    ]
    frame = (ROOT / "mGFX/include/mgfx/vk/FrameLoop.h").read_text()
    return {
        "frame_contract.inc": frame_contract(frame,
            (ROOT / "mGFX/src/vk/FrameLoop.cpp").read_text()),
        "water_loop.inc": block(frame, "    [[nodiscard]] bool frameActive() const noexcept"),
        "channel_decl.inc": declarations,
        "water_setup_guard.inc": block(source, "class WaterTransportSetup final {") + ";",
        "channel_impl.inc": "\n".join(block(source, marker) + suffix for marker, suffix in methods),
        "methods_recycle.inc": block(
            (ROOT / "3dEpiSculpTMorph/WaterMethodsStage.cpp").read_text(),
            "[channelPtr, transportPtr, lease, currentGen, nextGen](bool success) noexcept {"),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=ROOT / ".work/water-external-channel-settlement")
    parser.add_argument("--methods-only", action="store_true",
                        help="run only the Methods submit callback and its negative control")
    args = parser.parse_args()
    scratch = args.output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    baseline = sources()
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    if not compiler:
        raise AssertionError("CXX must name a compiler; no build fallback")

    def variant(name, changed=None, expected_failure=None):
        for path, body in baseline.items():
            (scratch / path).write_text((changed or {}).get(path, body))
        binary = scratch / ("fixture" if expected_failure is None else "negative")
        command = compiler + ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror",
            f"-I{ROOT / 'include'}", f"-I{ROOT / 'mGFX/include'}",
            f"-I{ROOT / '3dEpiSculpTMorph'}", f"-I{scratch}",
            str(ROOT / "mGFX/tests/test_water_external_channel_settlement.cpp"), "-o", str(binary)]
        if args.methods_only:
            command.insert(len(compiler), "-DMETHODS_RECYCLE_ONLY=1")
        built = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=30)
        if built.returncode:
            raise AssertionError(f"{name}: compile failed\n{built.stdout}{built.stderr}")
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=10)
        if expected_failure is None:
            if result.returncode:
                raise AssertionError(f"{name}: {result.stdout}{result.stderr}")
            print(result.stdout.strip(), flush=True)
        elif result.returncode != 1 or expected_failure not in result.stderr:
            raise AssertionError(f"{name}: wrong negative-control failure\n{result.stdout}{result.stderr}")
        print(f"PASS {name}", flush=True)

    variant("baseline")
    variant("methods-recycle-without-read-release", {"methods_recycle.inc": once(
        baseline["methods_recycle.inc"],
        "transportPtr->recycleVulkanReadSubmitted(\n                                        lease, currentGen, nextGen, &nextTicket)",
        "transportPtr->markVulkanReleaseSubmitted(\n                                        lease.slotIndex, nextGen, &nextTicket)")},
        "methods accepted recycle")
    if args.methods_only:
        for path, body in baseline.items():
            (scratch / path).write_text(body)
        print("PASS Methods baseline and negative control; no GPU/runtime build", flush=True)
        return
    key = "channel_impl.inc"
    source = baseline[key]
    arm = block(source, "bool WaterExternalChannel::arm(")
    def arm_variant(name, old, new, reason):
        variant(name, {key: once(source, arm, once(arm, old, new))}, reason)
    arm_variant("double-arm-rollback", "if (!callbackQueued) return false;",
        "if (!callbackQueued) { --scheduledArms_; scheduled_[slot]=false; return false; }",
        "arm rollback once")
    arm_variant("missing-arm-exception-rollback",
        "if (scheduled_[slot]) { --scheduledArms_; scheduled_[slot]=false; }",
        "/* lost local rollback */", "arm exception rollback")
    arm_variant("arm-commits-rejected-submit", "if (!accepted) return;",
        "static_cast<void>(accepted);", "rejected arm no release")
    acquire = block(source, "std::optional<WaterNativeRead> WaterExternalChannel::acquire(")
    def acquire_variant(name, old, new, reason):
        variant(name, {key: once(source, acquire, once(acquire, old, new))}, reason)
    acquire_variant("read-refusal-double-cleanup",
        "preparation.commit();\n        if (!callbackQueued) return std::nullopt;",
        "if (!callbackQueued) return std::nullopt;\n        preparation.commit();",
        "read cleanup once")
    acquire_variant("read-queued-local-cleanup", "preparation.commit();",
        "/* local cleanup still armed */", "queued read remains pending")
    acquire_variant("missing-same-frame-reuse", "if (frameAttempt_!=engine.activeFrameAttempt()) {",
        "if (true) {", "same-frame shared read")
    guard = block(source, "class WaterExternalChannel::ReadPreparation final {")
    mutated = once(guard, "channel_.quarantineLease(ready_.lease,ready_.generation);\n        channel_.ready_.reset();",
                   "/* lost preparation cleanup */")
    variant("missing-read-preparation-cleanup", {key: once(source, guard, mutated)}, "read cleanup once")
    setup = baseline["water_setup_guard.inc"]
    variant("missing-setup-rollback", {"water_setup_guard.inc": once(
        setup, "body_.endExternalTransport();", "(void)body_;")}, "partial setup rolls back once")
    for path, body in baseline.items():
        (scratch / path).write_text(body)
    print("PASS baseline and 9 compiled negative controls; actual water, Methods and FrameLoop bodies", flush=True)


if __name__ == "__main__":
    main()

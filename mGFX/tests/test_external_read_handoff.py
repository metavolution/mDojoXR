"""Run production external-read routing and FrameLoop closure settlement headlessly."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError(f"production boundary is not unique: {old!r}")
    return source.replace(old, new, 1)


def frame_contract(header, implementation):
    # Bodies and inline storage are production code; only device backing is fake.
    pieces = [
        block(header, "    struct SubmitCommit {") + ";",
        block(header, "    [[nodiscard]] bool canEnqueueSubmission("),
        block(header, "    template <typename TFn>\n        requires (!std::is_same_v<std::remove_cvref_t<TFn>, SubmitCommit>)"),
        block(header, "    struct InlineSubmitCommitSlot final {") + ";",
        block(header, "    template <typename TFn>\n    static void invokeRejectedSubmitCommit("),
        block(header, "    static void resolveInlineSubmitCommit("),
        once(block(implementation, "void FrameLoop::resolveSubmitCommits("),
             "void FrameLoop::resolveSubmitCommits", "void settle"),
    ]
    constants = [line for line in header.splitlines()
                 if "static constexpr std::size_t kInlineSubmitCommitBytes =" in line]
    if len(constants) != 1:
        raise AssertionError("inline callback size declaration changed")
    return constants[0] + "\n" + "\n".join(pieces) + "\n"


def discard_result(source, signature, call):
    original = block(source, signature)
    replacement = once(original, "return " + call + ";",
                       "static_cast<void>(" + call + ");\n    return true;")
    return once(source, original, replacement)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=ROOT / ".work/external-read-handoff-contract")
    args = parser.parse_args()
    scratch = args.output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    header = (ROOT / "3dEpiSculpTMorph/ExperimentZeroCopyHandoff.h").read_text()
    marker = "namespace epi_sculpt {"
    if header.count(marker) != 1:
        raise AssertionError("handoff namespace boundary changed")
    handoff = header[header.index(marker):]
    frame = frame_contract((ROOT / "mGFX/include/mgfx/vk/FrameLoop.h").read_text(),
                           (ROOT / "mGFX/src/vk/FrameLoop.cpp").read_text())
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    if not compiler:
        raise AssertionError("CXX must name a compiler; no build fallback")

    def variant(name, routing, callbacks, expected_failure=None):
        # Reuse three paths for all variants; keep artifacts bounded and local.
        (scratch / "handoff.inc").write_text(routing)
        (scratch / "frame_contract.inc").write_text(callbacks)
        binary = scratch / ("fixture" if expected_failure is None else "negative")
        command = compiler + ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror",
                              f"-I{ROOT / 'include'}", f"-I{ROOT / 'mGFX/include'}",
                              f"-I{ROOT / '3dEpiSculpTMorph'}", f"-I{scratch}",
                              str(ROOT / "mGFX/tests/test_external_read_handoff.cpp"),
                              "-o", str(binary)]
        built = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=30)
        if built.returncode:
            raise AssertionError(f"{name}: fixture compile failed\n{built.stdout}{built.stderr}")
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True,
                                text=True, timeout=10)
        if expected_failure is None:
            if result.returncode:
                raise AssertionError(f"{name}: {result.stdout}{result.stderr}")
            print(result.stdout.strip(), flush=True)
        elif result.returncode != 1 or expected_failure not in result.stderr:
            raise AssertionError(f"{name}: negative control did not fail as expected\n"
                                 f"{result.stdout}{result.stderr}")
        print(f"PASS {name}", flush=True)

    variant("baseline", handoff, frame)
    variant("recycle-without-closing-read", once(handoff,
        "transport.recycleVulkanReadSubmitted(\n                    lease, currentGeneration, nextGeneration, &nextTicket)",
        "transport.markVulkanReleaseSubmitted(\n                    lease.slotIndex, nextGeneration, &nextTicket)"),
        frame, "accepted recycle")
    guard = "if (scheduled == ExperimentExternalReadSchedule::Rejected) return false;"
    if handoff.count(guard) != 2:
        raise AssertionError("expected both retirement/rebuild rejection guards")
    variant("rejected-fallthrough", handoff.replace(guard, "/* old fallthrough */"),
            frame, "single quarantine")
    completion = "scheduleExternalVulkanReadCompletion(\n        transport, lease, generation, loop, [] {})"
    mutated = discard_result(handoff,
        "[[nodiscard]] inline bool scheduleExternalVulkanReadCompletion(\n"
        "    TTransport& transport,\n    const TLease& lease,\n"
        "    std::uint64_t generation,\n    mgfx::vk::FrameLoop& loop)", completion)
    variant("lost-completion-overload-result", mutated, frame, "wrapper refusal")
    for name in ("rebuildFromExternalVulkanRead", "rebuildFromExternalVulkanReadAndRecycle"):
        signature = (f"inline bool {name}(\n    TTransport& transport," +
                     ("\n    TRing& ring,\n    TProducer& producer," if name.endswith("AndRecycle") else "") +
                     "\n    const TLease& lease,")
        # The no-failure overload shares this prefix; select the long signature.
        if not name.endswith("AndRecycle"):
            signature += ("\n    std::uint64_t generation,\n    mgfx::vk::FrameLoop& loop,"
                          "\n    TRebuild&& rebuild,\n    TOnSubmitFailure&& onSubmitFailure)")
        call = ("scheduleExternalVulkanReadCompletion(\n"
                "        transport, lease, generation, loop,\n"
                "        std::forward<TOnSubmitFailure>(onSubmitFailure))")
        mutated = discard_result(handoff, signature, call)
        variant("lost-" + name + "-result", mutated, frame, "wrapper refusal")
    undo = "reservations.undoTake(*nextGeneration);"
    if handoff.count(undo) != 2:
        raise AssertionError("expected both read reservation rollbacks")
    variant("lost-reservation-undo", handoff.replace(undo, "/* lost undo */"),
            frame, "reservation rollback")
    original = "if (slot == nullptr) {\n            invokeRejectedSubmitCommit(fn);\n            return false;"
    variant("lost-inline-refusal-settlement", handoff,
            once(frame, original, "if (slot == nullptr) {\n            return false;"),
            "inline refusal settlement")
    original = "} catch (...) {\n            invokeRejectedSubmitCommit(fn);\n            return false;"
    variant("lost-storage-failure-settlement", handoff,
            once(frame, original, "} catch (...) {\n            return false;"),
            "storage failure settlement")
    # Leave the production baseline, not a mutant, as the reviewable artifact.
    (scratch / "handoff.inc").write_text(handoff)
    (scratch / "frame_contract.inc").write_text(frame)
    print("PASS baseline and 8 compiled negative controls; no GPU/runtime build", flush=True)


if __name__ == "__main__":
    main()

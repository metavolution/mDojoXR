"""Run real native step/host branches against real sessions and a fake transport."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def between(text, start, end):
    if text.count(start) != 1 or text.count(end) != 1:
        raise AssertionError(f"production branch boundary changed: {start!r}")
    return start + text.split(start, 1)[1].split(end, 1)[0]


def run(command, expected=0):
    result = subprocess.run(command, text=True, capture_output=True, timeout=60, cwd=ROOT)
    if (result.returncode == 0) != (expected == 0):
        raise AssertionError(f"command returned {result.returncode}: {shlex.join(map(str, command))}\n"
                             + result.stdout + result.stderr)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--library", type=Path, help="existing water-contract archive from the selected build")
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/water-single-step")
    args = parser.parse_args()
    scratch = args.output.absolute()
    scratch.relative_to(ROOT)  # Compiler artifacts stay in this checkout.
    scratch.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    flags = ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra", "-Wno-misleading-indentation",
             f"-I{SCULPT}", f"-I{ROOT / 'include'}", f"-I{scratch}", "-pthread"]
    header = (SCULPT / "water/WaterExternalChannel.h").read_text()
    declarations = between(header, "    std::string step(", "    // One ready lease")
    source = (SCULPT / "water/WaterExternalChannel.cpp").read_text()
    methods = between(source, "std::string WaterExternalChannel::step(",
                      "std::optional<WaterNativeRead> WaterExternalChannel::acquire(")
    health = between(source, "WaterChannelHealth WaterExternalChannel::health() const noexcept {",
                     "bool WaterExternalChannel::contains(")
    host_source = (SCULPT / "island01/island01_demo.cpp").read_text()
    start = "            if(error.empty() && shouldAdvance && !body.publicationPending() && !externalFault[i]) {"
    tail = host_source.split(start, 1)
    if len(tail) != 2:
        raise AssertionError("host step branch is missing")
    host = start + tail[1].split("            if(!error.empty()) {", 1)[0]
    (scratch / "water_single_step_declarations.inc").write_text(declarations)
    (scratch / "water_channel_health.inc").write_text(health)
    (scratch / "water_single_step_host.inc").write_text(host)
    objects = []
    if args.library:
        library = args.library.absolute()
        library.relative_to(ROOT)
        if not library.is_file():
            raise AssertionError(f"missing water-contract archive: {library}")
        objects.append(str(library))
    else:
        for name in ("WaterFieldContract", "WaterMethodRegistry", "WaterBodySession"):
            obj = scratch / f"{name}.o"
            run(compiler + flags + ["-c", str(SCULPT / f"water/{name}.cpp"), "-o", str(obj)])
            objects.append(str(obj))

    def check_variant(name, body, caller, expected=0):
        (scratch / "water_single_step_methods.inc").write_text(body)
        (scratch / "water_single_step_host.inc").write_text(caller)
        binary = scratch / name
        run(compiler + flags + [str(ROOT / "mGFX/tests/test_water_single_step.cpp"),
                                *objects, "-o", str(binary)])
        checked = run([str(binary)], expected)
        print(f"{name}: {'PASS' if expected == 0 else 'expected rejection'}", flush=True)
        return checked

    try:
        check_variant("contract", methods, host)
        wording = methods.replace('"single step is waiting for an available external slot"',
                                  '"native slot temporarily held"')
        if wording == methods:
            raise AssertionError("diagnostic mutation did not reach the real branch")
        check_variant("changed-diagnostic", wording, host)
        mutation = host.replace("if(singleStepWaitingForSlot)", "if(!error.empty())")
        if mutation == host:
            raise AssertionError("retry-all mutation did not reach the real host branch")
        rejected = check_variant("retry-all-negative-control", methods, mutation, expected=1)
        if "retry permission" not in rejected.stderr and "retried the queued tick" not in rejected.stderr:
            raise AssertionError("negative control failed outside the intended retry assertion: " + rejected.stderr)
        unlatched = methods.replace('        faulted_=true;\n        return {"external water release ticket is stale"};',
                                   '        return {"external water release ticket is stale"};')
        if unlatched == methods:
            raise AssertionError("fault-latch mutation did not reach the real branch")
        rejected = check_variant("unlatched-stale-ticket-negative-control", unlatched, host, expected=1)
        if "stale ticket was not visible in channel health" not in rejected.stderr:
            raise AssertionError("stale-ticket negative control failed outside health assertion: " + rejected.stderr)
        forced_admission = host.replace(
            "oceanElapsedCredit.settle(receipt.elapsedAdmitted,!receipt.diagnostic.empty());",
            "oceanElapsedCredit.settle(true,!receipt.diagnostic.empty());")
        if forced_admission == host:
            raise AssertionError("forced elapsed admission mutation did not reach the real host branch")
        rejected = check_variant("forced-elapsed-admission-negative-control", methods, forced_admission, expected=1)
        if "host consumed elapsed credit without a slot" not in rejected.stderr:
            raise AssertionError("forced-admission control failed outside the intended assertion: " + rejected.stderr)
        lost_failure = host.replace(
            "oceanElapsedCredit.settle(receipt.elapsedAdmitted,!receipt.diagnostic.empty());",
            "oceanElapsedCredit.settle(receipt.elapsedAdmitted,false);")
        if lost_failure == host:
            raise AssertionError("lost diagnostic mutation did not reach the real host branch")
        rejected = check_variant("lost-elapsed-diagnostic-negative-control", methods, lost_failure, expected=1)
        if "host replayed ambiguous failed elapsed offer" not in rejected.stderr:
            raise AssertionError("lost-diagnostic control failed outside the intended assertion: " + rejected.stderr)
    finally:
        # Even failed mutation checks leave generated includes at production source.
        (scratch / "water_single_step_methods.inc").write_text(methods)
        (scratch / "water_single_step_host.inc").write_text(host)


if __name__ == "__main__":
    main()

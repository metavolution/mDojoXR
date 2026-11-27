"""Run actual raw-history code against controlled host/native boundaries.

This fixture models command recording, submission and device-local bytes; it
does not establish Vulkan synchronization, external semaphore, or GPU results.
"""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / ".work/water-raw-history-fixture")
    parser.add_argument("--mutation-check", action="store_true",
                        help="also prove selected defects are detected by the fixture")
    args = parser.parse_args()
    scratch = args.output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    header = (ROOT / "3dEpiSculpTMorph/water/WaterRawInputHistory.h").read_text()
    source = (ROOT / "3dEpiSculpTMorph/water/WaterRawInputHistory.cpp").read_text()
    (scratch / "raw_history_class.inc").write_text(block(header, "class WaterRawInputHistory final {") + ";\n")
    marker = "namespace epi_sculpt::water {"
    if source.count(marker) != 1:
        raise AssertionError("raw history namespace changed")
    implementation = source[source.index(marker):]
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    if not compiler:
        raise AssertionError("CXX must name a compiler")
    binary = scratch / "fixture"
    command = compiler + ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
        f"-I{ROOT / 'include'}", f"-I{ROOT / 'mGFX/include'}",
        f"-I{ROOT / '3dEpiSculpTMorph'}", f"-I{scratch}",
        str(ROOT / "mGFX/tests/test_water_raw_history_fixture.cpp"), "-o", str(binary)]
    def run_variant(name, body, expected=None):
        (scratch / "raw_history_impl.inc").write_text(body)
        subprocess.run(command, cwd=ROOT, check=True, timeout=60)
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=30)
        if expected is None:
            if result.returncode:
                raise AssertionError(f"{name}: {result.stdout}{result.stderr}")
        elif result.returncode != 1 or expected not in result.stderr:
            raise AssertionError(f"{name}: wrong mutation result {result.returncode}: {result.stdout}{result.stderr}")
        print(f"PASS {name}: {result.stdout.strip() or expected}", flush=True)

    run_variant("baseline", implementation)
    if args.mutation_check:
        def mutate(name, before, after, failure):
            if implementation.count(before) != 1:
                raise AssertionError(f"{name}: source boundary changed")
            run_variant(name, implementation.replace(before, after, 1), failure)

        mutate("reset-identity", "a.resetEpoch==b.resetEpoch && a.domainGeneration==b.domainGeneration",
               "a.domainGeneration==b.domainGeneration", "wrong reset cannot hit retained snapshot")
        mutate("region-identity", "x.region.byteOffset==y.region.byteOffset &&\n        x.region.byteSize==y.region.byteSize",
               "x.region.byteSize==y.region.byteSize", "wrong source region cannot hit retained snapshot")
        mutate("recording-receipt", "candidate->receipt.recorded=true;",
               "/* copy was not certified */", "recorded copy acceptance")
        mutate("protected-overflow", "state_->allProtected=true;return;",
               "state_->allProtected=false;return;", "protection overflow must fail closed")
        mutate("retired-admission", "observation().liveRingBytes>kMaxResidentBytes-ringBytes",
               "observation().residentRingBytes>kMaxResidentBytes-ringBytes", "in-flight retired backing must remain budgeted")
    (scratch / "raw_history_impl.inc").write_text(implementation)


if __name__ == "__main__":
    main()

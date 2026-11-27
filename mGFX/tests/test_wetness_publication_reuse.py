"""Compile and run the real wetness bridge against CPU-only image/engine fakes."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / ".work/wetness-reuse56"


def run(command, expected_failure=None):
    result = subprocess.run(command, cwd=ROOT, env={**os.environ, "TMPDIR": str(OUT)},
                            capture_output=True, text=True, timeout=60)
    if expected_failure is not None:
        if result.returncode == 0 or expected_failure not in result.stderr:
            raise AssertionError("control missed its intended runtime assertion:\n" +
                                 result.stdout + result.stderr)
    elif result.returncode:
        raise AssertionError(f"command failed: {shlex.join(command)}\n{result.stdout}{result.stderr}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--control", action="store_true")
    args = parser.parse_args()
    OUT.mkdir(parents=True, exist_ok=True)
    binary = OUT / "wetness-publication-reuse"
    command = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
        "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
        "-I" + str(ROOT / "mGFX/tests/wetness_publication_fixture"),
        "-I" + str(ROOT / "3dEpiSculpTMorph"),
        str(ROOT / "mGFX/tests/test_wetness_publication_reuse.cpp"),
        str(ROOT / "3dEpiSculpTMorph/ExperimentGroundWetnessRenderBridge.cpp"),
        "-o", str(binary)]
    run(command)
    run([str(binary)])
    print("wetness publication CPU policy fixture passed (no GPU execution)")
    if args.control:
        source = (ROOT / "3dEpiSculpTMorph/ExperimentGroundWetnessRenderBridge.cpp").read_text()
        canonical = "encodedScratch_[index] = {wetByte, 0U, 0U, 255U};"
        if source.count(canonical) != 1:
            raise AssertionError("scalar encoding control boundary changed")
        scalar_mutant = source.replace(canonical,
            "encodedScratch_[index] = {wetByte, static_cast<std::uint8_t>("
            "std::lround(std::clamp(puddle, 0.0f, 1.0f) * 255.0f)), 0U, 255U};", 1)
        boundary = "            if (owner == pool_.end()) return false;"
        if source.count(boundary) != 1:
            raise AssertionError("identical-publication allocation control boundary changed")
        allocation_mutant = source.replace(boundary, boundary +
            "\n            auto unnecessary = std::make_shared<int>(1); (void)unnecessary;", 1)
        with tempfile.TemporaryDirectory(prefix="wetness-control-", dir=OUT) as directory:
            work = Path(directory)
            mutant = work / "wetness.cpp"
            control_binary = work / "contract"
            control_command = command.copy()
            control_command[control_command.index(str(ROOT / "3dEpiSculpTMorph/ExperimentGroundWetnessRenderBridge.cpp"))] = str(mutant)
            control_command[-1] = str(control_binary)
            for mutant_source, expected, message in (
                (scalar_mutant, "ignoredChannelsDidNotUpload", "unused-channel control: intended extra upload rejected"),
                (allocation_mutant, "identicalPublicationExactlyOneAllocation", "allocation control: extra allocation rejected"),
            ):
                mutant.write_text(mutant_source)
                run(control_command)
                run([str(control_binary)], expected_failure=expected)
                print(message)


if __name__ == "__main__":
    main()

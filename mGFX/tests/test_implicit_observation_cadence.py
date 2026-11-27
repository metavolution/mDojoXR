"""Run only the device-free implicit cadence fixture and its flagship wiring guard."""
from pathlib import Path
import re
import shutil
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"
OUTPUT = ROOT / "build-slice-checks/implicit-reset"


class ImplicitResetComparisonContract(unittest.TestCase):
    def test_deferred_mode_settlement_with_release_checks(self):
        compiler = shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable; implicit settlement unqualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        binary = OUTPUT / "test_implicit_mode_settlement"
        compiled = subprocess.run([
            compiler, "-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra", "-Werror",
            "-I", str(SCULPT),
            str(ROOT / "mGFX/tests/test_implicit_mode_settlement.cpp"), "-o", str(binary),
        ], text=True, capture_output=True, timeout=20)
        self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
        checked = subprocess.run([str(binary)], text=True, capture_output=True, timeout=5)
        self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
        print(checked.stdout.strip())

    def test_device_free_behavior(self):
        compiler = shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable; implicit cadence unqualified")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        binary = OUTPUT / "test_implicit_observation_cadence"
        compiled = subprocess.run([
            compiler, "-std=c++20", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
            "-I", str(SCULPT),
            str(ROOT / "mGFX/tests/test_implicit_observation_cadence.cpp"),
            str(SCULPT / "SculptureGpuAbi.cpp"), "-o", str(binary),
        ], text=True, capture_output=True, timeout=20)
        self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
        checked = subprocess.run([str(binary)], text=True, capture_output=True, timeout=5)
        self.assertEqual(checked.returncode, 0, checked.stdout + checked.stderr)
        print(checked.stdout.strip())

    def test_flagship_keeps_token_policy_and_original_payload(self):
        source = (SCULPT / "SculptureApplicationProduction.cpp").read_text()
        prepare = source.split("void SculptureApplication::prepareImplicitProduction(", 1)[1]
        prepare = prepare.split("\nstd::uint64_t SculptureApplication::", 1)[0]
        # Supplement the behavioral fixture with the actual application binding:
        # token existence survives acknowledgment; pending() alone does not.
        self.assertRegex(prepare, re.compile(
            r"implicitObservationCadence_\.beginAttempt\(\s*observationSeconds,\s*request,\s*"
            r"presentationBindings_->director\(\)\.implicitUpdateHz\(\),\s*"
            r"framePlan\.temporalReset\(\)\.pending\(SculptureProductionRoute::ImplicitField\),\s*"
            r"framePlan\.temporalReset\(\)\.sequence\s*!=\s*0U\s*"
            r"\?\s*ImplicitObservationCadence::ResetComparison::CommandToken\s*"
            r":\s*ImplicitObservationCadence::ResetComparison::Payload", re.S))
        self.assertIn("pending->request = request;", prepare)
        self.assertRegex(prepare, r"submitImplicitObservation\(\s*request,")
        # Acceptance retains the producer request, so delayed settlement needs
        # no separately normalized copy or mutable live comparison state.
        self.assertRegex(source, r"implicitObservationCadence_\.completeAttempt\(\s*"
                         r"pending->request,\s*report\.accepted\(\)\)")


if __name__ == "__main__":
    unittest.main()

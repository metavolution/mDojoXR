"""Exercise actual implicit-session preparation and host submission bodies."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"
OUTPUT = ROOT / ".work" / "implicit-session-boundary"


def between(source, start, end):
    if source.count(start) != 1 or source.count(end) != 1:
        raise AssertionError(f"cannot uniquely delimit {start}")
    return start + source.split(start, 1)[1].split(end, 1)[0]


class ImplicitSessionBoundary(unittest.TestCase):
    def test_production_session_methods(self):
        compiler = shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable")
        source = (SCULPT / "SculptureImplicitObservationSession.cpp").read_text()
        mapping = between(source, "    [[nodiscard]] ImplicitProductionAttemptOutcome mapImplicitSubmissionResult(",
                          "\n} // namespace\n\nSculptureImplicitObservationSession::")
        observation = between(source, "ImplicitFrameIdentity SculptureImplicitObservationSession::implicitPublishedFrame()",
                              "\nvoid SculptureImplicitObservationSession::submitImplicitObservation(")
        host_submit = between(source, "void SculptureImplicitObservationSession::submitImplicitObservation(",
                              "    // Quarantine records reported failures;")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as folder:
            scratch = Path(folder)
            # Only the host-staged early-return branch is compiled; external
            # transport continues to be owned and tested at its own boundary.
            (scratch / "implicit_session_methods.inc").write_text(mapping + observation + host_submit + "\n}\n")
            binary = scratch / "fixture"
            result = subprocess.run([
                compiler, "-std=c++20", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", f"-I{SCULPT}", f"-I{scratch}",
                str(ROOT / "mGFX/tests/test_implicit_session_boundary.cpp"),
                str(SCULPT / "SculptureGpuAbi.cpp"), "-o", str(binary),
            ], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()

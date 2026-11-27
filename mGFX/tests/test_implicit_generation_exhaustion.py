"""Run the actual implicit application methods against bounded host doubles."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"
OUTPUT = ROOT / ".work" / "implicit-generation-exhaustion"


def method(source, start, end):
    if source.count(start) != 1 or source.count(end) != 1:
        raise AssertionError(f"cannot uniquely delimit {start}")
    return start + source.split(start, 1)[1].split(end, 1)[0]


class ImplicitGenerationExhaustion(unittest.TestCase):
    def test_real_application_boundary(self):
        compiler = shutil.which("g++")
        if compiler is None:
            self.skipTest("g++ unavailable")
        source = (SCULPT / "SculptureApplicationProduction.cpp").read_text()
        helper = method(source, "[[nodiscard]] constexpr std::uint64_t nextProducerGeneration32(",
                        "\n[[nodiscard]] epi::CanonicalFeedbackProductionResult")
        observation = method(source, "void SculptureApplication::observeImplicitProductionPublication(",
                             "\nvoid SculptureApplication::cancelPendingImplicitProductions(")
        prepare = method(source, "void SculptureApplication::prepareImplicitProduction(",
                         "\nstd::uint64_t SculptureApplication::publishedProductionReceiptSequence(")
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as folder:
            scratch = Path(folder)
            (scratch / "implicit_generation_methods.inc").write_text(helper + observation + prepare)
            binary = scratch / "fixture"
            result = subprocess.run([
                compiler, "-std=c++20", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=undefined", f"-I{SCULPT}", f"-I{scratch}",
                str(ROOT / "mGFX/tests/test_implicit_generation_exhaustion.cpp"),
                "-o", str(binary),
            ], capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()

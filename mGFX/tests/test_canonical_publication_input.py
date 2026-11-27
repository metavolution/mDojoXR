"""Execute actual canonical dispatch/selection with controlled native outcomes."""
from pathlib import Path
import os
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"
OUTPUT = ROOT / ".work/canonical-publication-input"


def extract(source, start, end):
    if source.count(start) != 1 or source.count(end) != 1:
        raise AssertionError(f"cannot uniquely delimit {start}")
    return start + source.split(start, 1)[1].split(end, 1)[0]


class CanonicalPublicationInput(unittest.TestCase):
    def test_actual_dispatch_and_selection(self):
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler, "g++ unavailable; canonical input unqualified")
        generated = Path(os.environ.get("EPI2_TEST_GENERATED_INCLUDE",
            ROOT / "build/epi2-launcher/generated/epi2/include"))
        self.assertTrue((generated / "epi/transform/generated_inner_math.hpp").is_file(),
                        "existing generated math required; do not trigger a full build")
        production = (SCULPT / "SculptureApplicationProduction.cpp").read_text()
        application = (SCULPT / "SculptureApplication.h").read_text()
        presentation = (SCULPT / "SculptureApplicationPresentation.cpp").read_text()
        fragments = {
            "canonical_execution_declarations.inc": extract(application,
                "    struct CanonicalExternalSubmission {",
                "\n    void dispatchCanonicalFeedback("),
            "canonical_execution.inc": extract(production,
                "void SculptureApplication::deferCanonicalProduction(",
                "\nvoid SculptureApplication::dispatchCanonicalFeedback("),
            "canonical_helpers.inc": extract(production,
                "[[nodiscard]] constexpr std::uint64_t nextNonZeroSequence(",
                "\n[[nodiscard]] bool restoreCanonicalFeedbackCheckpoint("),
            "canonical_restore.inc": extract(production,
                "[[nodiscard]] bool restoreCanonicalFeedbackCheckpoint(",
                "\n} // namespace\n\nvoid SculptureApplication::beginCompactHostStagedTransition("),
            "canonical_dispatch.inc": extract(production,
                "void SculptureApplication::dispatchCanonicalFeedback(",
                "\n// we isolate performance analytics"),
            "canonical_observe.inc": extract(production,
                "void SculptureApplication::observeCanonicalProductionPublication(",
                "\nvoid SculptureApplication::observeImplicitProductionPublication("),
            "canonical_select.inc": extract(presentation,
                "    std::optional<CanonicalFeedbackFrameSelection> canonicalFrameSelection;",
                "    // -------------------------------------------------------------------------\n"
                "    // Educational Annotation: CAMERA DISPATCH"),
        }
        OUTPUT.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=OUTPUT) as directory:
            scratch = Path(directory)
            for name, content in fragments.items():
                (scratch / name).write_text(content)
            binary = scratch / "fixture"
            result = subprocess.run([
                compiler, "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                "-Wno-unknown-pragmas", "-Wno-unused-parameter", "-fsanitize=undefined",
                "-fno-sanitize-recover=undefined",
                "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
                f"-I{generated}", f"-I{ROOT / 'epiC/src'}", f"-I{SCULPT}", f"-I{scratch}",
                str(ROOT / "mGFX/tests/test_canonical_publication_input.cpp"),
                str(SCULPT / "SculptureModeProjection.cpp"),
                str(SCULPT / "SculptureFractalCatalog.cpp"),
                "-o", str(binary),
            ], cwd=ROOT, capture_output=True, text=True, timeout=45)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([str(binary)], cwd=ROOT,
                                    capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            print(result.stdout, end="")


if __name__ == "__main__":
    unittest.main()

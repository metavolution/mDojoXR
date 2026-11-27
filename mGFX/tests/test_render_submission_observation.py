"""Exercise Engine's production snapshot and submission publication helpers."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

PROJECT = Path(__file__).resolve().parents[1]


def definition(source, marker):
    start = source.index(marker)
    body = source.index("{", start)
    depth = 0
    for index in range(body, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise ValueError(marker)


class RenderSubmissionObservationTest(unittest.TestCase):
    def test_snapshot_and_publication(self):
        compiler = shutil.which("g++")
        self.assertIsNotNone(compiler)
        source = (PROJECT / "src/Engine.cpp").read_text()
        helpers = "\n".join(definition(source, marker) for marker in (
            "[[nodiscard]] RenderFrameSubmissionObservation snapshotRenderSubmission(",
            "void publishRenderSubmission(",
        ))
        with tempfile.TemporaryDirectory(dir=PROJECT / "tests") as directory:
            directory = Path(directory)
            (directory / "helpers.inc").write_text(helpers)
            binary = directory / "observation"
            build = subprocess.run([
                compiler, "-std=c++23", "-O0", "-Wall", "-Wextra",
                f"-I{directory}", f"-I{PROJECT / 'include'}",
                str(PROJECT / "tests/test_render_submission_observation.cpp"), "-o", str(binary),
            ], cwd=PROJECT, capture_output=True, text=True, timeout=40)
            self.assertEqual(build.returncode, 0, build.stdout + build.stderr)
            result = subprocess.run([str(binary)], cwd=PROJECT, capture_output=True,
                                    text=True, timeout=5)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()

"""Run the actual native snapshot recorder with a GPU-free command sink.

Only the heavyweight owner constructor/resources are replaced by test doubles.
The public header and recorder/acceptance method bodies come from production.
"""
from pathlib import Path
import os
import resource
import signal
import shlex
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "epiC/src/epi/presentation/vulkan/canonical_feedback_field.cpp"
WORK = ROOT / ".work/native-feedback-snapshot-tests"


def function(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for pos in range(opening, len(source)):
        if source[pos] == "{":
            depth += 1
        elif source[pos] == "}":
            depth -= 1
            if depth == 0:
                return source[start:pos + 1]
    raise ValueError(f"unterminated method: {signature}")


def main():
    source = SOURCE.read_text()
    helper = function(source, "template <typename T> T vk_info")
    barrier = function(source, "VkImageMemoryBarrier image_barrier(")
    snapshot = function(source, "CanonicalFeedbackSnapshotRecord CanonicalFeedbackField::record_snapshot(")
    accept = function(source, "bool CanonicalFeedbackField::can_accept(")
    commit = function(source, "bool CanonicalFeedbackField::accept_submission(")
    # Each mutation must compile and fail at the specific runtime assertion it
    # targets; a build failure is not evidence that the test detects the defect.
    mutations = [
        ("missing candidate guard", "!can_accept(submission) ||", "", "threw && events.empty()"),
        ("wrong history image", "resources_->images[submission.imageIndex]",
         "resources_->images[1 - submission.imageIndex]", "copy.command == cmd"),
        ("missing sampled visibility", "VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL",
         "0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL", "b.command == cmd"),
    ]
    WORK.mkdir(parents=True, exist_ok=True)
    started = time.monotonic()
    with tempfile.TemporaryDirectory(prefix="run-", dir=WORK) as temp:
        temp = Path(temp)
        binary = temp / "snapshot"
        cmd = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++23", "-O0", "-g", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
            "-Wno-missing-field-initializers", "-Wno-unknown-pragmas",
            "-Wno-unused-parameter", "-fsanitize=undefined,bounds",
            "-fno-sanitize-recover=all", "-I", str(temp), "-I", str(ROOT / "epiC/src"),
            str(ROOT / "mGFX/tests/test_native_feedback_snapshot.cpp"), "-o", str(binary),
        ]
        def compile_case(method):
            (temp / "production_methods.inc").write_text(
                "\n\n".join([helper, barrier, method, accept, commit]) + "\n")
            subprocess.run(cmd, cwd=ROOT, check=True, timeout=60)

        compile_case(snapshot)
        subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=15)
        for name, old, new, diagnostic in mutations:
            if snapshot.count(old) != 1:
                raise AssertionError(f"mutation {name}: expected exactly one source match")
            compile_case(snapshot.replace(old, new, 1))
            result = subprocess.run([str(binary)], cwd=ROOT, timeout=15, capture_output=True,
                text=True, preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_CORE, (0, 0)))
            if result.returncode != -signal.SIGABRT or diagnostic not in result.stderr:
                raise AssertionError(f"mutation {name} was not diagnosed at runtime: "
                    f"exit={result.returncode}, stderr={result.stderr}")
            print(f"PASS detected mutation: {name}", flush=True)
    print(f"PASS native snapshot recorder and acceptance (actual methods, UBSan/bounds; "
          f"{time.monotonic() - started:.1f}s)", flush=True)


if __name__ == "__main__":
    main()

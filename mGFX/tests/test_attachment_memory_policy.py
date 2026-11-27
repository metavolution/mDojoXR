"""Exercise actual attachment memory selection with deterministic Vulkan doubles."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
HEADER = Path("mGFX/include/mgfx/SceneTargetLifecycle.h")
SOURCE = ROOT / "mGFX/tests/test_attachment_memory_policy.cpp"


def main():
    scratch_parent = ROOT / ".work/wave1-audit"
    scratch_parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="attachment-policy-", dir=scratch_parent) as directory:
        scratch = Path(directory)
        compiler = shlex.split(os.environ.get("CXX", "c++"))
        flags = ["-std=c++23", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
                 "-fno-sanitize-recover=undefined"]

        def build_and_run(name, include, expected):
            binary = scratch / name
            subprocess.run(compiler + flags + ["-I", str(include), "-I", str(ROOT / "mGFX/include"),
                                                str(SOURCE), "-o", str(binary)],
                           cwd=ROOT, check=True, timeout=90)
            result = subprocess.run([str(binary)], cwd=ROOT, text=True, capture_output=True, timeout=30)
            if result.returncode != expected:
                raise AssertionError(f"{name}: unexpected exit {result.returncode}\n{result.stdout}{result.stderr}")
            return result

        baseline = build_and_run("baseline", ROOT / "mGFX/include", 0)
        print(baseline.stdout.strip())
        header = (ROOT / HEADER).read_text()
        old = "(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0 &&\n            (flags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) == 0"
        if header.count(old) != 1:
            raise AssertionError("ordinary-memory negative control is no longer unique")
        mutant = scratch / "include/mgfx/SceneTargetLifecycle.h"
        mutant.parent.mkdir(parents=True)
        mutant.write_text(header.replace(old, "(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) != 0", 1))
        failed = build_and_run("lazy-first-mutant", scratch / "include", 1)
        if "fallback failed: result=-2 calls=1" not in failed.stderr:
            raise AssertionError(f"negative control did not reproduce the defect: {failed.stderr}")
        print("negative control detected: lazy-first fallback was not retried")


if __name__ == "__main__":
    main()

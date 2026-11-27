"""Execute actual epiC transport and neutral handoff/import contracts without a GPU."""
from pathlib import Path
import os
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[2]
OUT = ROOT / ".work/epic-transaction-alignment/tests"


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    common = compiler + ["-std=c++23", "-O0", "-g", "-Wall", "-Wextra",
        "-Werror", "-Wno-missing-field-initializers", "-fsanitize=undefined",
        "-fno-sanitize-recover=all", "-DEPI_OPENCL_NO_GL_INTEROP=1",
        "-I", str(ROOT / "mGFX/tests/fixtures/epi-feedback"),
        "-I", str(ROOT / "epiC/src")]
    cases = {
        "transport": ["mGFX/tests/test_epic_feedback_transaction.cpp",
            "epiC/src/presentation/vulkan_feedback_external_transport.cpp"],
        "submission": ["epiC/tests/feedback_external_submission.cpp"],
        "import": ["epiC/tests/external_texture_import.cpp"],
    }
    for name, sources in cases.items():
        binary = OUT / name
        command = common + [str(ROOT / p) for p in sources] + ["-o", str(binary)]
        subprocess.run(command, cwd=ROOT, check=True, timeout=60)
        subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=15)
        print(f"PASS {name} (actual implementation, strict warnings, UBSan)", flush=True)


if __name__ == "__main__":
    main()

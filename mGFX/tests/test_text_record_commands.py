"""Exercise the production recorder with host Vulkan command sinks."""
from pathlib import Path
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    out = ROOT / "build-slice-checks/text-record-commands"
    out.mkdir(parents=True, exist_ok=True)
    source = (ROOT / "mGFX/src/TextPass.cpp").read_text()
    (out / "text_record_commands.inc").write_text(
        block(source, "void TextPass::recordCommands(") + "\n\n" +
        block(source, "void TextPass::recordMultiviewStereoCommands(") + "\n")
    command = shlex.split(os.environ.get("CXX", "c++")) + [
        "-std=c++23", "-O0", "-Wall", "-Wextra", "-Werror", "-fsanitize=undefined",
        "-fno-sanitize-recover=undefined", "-I" + str(out),
        str(ROOT / "mGFX/tests/test_text_record_commands.cpp"), "-o", str(out / "contract")]
    subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(out)), check=True, timeout=30)
    subprocess.run([str(out / "contract")], cwd=ROOT, check=True, timeout=5)


if __name__ == "__main__":
    main()

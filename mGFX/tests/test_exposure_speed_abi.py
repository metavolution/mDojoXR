"""Compile the two exposure shaders and check their SPIR-V push-constant ABI.

The host's matching sizeof/offsetof assertions execute in test_exposure_reduction.
A shader compile/reflection check is not a renderer or GPU runtime test.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "mGFX/shaders"


def check_layout(disassembly, name):
    # Follow the actual PushConstant variable -> pointer -> struct -> float32,
    # rather than assuming a compiler-generated symbolic name for the block.
    variables = re.findall(r"^\s*%\S+\s*=\s*OpVariable\s+(%\S+)\s+PushConstant\b", disassembly, re.MULTILINE)
    if len(variables) != 1:
        raise RuntimeError(f"{name}: expected exactly one PushConstant variable")
    pointer = re.escape(variables[0])
    pointer_match = re.search(rf"^\s*{pointer}\s*=\s*OpTypePointer\s+PushConstant\s+(%\S+)\s*$", disassembly, re.MULTILINE)
    if pointer_match is None:
        raise RuntimeError(f"{name}: PushConstant pointer type missing")
    structure = re.escape(pointer_match.group(1))
    type_match = re.search(rf"^\s*{structure}\s*=\s*OpTypeStruct\s+(.+)$", disassembly, re.MULTILINE)
    if type_match is None:
        raise RuntimeError(f"{name}: PushConstant struct missing")
    members = type_match.group(1).split()
    if len(members) != 8:
        raise RuntimeError(f"{name}: expected eight push-constant members, found {members}")
    float32 = set(re.findall(r"^\s*(%\S+)\s*=\s*OpTypeFloat\s+32\s*$", disassembly, re.MULTILINE))
    if not all(member in float32 for member in members):
        raise RuntimeError(f"{name}: non-float32 push-constant member: {members}")
    offsets = re.findall(rf"^\s*OpMemberDecorate\s+{structure}\s+(\d+)\s+Offset\s+(\d+)\s*$", disassembly, re.MULTILINE)
    if sorted((int(index), int(offset)) for index, offset in offsets) != [(0, 0), (1, 4), (2, 8), (3, 12), (4, 16), (5, 20), (6, 24), (7, 28)]:
        raise RuntimeError(f"{name}: unexpected push offsets: {offsets}")
    print(f"{name}: eight float32 push members at offsets 0, 4, 8, 12, 16, 20, 24, 28 (32-byte extent)")


def main():
    compiler = shutil.which("glslc")
    disassembler = shutil.which("spirv-dis")
    validator = shutil.which("spirv-val")
    if not compiler or not disassembler:
        raise SystemExit("glslc and spirv-dis are required for shader ABI reflection")
    if not validator:
        print("SKIP: spirv-val unavailable; shader compilation and reflection still required")
    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="exposure-speed-abi-", dir=work_root) as directory:
        work = Path(directory)
        environment = dict(os.environ, TMPDIR=str(work))
        for name in ("exposure_histogram.comp", "exposure_average.comp"):
            output = work / f"{name}.spv"
            subprocess.run([compiler, "--target-env=vulkan1.3", str(SHADERS / name), "-o", str(output)],
                           cwd=ROOT, env=environment, check=True, timeout=60)
            if validator:
                subprocess.run([validator, "--target-env", "vulkan1.3", str(output)],
                               cwd=ROOT, env=environment, check=True, timeout=60)
            result = subprocess.run([disassembler, str(output)], cwd=ROOT, env=environment, check=True,
                                    text=True, capture_output=True, timeout=60)
            check_layout(result.stdout, name)


if __name__ == "__main__":
    main()

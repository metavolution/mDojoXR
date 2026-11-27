"""Exercise isolated direct/negative shader preparation without a GPU."""
from pathlib import Path
import argparse
import hashlib
import json
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[2]
SHADERS = ROOT / "mGFX/shaders"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / ".work/light-reference-prepare-test")
    parser.add_argument("--glslc", default="glslc")
    args = parser.parse_args()
    work = args.output.resolve()
    work.relative_to(ROOT)
    work.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="run-", dir=work))
    source = SHADERS / "mesh.frag"
    variants = []
    for line in source.read_text().splitlines():
        if line.startswith("//!variant "):
            defs = sorted(line.removeprefix("//!variant ").split())
            if "MGFX_MESH_LIGHTING_STAGE=3" in defs:
                variants.append("mesh.frag" + "".join("." + x.replace("=", "_") for x in defs) + ".spv")
    if not variants:
        raise AssertionError("missing stage-3 fixture variants")
    original = work / "input"
    original.mkdir()
    first = original / variants[0]
    subprocess.run([args.glslc, "-O", "--target-env=vulkan1.3", "-DMGFX_MESH_STABLE_BASE=1",
                    "-DMGFX_MESH_LIGHTING_STAGE=3", "-I", str(SHADERS), "-I", str(ROOT / "mGFX/include"),
                    str(source), "-o", str(first)], cwd=ROOT, check=True)
    # Inputs are intentionally aliases of one valid module: this test verifies
    # source transformation/isolation, not real pipeline compatibility.
    for name in variants[1:]:
        shutil.copyfile(first, original / name)
    before = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in original.glob("*.spv")}
    target = work / "sets"
    subprocess.run([sys.executable, str(ROOT / "mGFX/examples/nature_geometry/prepare_light_reference.py"),
                    "--shader-dir", str(original), "--output", str(target), "--glslc", args.glslc],
                   cwd=ROOT, check=True, timeout=120)
    after = {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in original.glob("*.spv")}
    if before != after:
        raise AssertionError("preparation changed input shader files")
    selected = {}
    for mode in ("clustered", "direct", "truncated"):
        directory = target / mode
        manifest = json.loads((directory / "light-reference.manifest.json").read_text())
        selected[mode] = manifest["selected_stage3_sha256"]
        if (directory / "light-reference.mode").read_text().strip() != mode or manifest["mode"] != mode:
            raise AssertionError("mode marker mismatch")
        if manifest["original_spirv_sha256"] != before:
            raise AssertionError("manifest did not record baseline module hashes")
        for name, expected in manifest["frozen_source_sha256"].items():
            frozen = target / "frozen-source" / name
            if hashlib.sha256(frozen.read_bytes()).hexdigest() != expected:
                raise AssertionError("frozen shader source identity mismatch")
        for name in variants:
            result = directory / name
            actual = hashlib.sha256(result.read_bytes()).hexdigest()
            if result.is_symlink() or actual != manifest["selected_stage3_sha256"][name]:
                raise AssertionError("private output or module identity mismatch")
        if mode != "clustered" and manifest["selected_stage3_sha256"][variants[0]] == before[variants[0]]:
            raise AssertionError("control did not produce a different module")
    if selected["direct"][variants[0]] == selected["truncated"][variants[0]]:
        raise AssertionError("direct and synthetic truncation controls must differ")
    print("light reference preparation: isolated controls and hashes passed")


if __name__ == "__main__":
    main()

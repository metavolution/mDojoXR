#!/usr/bin/env python3
"""Prepare isolated clustered/direct/truncated shader sets for one reference.

The direct and deliberately truncated controls are private compiled variants,
not renderer settings. Input is the completed shader directory from the same
source/build as the example. Never modify that directory or its SPIR-V files.
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[3]
SHADERS = ROOT / "mGFX/shaders"
INCLUDE = ROOT / "mGFX/include"


def inside_project(value):
    path = Path(value).resolve()
    path.relative_to(ROOT)
    return path


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--shader-dir", required=True, help="completed compiled shader directory")
    parser.add_argument("--output", required=True, help="new parent directory for three independent sets")
    parser.add_argument("--glslc", default="glslc")
    args = parser.parse_args()
    original = inside_project(args.shader_dir)
    output = inside_project(args.output)
    if not original.is_dir():
        raise ValueError("compiled shader directory does not exist")
    if output.exists():
        raise ValueError("output must be a new directory")
    binary_files = sorted(original.glob("*.spv"))
    if not binary_files:
        raise ValueError("no compiled shaders found")
    source = (SHADERS / "mesh.frag").read_text()
    predicate = "bool directLightLoop = planar.y > 0.5 || lightsData.activeCount <= MGFX_MESH_DIRECT_LIGHT_LOOP_MAX_SLOTS;"
    overflow = """if (clusterRequiresDirectLightSpan(count)) {
                directLightLoop = true;
                count = span;
            }"""
    if source.count(predicate) != 1 or source.count(overflow) != 1:
        raise ValueError("mesh shader control contract changed")
    variants = []
    for line in source.splitlines():
        if line.startswith("//!variant "):
            defines = sorted(line.removeprefix("//!variant ").split())
            if "MGFX_MESH_LIGHTING_STAGE=3" in defines:
                name = "mesh.frag" + "".join("." + x.replace("=", "_") for x in defines) + ".spv"
                if not (original / name).is_file():
                    raise ValueError(f"missing selected shader variant: {name}")
                variants.append((name, defines))
    if not variants:
        raise ValueError("no stage-3 mesh variants")

    output.mkdir(parents=True)
    frozen = output / "frozen-source"
    (frozen / "shaders").mkdir(parents=True)
    (frozen / "include/mgfx").mkdir(parents=True)
    (frozen / "shaders/mesh.frag").write_text(source)
    shutil.copytree(SHADERS / "lib", frozen / "shaders/lib")
    shutil.copyfile(INCLUDE / "mgfx/MeshLightingContract.h", frozen / "include/mgfx/MeshLightingContract.h")
    frozen_hashes = {str(p.relative_to(frozen)): digest(p) for p in sorted(frozen.rglob("*")) if p.is_file()}
    compiler = subprocess.run([args.glslc, "--version"], cwd=ROOT, check=True,
                              capture_output=True, text=True).stdout.strip()
    sources = {
        "direct": source.replace(predicate, "bool directLightLoop = true;", 1),
        # A controlled negative, not a reproduction of the old cull producer:
        # discard the late registry slots when a cluster exceeds its list.
        "truncated": source.replace(overflow, overflow.replace("count = span;", "count = min(span, 128u);"), 1),
    }
    original_hashes = {p.name: digest(p) for p in binary_files}
    for mode in ("clustered", "direct", "truncated"):
        target = output / mode
        target.mkdir()
        replaced = {name for name, _ in variants} if mode != "clustered" else set()
        # Copy, rather than link, so later build activity cannot mutate either
        # the input or an already prepared reference set.
        for item in binary_files:
            if item.name not in replaced:
                shutil.copyfile(item, target / item.name)
        if mode != "clustered":
            private_source = target / "mesh-reference.frag"
            private_source.write_text(sources[mode])
            for name, defines in variants:
                subprocess.run([args.glslc, "-O", "--target-env=vulkan1.3",
                    *["-D" + d for d in defines], "-I", str(frozen / "shaders"), "-I", str(frozen / "include"),
                    str(private_source), "-o", str(target / name)], cwd=ROOT, check=True)
        manifest = {"mode": mode, "input_shader_directory": str(original),
                    "source_sha256": hashlib.sha256(source.encode()).hexdigest(),
                    "compiler": compiler, "frozen_source_sha256": frozen_hashes,
                    "original_spirv_sha256": original_hashes,
                    "selected_stage3_sha256": {name: digest(target / name) for name, _ in variants},
                    "scope": "private direct or synthetic first-128-slot truncation control"}
        (target / "light-reference.mode").write_text(mode + "\n")
        (target / "light-reference.manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
        print(f"{mode}: {target} ({len(variants)} stage-3 variants)", flush=True)


if __name__ == "__main__":
    main()

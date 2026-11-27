#!/usr/bin/env python3
"""Actual Room 01 CLI evidence, repeatability and publication failure contract."""
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TOOL = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/mdojo_room_probe"
if not TOOL.is_file():
    print("Build mdojo_room_probe first")
    sys.exit(77)
ASSET = ROOT / "assets/gltf/room01-complete.glb"
source_sha = hashlib.sha256(ASSET.read_bytes()).hexdigest()


def run(output, *options, okay=True):
    command = [str(TOOL), str(ASSET), str(output), *options]
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=30)
    assert (result.returncode == 0) == okay, (command, result.stderr)
    return result


with tempfile.TemporaryDirectory(prefix="room-probe-", dir=ROOT / "build") as temporary:
    directory = Path(temporary)
    first, second = directory / "first.json", directory / "second.json"
    options = ["--placement=room01", "--origin=0,1.6,0", "--material=Mat.002"]
    run(first, *options)
    run(second, *options)
    assert first.read_bytes() == second.read_bytes(), "report must be deterministic including source selectors and digest"
    report = json.loads(first.read_text())
    assert report["schema"] == "mdojoxr.roomSurfaceProbe.v2"
    assert report["asset"]["sha256"] == source_sha
    assert len(report["reportSha256"]) == 64
    assert report["triangleTests"] < report["triangles"] * report["rayCount"] // 10
    assert 0 < len(report["hits"]) <= report["rayCount"]
    assert len(report["hits"]) + report["missedRays"] == report["rayCount"]
    assert {h["kind"] for h in report["hits"]} >= {"wall", "floor", "ceiling"}
    previous = -1
    for hit in report["hits"]:
        assert hit["ray"] > previous
        previous = hit["ray"]
        assert all(math.isfinite(v) for k in ("position", "inwardNormal", "windingNormal", "barycentric") for v in hit[k])
        assert abs(sum(hit["barycentric"]) - 1) < 1e-5
        assert abs(sum(v * v for v in hit["inwardNormal"]) - 1) < 1e-5
        assert abs(math.dist(hit["position"], report["origin"]) - hit["distance"]) < 1e-4
        assert sum((o - p) * n for o, p, n in zip(report["origin"], hit["position"], hit["inwardNormal"])) > 0
        assert report["objects"][hit["object"]]["material"] == hit["material"]
    assert 0 < len(report["anchors"]) <= len(report["attachmentCandidates"]) <= 24
    assert report["mountValidation"]["admitted"] == len(report["anchors"])
    assert report["mountValidation"]["triangleTests"] <= report["mountValidation"]["triangleTestBudget"]
    positions = []
    for candidate in report["attachmentCandidates"]:
        hit = report["hits"][candidate["hit"]]
        assert candidate["status"] in {"admitted", "support-gap", "support-normal-mismatch", "obstructed", "probe-keepout"}
        assert candidate["exportable"] == (candidate["status"] == "admitted")
        if candidate["status"] == "admitted":
            assert candidate["supportSamples"] == 9
        assert hit["kind"] == "wall" and hit["distance"] <= 25
        assert report["objects"][hit["object"]]["materialName"] == "Mat.002"
        assert all(math.dist(hit["position"], p) >= 1.5 - 1e-5 for p in positions)
        positions.append(hit["position"])
    for anchor in report["anchors"]:
        assert anchor["semantic"] == "crystal.mount" and anchor["space"] == "meshLocal"
        assert anchor["expectMatches"] == 1 and anchor["select"]["materialName"] == "Mat.002"
    unchanged = first.read_bytes()
    run(first, "--rays=100", okay=False)  # no guessed interior origin
    run(first, *options, "--rays=0", okay=False)
    run(first, *options, "--max-anchors=129", okay=False)
    run(first, *options, "--origin=nan,0,0", okay=False)
    run(first, *options, "--unknown=1", okay=False)
    run(first, *options, "--clearance-depth=0", okay=False)
    assert first.read_bytes() == unchanged, "invalid input must retain an existing complete report"
    pending = Path(str(first) + ".tmp")
    pending.write_text("other authoring work")
    run(first, *options, okay=False)
    assert pending.read_text() == "other authoring work" and first.read_bytes() == unchanged
    run(ASSET, *options, okay=False)
    assert hashlib.sha256(ASSET.read_bytes()).hexdigest() == source_sha
    empty = directory / "empty.json"
    run(empty, *options, "--max-distance=0.02")
    empty_report = json.loads(empty.read_text())
    assert not empty_report["hits"] and not empty_report["anchors"]
    assert empty_report["missedRays"] == empty_report["rayCount"]
    keepout = directory / "keepout.json"
    run(keepout, *options, "--keepout-radius=100")
    keepout_report = json.loads(keepout.read_text())
    assert not keepout_report["anchors"] and keepout_report["attachmentCandidates"]
    assert all(c["status"] == "probe-keepout" for c in keepout_report["attachmentCandidates"])
    fitted_path = directory / "fitted.json"
    fitted_repeat = directory / "fitted-repeat.json"
    run(fitted_path, *options, "--fit-crystals=mobile-high")
    run(fitted_repeat, *options, "--fit-crystals=mobile-high")
    assert fitted_path.read_bytes() == fitted_repeat.read_bytes()
    fitted = json.loads(fitted_path.read_text())
    fit = fitted["crystalFit"]
    assert fit["profile"] == "mobile-high" and fit["request"] is None
    assert 0 < len(fitted["anchors"]) == fit["anchors"] <= 6
    assert fit["vertexTests"] <= fit["maxVertexTests"] and fit["rounds"] >= 1
    last = [c for c in fit["checks"] if c["round"] == fit["rounds"]]
    assert len(last) == len(fitted["anchors"]) and all(c["status"] == "fits" and c["shards"] == 5 for c in last)
    assert {a["id"] for a in fitted["anchors"]} == {c["id"] for c in last}
    assert {a["id"] for a in fitted["anchors"]} <= {a["id"] for a in report["anchors"]}
    assert len(fit["generatorConfigSha256"]) == 64
    stage = directory / "preview-assets"
    staged = subprocess.run([sys.executable, str(ROOT / "tools/stage_fitted_room_style.py"),
                             str(fitted_path), str(stage)], cwd=ROOT, capture_output=True, text=True, timeout=30)
    assert staged.returncode == 0, staged.stderr
    assignment = json.loads((stage / "styles/room01.style.json").read_text())
    receipt = json.loads((stage / "fitted-room-preview.json").read_text())
    assert assignment["anchors"] == fitted["anchors"]
    assert receipt["generatorConfigSha256"] == fit["generatorConfigSha256"]
    assert receipt["assignmentSha256"] == hashlib.sha256((stage / "styles/room01.style.json").read_bytes()).hexdigest()
    refused = subprocess.run([sys.executable, str(ROOT / "tools/stage_fitted_room_style.py"),
                             str(fitted_path), str(stage)], cwd=ROOT, capture_output=True, timeout=30)
    assert refused.returncode != 0 and json.loads((stage / "styles/room01.style.json").read_text()) == assignment
    run(first, *options, "--fit-crystals=unknown", okay=False)
print("room_surface_probe_report_contract: actual GLB, deterministic output, hit/anchor evidence and publication failures passed")

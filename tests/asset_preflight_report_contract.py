#!/usr/bin/env python3
"""Exercise the CPU preflight report through the actual desktop executable."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_asset_preflight_report import check_report  # noqa: E402
from quest_room03m import recipe_digest_for_uri  # noqa: E402

PANEL_URI = "procedural2a://room03m/panel-study-v1"
PANEL_V2_URI = "procedural2a://room03m/panel-study-v2"
PANEL_RECIPE_SHA256 = "f1521fe323f4e1b7946e7cbe196c3b1e0594286ad519714dd4c923a9bac9e932"


def run_preflight(binary: Path, report: Path, uri: str = PANEL_URI) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [str(binary), "--preflight-assets", f"--room={uri}",
         f"--preflight-report={report}"],
        cwd=ROOT, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
        timeout=80, check=False,
    )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    default_build = Path(os.environ.get("MDOJO_BUILD_DIR", ROOT / "build"))
    parser.add_argument("--binary", type=Path, default=default_build / "mdojoxr")
    args = parser.parse_args()
    binary = args.binary.resolve()
    if not binary.is_file():
        raise RuntimeError(f"preflight executable does not exist: {binary}")

    scratch_root = ROOT / "docu" / "work-tmp"
    scratch_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="preflight-contract-", dir=scratch_root) as tmp:
        scratch = Path(tmp)
        report_path = scratch / "nested" / "panel.json"
        result = run_preflight(binary, report_path)
        if result.returncode != 0:
            if report_path.is_file():
                failed_report = json.loads(report_path.read_text(encoding="utf-8"))
                panel = failed_report.get("procedural2a", {})
                if panel.get("error") in {
                    "Room03m requires MGFX_ENABLE_PROC2A=ON",
                    "digital dojo requires animation module",
                }:
                    print(f"asset preflight report contract skipped: {panel['error']}")
                    return 77
            raise AssertionError(f"valid report returned {result.returncode}:\n{result.stdout}\n{result.stderr}")
        error = check_report(report_path, True, True, True)
        if error:
            raise AssertionError(error)
        report = json.loads(report_path.read_text(encoding="utf-8"))
        panel = report["procedural2a"]
        assert panel["schema"] == "mdojoxr.room03m.preflight.v1"
        assert panel["scope"] == "cpu-only" and panel["nativePublished"] is False
        assert panel["native"] is None
        assert panel["uri"] == PANEL_URI and panel["ok"] is True
        assert panel["recipeSha256"] == PANEL_RECIPE_SHA256
        assert panel["residentCodeFrames"] == 24 and panel["framesPerSecond"] == 12
        for field in ("modulesSha256", "budgetSha256", "layoutSha256", "outputSha256", "animationSha256"):
            assert re.fullmatch(r"[0-9a-f]{64}", panel[field]), field
        assert f"CPU compiled outputSha256={panel['outputSha256']}" in result.stdout

        v2_path = scratch / "nested" / "panel-v2.json"
        v2_result = run_preflight(binary, v2_path, PANEL_V2_URI)
        assert v2_result.returncode == 0, f"v2 report failed:\n{v2_result.stdout}\n{v2_result.stderr}"
        error = check_report(v2_path, True, True, True)
        if error:
            raise AssertionError(error)
        v2 = json.loads(v2_path.read_text(encoding="utf-8"))["procedural2a"]
        assert "readablePanelUvs" not in panel
        assert v2["readablePanelUvs"] is True and v2["uri"] == PANEL_V2_URI
        assert v2["schema"] == panel["schema"] and v2["scope"] == "cpu-only"
        assert v2["nativePublished"] is False and v2["native"] is None and v2["ok"] is True
        assert v2["recipeSha256"] == recipe_digest_for_uri(PANEL_V2_URI)
        assert v2["recipeSha256"] != panel["recipeSha256"] and v2["outputSha256"] != panel["outputSha256"]
        assert v2["textureSha256"] == panel["textureSha256"]
        assert v2["animationSha256"] == panel["animationSha256"]
        assert v2["residentCodeFrames"] == 24 and v2["framesPerSecond"] == 12

        # A directory in place of a file reliably fails even when run as root.
        report_directory = scratch / "report-is-directory"
        report_directory.mkdir()
        failed = run_preflight(binary, report_directory)
        assert failed.returncode != 0, "unwritable report was reported as success"
        assert "FAILED: cannot write report" in failed.stderr, failed.stderr
        assert report_directory.is_dir()

    print("asset preflight panel report contract ok")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except (AssertionError, OSError, RuntimeError, subprocess.TimeoutExpired) as error:
        print(f"asset preflight report contract failed: {error}", file=sys.stderr)
        raise SystemExit(1)

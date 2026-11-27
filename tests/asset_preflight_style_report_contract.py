#!/usr/bin/env python3
"""Read actual command receipts; keep CPU preparation separate from publication."""
from __future__ import annotations

import copy
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_asset_preflight_report import (
    DECORATION_SCHEMA,
    SCHEMA,
    STYLE_SCHEMA,
    check_report,
    check_style_evidence,
)
from compare_asset_provenance import compare, preflight_assets


def main(directory: Path) -> None:
    read = lambda name: json.loads((directory / name).read_text())
    solar = read("default.json")
    winter = read("winter.json")
    rejected = read("rejected-style.json")
    context = read("session-context-default.json")
    for name in ("default.json", "winter.json", "rejected-style.json"):
        assert check_report(directory / name, False, True, True) is None, name
    assert solar["schema"] in (STYLE_SCHEMA, DECORATION_SCHEMA)
    assert winter["stylePreparation"]["theme"] == "winter"
    assert solar["stylePreparation"]["theme"] == "solarpunk"
    assert winter["stylePreparation"]["scope"] == "cpu-only"
    assert winter["stylePreparation"]["deviceCapabilitiesResolved"] is False
    for role in range(2):
        assert solar["assets"][role]["readiness"] == winter["assets"][role]["readiness"]
        assert solar["assets"][role]["sourcePathFingerprint"] == winter["assets"][role]["sourcePathFingerprint"]
        assert rejected["assets"][role]["stylePreparation"]["status"] == "rejected"
        assert rejected["assets"][role]["stylePreparation"]["diagnostic"]
    # A no-op resolution binds the theme inspected without claiming publication.
    a = solar["assets"][1]["stylePreparation"]
    b = winter["assets"][1]["stylePreparation"]
    assert a["themeSha256"] != b["themeSha256"]
    assert a["surfaceResolutionSha256"] != b["surfaceResolutionSha256"]
    assert read("procedural-room.json")["assets"][0]["stylePreparation"] is None
    assert read("missing-room.json")["assets"][0]["stylePreparation"] is None

    legacy = copy.deepcopy(solar)
    legacy["schema"] = SCHEMA
    del legacy["stylePreparation"]
    for asset in legacy["assets"]:
        del asset["stylePreparation"]
    assert preflight_assets(legacy) is not None
    assert compare(legacy, context)["consistent"]
    assert compare(solar, context)["consistent"]

    def rejected_mutation(document: dict) -> None:
        assert check_style_evidence(document) is not None
        assert preflight_assets(document) is None

    # Themes off preserves authored assets and performs no enrichment IO.
    off = copy.deepcopy(solar)
    off["stylePreparation"].update(theme="off", themePath="")
    for asset in off["assets"]:
        asset["stylePreparation"] = None
    if "decorationPreparation" in off:
        off["decorationPreparation"].update(
            status="empty",
            sceneSealed=False,
            themeAvailable=False,
            themePath="",
            themeId="",
            themeVersion=0,
            themeSha256="",
            request=None,
            geometry=None,
            stylePreparation=None,
        )
    assert check_style_evidence(off) is None
    assert preflight_assets(off) is not None
    bad = copy.deepcopy(off)
    bad["stylePreparation"]["themePath"] = "unexpected-theme.json"
    rejected_mutation(bad)
    bad = copy.deepcopy(off)
    bad["assets"][1]["stylePreparation"] = a
    rejected_mutation(bad)

    for field, value in (("scope", "gpu-published"), ("deviceCapabilitiesResolved", True),
                         ("theme", []), ("surfaceTarget", {}), ("themePath", "")):
        bad = copy.deepcopy(solar)
        bad["stylePreparation"][field] = value
        rejected_mutation(bad)
    for field, value in (("status", []), ("themeSha256", "not-a-digest"),
                         ("selectedSurfaces", True), ("surfaceTarget", "mobile"),
                         ("themeVersion", 0)):
        bad = copy.deepcopy(solar)
        bad["assets"][1]["stylePreparation"][field] = value
        rejected_mutation(bad)
    bad = copy.deepcopy(solar)
    del bad["assets"][1]["stylePreparation"]
    rejected_mutation(bad)
    bad = copy.deepcopy(read("procedural-room.json"))
    bad["assets"][0]["stylePreparation"] = a
    rejected_mutation(bad)
    bad = copy.deepcopy(solar)
    bad["assets"][1]["stylePreparation"]["uvReadySelectedSurfaces"] = a["selectedSurfaces"] + 1
    rejected_mutation(bad)
    bad = copy.deepcopy(solar)
    bad["assets"][1]["stylePreparation"]["implicitResolution"]["unlitSurfaces"] = bad["assets"][1]["objects"] + 1
    rejected_mutation(bad)
    print("CPU style preflight receipt contract ok")


if __name__ == "__main__":
    main(Path(sys.argv[1]))

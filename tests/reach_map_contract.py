#!/usr/bin/env python3
"""Recorder-bound reach exports: semantic identity and complete-input admission."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import reach_map
import report_session
from mdojo_session import CHUNK_FOOTER_SIZE, CHUNK_HEADER_SIZE, HEADER_SIZE, read_session
from compare_reach_practice_contract import recording


class ReachMapContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/contract-reach-map"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.path = Path(self.temp.name) / "observed.mdojoxr"
        self.raw = recording()
        self.path.write_bytes(self.raw)

    def tearDown(self):
        self.temp.cleanup()

    def invoke(self, *options):
        stdout, stderr = io.StringIO(), io.StringIO()
        with redirect_stdout(stdout), redirect_stderr(stderr):
            status = reach_map.main([str(self.path), *map(str, options)])
        return status, stdout.getvalue(), stderr.getvalue()

    def test_exported_metadata_matches_runtime_authority(self):
        status, output, error = self.invoke("--json")
        self.assertEqual(status, 0, error)
        derivation = json.loads(output)["derivation"]
        header = (ROOT / "src/movement/MovementDerivationProvenance.h").read_text()
        declarations = {
            "movementRevision": "kMovementDerivationRevision",
            "movementRevisionName": "kMovementDerivationRevisionName",
            "observationClock": "kMovementObservationClockName",
            "bodyFrame": "kMovementBodyFrameName",
            "reachModel": "kReachDerivationModelName",
            "reachAmplitudeModel": "kReachAmplitudeModelName",
            "bodyCalibrationProtocol": "kBodyCalibrationProtocolName",
        }
        for field, symbol in declarations.items():
            with self.subTest(field=field):
                value = re.search(r"\b" + re.escape(symbol) +
                                  r'\s*=\s*(\d+|"[^"]*")\s*;', header)
                self.assertIsNotNone(value, f"missing runtime declaration: {symbol}")
                self.assertEqual(derivation[field], json.loads(value.group(1)))

    def test_exported_identity_is_recognized_by_session_review(self):
        status, output, error = self.invoke("--json")
        self.assertEqual(status, 0, error)
        derivation = json.loads(output)["derivation"]
        identity = report_session.movement_derivation({"derivation": {
            "revision": derivation["movementRevision"],
            "revisionName": derivation["movementRevisionName"],
        }})
        self.assertEqual(identity["status"], "current")

    def test_complete_recording_cli_keeps_map_and_svg_read_only(self):
        svg = self.path.with_suffix(".svg")
        done = subprocess.run([sys.executable, str(ROOT / "tools/reach_map.py"),
                               str(self.path), "--json", "--svg", str(svg)],
                              capture_output=True, text=True, check=False)
        self.assertEqual(done.returncode, 0, done.stderr)
        result = json.loads(done.stdout)
        self.assertEqual(result["schema"], "mdojoxr.reachMap.v2")
        self.assertEqual(result["framesUsed"], 420)
        self.assertAlmostEqual(result["hands"]["right"]["trackedSeconds"], 21)
        self.assertAlmostEqual(result["hands"]["right"]["coverage"], 1 / 20)
        self.assertTrue(result["leadHandEvidenceSufficient"])
        self.assertEqual(len([node for node in ET.parse(svg).iter()
                              if node.tag.endswith("path")]), 64)
        self.assertEqual(self.path.read_bytes(), self.raw)
        self.assertEqual(set(self.path.parent.iterdir()), {self.path, svg})

    def test_empty_complete_recording_is_not_a_movement_verdict(self):
        self.path.write_bytes(self.raw[:HEADER_SIZE])
        status, output, error = self.invoke("--json")
        self.assertEqual(status, 0, error)
        result = json.loads(output)
        self.assertEqual(result["framesUsed"], 0)
        self.assertFalse(result["leadHandEvidenceSufficient"])
        self.assertIsNone(result["leadHandFocusHint"])

    def test_incomplete_tails_are_rejected_before_derivation_or_export(self):
        chunk = self.raw[HEADER_SIZE:]
        tails = {
            "header": b"tail",
            "payload": chunk[:CHUNK_HEADER_SIZE + 1],
            "footer": chunk[:-CHUNK_FOOTER_SIZE + 1],
        }
        svg = self.path.with_suffix(".svg")
        for tail_kind, tail in tails.items():
            for json_mode in (False, True):
                for existing_svg in (False, True):
                    with self.subTest(tail=tail_kind, json=json_mode, existing=existing_svg):
                        damaged = self.raw + tail
                        self.path.write_bytes(damaged)
                        # The underlying reader still exposes the complete prefix.
                        partial = read_session(self.path)
                        self.assertTrue(partial.dropped_tail)
                        self.assertEqual(len(partial.frames), 421)
                        svg.unlink(missing_ok=True)
                        if existing_svg:
                            svg.write_text("preserve previous export")
                        options = ["--svg", svg] + (["--json"] if json_mode else [])
                        with patch.object(reach_map, "build_reach_map",
                                          wraps=reach_map.build_reach_map) as build:
                            status, output, error = self.invoke(*options)
                        build.assert_not_called()
                        self.assertEqual(status, 1)
                        self.assertEqual(output, "")
                        self.assertIn("incomplete tail", error)
                        self.assertEqual(self.path.read_bytes(), damaged)
                        if existing_svg:
                            self.assertEqual(svg.read_text(), "preserve previous export")
                        else:
                            self.assertFalse(svg.exists())

    def test_crc_corruption_still_fails_without_export(self):
        damaged = bytearray(self.raw)
        damaged[HEADER_SIZE + CHUNK_HEADER_SIZE + 32] ^= 1
        self.path.write_bytes(damaged)
        svg = self.path.with_suffix(".svg")
        status, output, error = self.invoke("--json", "--svg", svg)
        self.assertEqual(status, 1)
        self.assertEqual(output, "")
        self.assertIn("CRC/footer validation failed", error)
        self.assertFalse(svg.exists())
        self.assertEqual(self.path.read_bytes(), damaged)

    def test_svg_output_cannot_alias_the_recording(self):
        alias = self.path.parent / "alias.svg"
        for kind in ("same-path", "relative-path", "symlink", "hardlink"):
            with self.subTest(alias=kind):
                alias.unlink(missing_ok=True)
                self.path.write_bytes(self.raw)
                output = self.path
                if kind == "relative-path":
                    output = Path(os.path.relpath(self.path))
                elif kind == "symlink":
                    alias.symlink_to(self.path)
                    output = alias
                elif kind == "hardlink":
                    alias.hardlink_to(self.path)
                    output = alias
                with patch.object(reach_map, "build_reach_map",
                                  wraps=reach_map.build_reach_map) as build:
                    status, stdout, stderr = self.invoke("--json", "--svg", output)
                build.assert_not_called()
                self.assertEqual(status, 1)
                self.assertEqual(stdout, "")
                self.assertIn("SVG output aliases the recording", stderr)
                self.assertEqual(self.path.read_bytes(), self.raw)
                if kind in ("symlink", "hardlink"):
                    self.assertEqual(alias.read_bytes(), self.raw)


if __name__ == "__main__":
    unittest.main()

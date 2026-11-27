#!/usr/bin/env python3
"""Parse real runtime JSON and compare its amplitude with the offline fold."""
from pathlib import Path
import json
import math
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from mdojo_session import Frame, SOURCE_LIVE_XR
import reach_map


def invalid_constant(value):
    raise ValueError(f"non-finite JSON constant: {value}")


class ReachAmplitudeParity(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        completed = subprocess.run([str(EMITTER), "--json"], capture_output=True,
                                   text=True, check=True, timeout=30)
        cls.cases = json.loads(completed.stdout, parse_constant=invalid_constant)
        if len(cls.cases) != 6:
            raise AssertionError("missing runtime numeric cases")

    def test_radius_and_ratio_agree_with_existing_offline_fold(self):
        for case in self.cases:
            with self.subTest(case=case["name"]):
                frames = [Frame(
                    index=i, time=i * .05, predicted_display_time_ns=0,
                    source_kind=SOURCE_LIVE_XR, head_tracked=True,
                    left_tracked=False, right_tracked=True,
                    head=tuple(case["head"]), left=(0., 0., 0.), right=tuple(case["right"]),
                    left_trigger=0., right_trigger=0., reach_reference_m=case["reference"],
                    body_calibration_source=1, body_calibration_flags=1,
                    body_calibration_protocol_revision=1) for i in range(2)]
                offline = reach_map.build_reach_map_from_frames(frames)
                summary = case["summary"]
                for field, expected in (
                        ("reachMaxRadiusM", offline.lead_max_radius_m),
                        ("reachMaxReferenceRatio", offline.lead_max_reference_ratio)):
                    self.assertTrue(math.isfinite(summary[field]), field)
                    self.assertGreater(summary[field], 0., field)
                    self.assertTrue(math.isclose(summary[field], expected, rel_tol=1e-12),
                                    (field, summary[field], expected))
                self.assertTrue(math.isclose(summary["reachCalibratedTrackedSeconds"],
                                             offline.calibrated_tracked_seconds, abs_tol=1e-9))
                self.assertEqual(summary["derivation"]["reachAmplitudeModel"],
                                 reach_map.REACH_AMPLITUDE_MODEL)

    def test_reference_range_survives_json_without_rounding_to_zero(self):
        for case in self.cases:
            with self.subTest(case=case["name"]):
                for key in ("reachReferenceMinM", "reachReferenceMaxM"):
                    self.assertEqual(case["summary"][key], case["reference"])

    def test_ordinary_measurement_remains_unclamped_and_unassessed(self):
        ordinary = next(case["summary"] for case in self.cases if case["name"] == "ordinary")
        self.assertGreater(ordinary["reachMaxReferenceRatio"], 1.)
        self.assertFalse(ordinary["reachAmplitudeEvidenceSufficient"])


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise SystemExit("usage: reach_amplitude_contract.py PATH_TO_CPP_CONTRACT")
    EMITTER = Path(sys.argv.pop()).resolve()
    unittest.main()

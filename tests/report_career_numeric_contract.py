#!/usr/bin/env python3
"""Career numeric rejection preserves independent recording/session review."""
from contextlib import redirect_stderr
from copy import deepcopy
import io
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import report_session as review
from report_cli_provenance_contract import recording


UNIT_FIELDS = (
    "bestReachCoverage01", "bestHandSymmetry01", "bestFlowSmoothness01",
    "focusIntensity01",
)
FIELDS = ("totalPlaySeconds", *UNIT_FIELDS)
INVALID = (
    ("positive-overflow", 2**4096), ("negative-overflow", -(2**4096)),
    ("nan", math.nan), ("positive-infinity", math.inf),
    ("negative-infinity", -math.inf), ("true", True), ("false", False),
    ("string", "0.5"), ("null", None), ("array", []), ("object", {}),
)


def career():
    return {
        "schema": "mdojoxr.career.v1", "sessionsPlayed": 3,
        "totalPlaySeconds": 42.5, **dict.fromkeys(UNIT_FIELDS, .5),
        "achievementsEverMask": 1 << 7,  # Guardian; session owns First Blood.
        "lastFocus": 1, "focusEstablished": 1,
    }


class ReportCareerNumericContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build" / "contract-report-career-numeric"
        parent.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temporary.cleanup)
        self.path = Path(self.temporary.name) / "session.mdojoxr"
        self.path.write_bytes(recording())
        self.career_path = self.path.parent / "career.json"
        self.combat = {
            "schema": "mdojoxr.combatSummary.v1", "recordingSessionId": 7001,
            "frames": 2, "mode": "basic", "deflections": 0,
            "offHandBlocks": 0, "bestCombo": 0,
        }
        self.achievements = {
            "schema": "mdojoxr.achievements.v1", "recordingSessionId": 7001,
            "count": 1, "unlocked": [{"id": "FIRST_BLOOD",
                                      "label": "First Blood: landed your first deflection"}],
        }
        for lane, value in (("combat", self.combat), ("achievements", self.achievements)):
            Path(str(self.path) + f".{lane}.json").write_text(json.dumps(value))
        self.report = review.read_report(self.path)

    def project(self, profile):
        return review.report_dict(self.path, self.report, combat=self.combat,
                                  achievements=self.achievements, career=profile)

    def assert_rejected_profile(self, result):
        self.assertIsNone(result["career"])
        self.assertEqual(result["session"]["recordingSessionId"], 7001)
        self.assertEqual(result["session"]["frames"], 2)
        self.assertEqual(result["sidecarTrust"]["achievements"], "accepted")
        self.assertEqual(result["achievements"], self.achievements)
        # Rejected career's Guardian bit cannot suppress this invitation;
        # independently admitted First Blood still suppresses its own prompt.
        self.assertEqual(result["achievementTargets"], [
            "next achievement target: stop 3 bolts with the raised off-hand guard (Guardian)"])

    def test_each_invalid_field_rejects_directly_without_mutation(self):
        baseline = self.project(None)
        for field in FIELDS:
            for label, value in INVALID:
                with self.subTest(field=field, value=label):
                    profile = career()
                    profile[field] = value
                    before = json.dumps(profile, sort_keys=True)
                    self.assertFalse(review.valid_career(profile))
                    result = self.project(profile)
                    self.assert_rejected_profile(result)
                    self.assertEqual(result, baseline)
                    self.assertEqual(json.dumps(profile, sort_keys=True), before)

    def test_each_invalid_field_rejects_file_loading_without_writes(self):
        for field in FIELDS:
            for label, value in INVALID:
                with self.subTest(field=field, value=label):
                    profile = career()
                    profile[field] = value
                    self.career_path.write_text(json.dumps(profile))
                    before = self.career_path.read_bytes()
                    errors = io.StringIO()
                    with redirect_stderr(errors):
                        self.assertIsNone(review.load_career(self.career_path))
                    self.assertIn("invalid career profile", errors.getvalue())
                    self.assertEqual(self.career_path.read_bytes(), before)

    def test_bounds_preserve_values_and_reject_outside_ranges(self):
        for field in FIELDS:
            values = (0, 1, .25, sys.float_info.max, 2**1023) if field == "totalPlaySeconds" \
                else (0, 1, .25)
            for value in values:
                with self.subTest(field=field, accepted=value):
                    profile = career()
                    profile[field] = value
                    before = deepcopy(profile)
                    self.assertTrue(review.valid_career(profile))
                    self.assertEqual(self.project(profile)["career"], before)
                    self.career_path.write_text(json.dumps(profile))
                    loaded = review.load_career(self.career_path)
                    self.assertEqual(loaded, before)
                    self.assertIs(type(loaded[field]), type(value))
                    self.assertIs(type(profile[field]), type(value))
                    self.assertEqual(profile, before)
            for value in ((-.01,) if field == "totalPlaySeconds" else (-.01, 1.01)):
                with self.subTest(field=field, rejected=value):
                    profile = career()
                    profile[field] = value
                    self.assertFalse(review.valid_career(profile))

    def test_legacy_omissions_and_future_fields_remain_opaque(self):
        for profile in (
            {"schema": "mdojoxr.career.v1"},
            {"schema": "mdojoxr.career.v1", "sessionsPlayed": 2,
             "futureExtension": {"number": 2**4096, "data": [None, True]}},
        ):
            with self.subTest(profile=profile):
                before = deepcopy(profile)
                self.assertTrue(review.valid_career(profile))
                self.assertEqual(self.project(profile)["career"], before)
                self.career_path.write_text(json.dumps(profile))
                self.assertEqual(review.load_career(self.career_path), before)
                self.assertEqual(profile, before)

    def invoke(self, *options):
        before = {path.name: path.read_bytes() for path in self.path.parent.iterdir()}
        process = subprocess.run(
            [sys.executable, str(ROOT / "tools/report_session.py"), str(self.path), *options],
            cwd=ROOT, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
            capture_output=True, text=True, timeout=20)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertNotIn("Traceback", process.stderr)
        self.assertEqual({path.name: path.read_bytes() for path in self.path.parent.iterdir()}, before)
        return process

    def test_real_cli_withdraws_invalid_profile_but_preserves_session(self):
        cases = [(field, 2**4096) for field in FIELDS]
        cases += [("totalPlaySeconds", math.nan), ("focusIntensity01", True)]
        for field, value in cases:
            with self.subTest(field=field, value_type=type(value).__name__):
                profile = career()
                profile[field] = value
                self.career_path.write_text(json.dumps(profile))
                # Exercise both inferred and explicit career paths/formatters.
                result = self.invoke("--json")
                self.assertIn("invalid career profile", result.stderr)
                self.assert_rejected_profile(json.loads(result.stdout))
                result = self.invoke("--career", str(self.career_path))
                self.assertIn("invalid career profile", result.stderr)
                self.assertIn("frames=2", result.stdout)
                self.assertIn("career: no profile found", result.stdout)
                self.assertIn("First Blood", result.stdout)
                self.assertIn("(Guardian)", result.stdout)
                self.assertNotIn("(Combo Master)", result.stdout)
                self.assertNotIn("confirmedFocus:", result.stdout)

    def test_real_cli_keeps_valid_profile_and_independent_achievements(self):
        profile = career()
        self.career_path.write_text(json.dumps(profile))
        result = self.invoke("--json", "--career", str(self.career_path))
        self.assertEqual(result.stderr, "")
        actual = json.loads(result.stdout)
        self.assertEqual(actual, self.project(profile))
        self.assertEqual(actual["achievements"], self.achievements)
        self.assertEqual(actual["achievementTargets"], [
            "next achievement target: chain 5 clean actions without a hit (Combo Master)"])
        result = self.invoke()
        self.assertEqual(result.stderr, "")
        self.assertIn("totalPlaySeconds=42.5", result.stdout)
        self.assertIn("confirmedFocus: reach coverage", result.stdout)
        self.assertIn("First Blood", result.stdout)
        self.assertIn("(Combo Master)", result.stdout)


if __name__ == "__main__":
    unittest.main()

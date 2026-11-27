#!/usr/bin/env python3
"""Unrepresentable context numbers reject without losing valid raw review."""
from copy import deepcopy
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
from operational_failure_context_contract import context as current_context
from report_cli_provenance_contract import recording


FIELDS = (
    "sourceElapsedSeconds", "rulesElapsedSeconds", "skippedSourceSeconds",
    "guidedReachCalibrationLastReferenceM", "liveReachReferenceStartupM",
    "liveReachReferenceFinalM", "meleeBodyRadiusM", "meleeHeadReachRadiusM",
)


class ReportNumericContextContract(unittest.TestCase):
    def test_invalid_numeric_fields_reject_without_throwing(self):
        for field in FIELDS:
            for value in (2**4096, -(2**4096), math.nan, math.inf, -math.inf,
                          True, "1.0", None, []):
                with self.subTest(field=field, value_type=type(value).__name__):
                    context = current_context()
                    context[field] = value
                    self.assertFalse(review.valid_session_context(context))

    def test_timing_and_tuning_helpers_preserve_finite_controls(self):
        for helper in (review.session_context_seconds, review.session_context_unit_interval):
            for value in (2**4096, -(2**4096), math.nan, math.inf, True, "0", None):
                with self.subTest(helper=helper.__name__, value_type=type(value).__name__):
                    self.assertIsNone(helper({"value": value}, "value"))
            for value in (0, 1, .25):
                self.assertEqual(helper({"value": value}, "value"), float(value))
        self.assertIsNone(review.session_context_seconds({"value": -.1}, "value"))
        self.assertIsNone(review.session_context_unit_interval({"value": 1.01}, "value"))
        # Do not invent a smaller admissible range or clamp valid doubles.
        largest = sys.float_info.max
        self.assertEqual(review.session_context_seconds({"value": largest}, "value"), largest)
        context = current_context()
        context.update(sourceElapsedSeconds=1, rulesElapsedSeconds=1, skippedSourceSeconds=0,
                       guidedReachCalibrationLastReferenceM=0, liveReachReferenceStartupM=0,
                       liveReachReferenceFinalM=0)
        self.assertTrue(review.valid_session_context(context))

    def test_invalid_context_cannot_publish_a_checkpoint_or_lifecycle_claim(self):
        report = review.Report(session_id=7001, frames=2, first_time=0., last_time=.02)
        for field in FIELDS:
            with self.subTest(field=field):
                context = current_context()
                context.update(recordingSessionId=7001, recordedTrackingFrames=2, completedSessionSteps=1,
                               terminationReason="host-failure")
                context[field] = 2**4096
                before = deepcopy(context)
                result = review.report_dict(Path("session.mdojoxr"), report, context=context)
                self.assertIsNone(result["runContext"])
                self.assertIsNone(result["interruptionCheckpoint"])
                self.assertEqual(result["sidecarTrust"]["runContext"], "invalid-context")
                self.assertEqual(result["sessionFinalization"]["status"], "unknown")
                self.assertEqual(context, before)

    def test_real_cli_retains_raw_json_and_text_after_numeric_rejection(self):
        parent = ROOT / "build" / "contract-report-numeric-context"
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as directory:
            path = Path(directory) / "session.mdojoxr"
            path.write_bytes(recording())
            sidecar = Path(str(path) + ".context.json")
            for field in FIELDS:
                context = current_context()
                context.update(recordingSessionId=7001, recordedTrackingFrames=2, completedSessionSteps=2)
                context[field] = 2**4096
                sidecar.write_text(json.dumps(context))
                before = {p: p.read_bytes() for p in path.parent.iterdir()}
                flags = ("--json",) if field != FIELDS[-1] else ()
                process = subprocess.run(
                    [sys.executable, str(ROOT / "tools/report_session.py"), str(path), *flags],
                    cwd=ROOT, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
                    text=True, capture_output=True, timeout=20)
                self.assertEqual(process.returncode, 0, process.stderr)
                self.assertNotIn("Traceback", process.stderr)
                self.assertIn("invalid session run context", process.stderr)
                if flags:
                    result = json.loads(process.stdout)
                    self.assertEqual(result["session"]["frames"], 2)
                    self.assertEqual(result["session"]["recordingSessionId"], 7001)
                    self.assertIsNone(result["runContext"])
                    self.assertIsNone(result["interruptionCheckpoint"])
                else:
                    self.assertIn("frames=2", process.stdout)
                self.assertEqual({p: p.read_bytes() for p in path.parent.iterdir()}, before)


if __name__ == "__main__":
    unittest.main()

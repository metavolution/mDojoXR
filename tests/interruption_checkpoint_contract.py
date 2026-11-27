#!/usr/bin/env python3
"""Interrupted progress stays separate from full-session result authority."""
from copy import deepcopy
from contextlib import redirect_stdout
import io
import json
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


def inputs(mode="basic", completed=1):
    context = current_context()
    context.update(recordingSessionId=7001, selectedMode=mode,
                   objective="score" if mode == "basic" else "cycles", objectiveGoal=1,
                   recordedTrackingFrames=2, completedSessionSteps=completed,
                   terminationReason="host-failure", sourceElapsedSeconds=0.)
    context["firstOperationalFailure"].update(stage="session-execution", message="interrupted")
    combat = {"schema": "mdojoxr.combatSummary.v1", "recordingSessionId": 7001,
              "mode": mode, "frames": completed, "durationSeconds": 0.,
              "score": 42, "deflections": 3}
    if mode == "wellness":
        combat.update(stagesCleared=1, holdsCompleted=4)
    report = review.Report(session_id=7001, frames=2, first_time=0., last_time=.02)
    return report, context, combat


class InterruptionCheckpointContract(unittest.TestCase):
    def test_basic_and_flow_checkpoints_do_not_admit_a_full_result(self):
        for mode in ("basic", "wellness"):
            with self.subTest(mode=mode):
                report, context, combat = inputs(mode)
                before = deepcopy((context, combat))
                result = review.report_dict(Path("session.mdojoxr"), report,
                                            combat=combat, context=context)
                checkpoint = result["interruptionCheckpoint"]
                self.assertEqual(checkpoint["completedSteps"], 1)
                self.assertEqual(checkpoint["rawFramesBeyondCompletedSteps"], 1)
                self.assertEqual(checkpoint["recordingSessionId"], 7001)
                self.assertEqual(checkpoint["snapshot"]["score"], 42)
                self.assertFalse(checkpoint["completionConfirmed"])
                if mode == "wellness":
                    self.assertEqual(checkpoint["snapshot"]["holdsCompleted"], 4)
                    self.assertEqual(checkpoint["snapshot"]["stagesCleared"], 1)
                self.assertIsNone(result["combat"])
                self.assertEqual(result["sidecarTrust"]["combat"], "frame-count-mismatch")
                self.assertEqual(result["combatPrompts"], [])
                self.assertIsNone(result["objectiveOutcome"])
                self.assertEqual(result["sessionFinalization"]["status"], "incomplete")
                self.assertNotEqual(result["artifactSetStatus"], "committed")
                self.assertEqual((context, combat), before)
                checkpoint["snapshot"]["score"] = 999
                self.assertEqual(combat["score"], 42)

    def test_zero_step_baseline_is_explicit_not_a_completed_drill(self):
        report, context, combat = inputs(completed=0)
        checkpoint = review.interruption_checkpoint(report, context, combat)
        self.assertEqual(checkpoint["completedSteps"], 0)
        self.assertEqual(checkpoint["rawFramesBeyondCompletedSteps"], 2)
        self.assertFalse(checkpoint["completionConfirmed"])
        combat["durationSeconds"] = .001
        self.assertIsNone(review.interruption_checkpoint(report, context, combat))

    def test_clean_unbound_stale_and_reinterpreted_contexts_do_not_authorize_checkpoints(self):
        mutations = (
            {"terminationReason": "frame-limit"}, {"recordingSessionId": 7002},
            {"recordedTrackingFrames": 1}, {"completedSessionSteps": 2},
            {"completedSessionSteps": 3}, {"completedSessionSteps": True},
            {"recordingState": "failed"}, {"trackingSourceTransitions": 1,
                "trackingSourceMixed": True, "careerSourceEligibility": "mixed-source"},
            {"interpretationKind": "current-runtime-reinterpretation"},
        )
        for mutation in mutations:
            with self.subTest(mutation=mutation):
                report, context, combat = inputs()
                context.update(mutation)
                self.assertIsNone(review.interruption_checkpoint(report, context, combat))
        report, context, combat = inputs()
        del context["recordingSessionId"]
        self.assertIsNone(review.interruption_checkpoint(report, context, combat))
        report.dropped_tail = True
        self.assertIsNone(review.interruption_checkpoint(report, inputs()[1], combat))

    def test_invalid_or_mismatched_summary_never_leaks_progress(self):
        mutations = (
            {"recordingSessionId": 7002}, {"frames": 0}, {"frames": True},
            {"schema": "foreign"}, {"schema": []}, {"mode": "wellness"},
            {"score": -1}, {"score": True}, {"deflections": 2**32},
            {"holdsCompleted": "4"}, {"durationSeconds": float("nan")},
            {"durationSeconds": -1}, {"durationSeconds": 1},
            {"durationSeconds": 2**4096},
        )
        for mutation in mutations:
            with self.subTest(mutation=mutation):
                report, context, combat = inputs()
                combat.update(mutation)
                self.assertIsNone(review.interruption_checkpoint(report, context, combat))
        for missing in ("recordingSessionId", "durationSeconds", "score", "deflections"):
            report, context, combat = inputs()
            del combat[missing]
            self.assertIsNone(review.interruption_checkpoint(report, context, combat))

    def test_optional_flow_facts_are_not_invented_or_shown_for_basic(self):
        report, context, combat = inputs()
        combat.update(holdsCompleted=0, stagesCleared=0)
        output = io.StringIO()
        with redirect_stdout(output):
            review.print_interruption_checkpoint(review.interruption_checkpoint(report, context, combat))
        self.assertNotIn("Flow progress", output.getvalue())
        report, context, combat = inputs("wellness")
        del combat["holdsCompleted"]
        output = io.StringIO()
        with redirect_stdout(output):
            review.print_interruption_checkpoint(review.interruption_checkpoint(report, context, combat))
        self.assertIn("retained Flow progress: cycles=1", output.getvalue())
        self.assertNotIn("holds=", output.getvalue())

    def test_real_cli_projects_json_and_text_without_touching_evidence(self):
        parent = ROOT / "build" / "contract-interruption-checkpoint"
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as directory:
            path = Path(directory) / "session.mdojoxr"
            path.write_bytes(recording())
            _, context, combat = inputs("wellness")
            for lane, value in (("context", context), ("combat", combat)):
                Path(str(path) + f".{lane}.json").write_text(json.dumps(value))
            before = {p: p.read_bytes() for p in path.parent.iterdir()}
            for flags in (("--json",), ()):
                process = subprocess.run(
                    [sys.executable, str(ROOT / "tools/report_session.py"), str(path), *flags],
                    cwd=ROOT, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
                    text=True, capture_output=True, timeout=20)
                self.assertEqual(process.returncode, 0, process.stderr)
                if flags:
                    result = json.loads(process.stdout)
                    self.assertEqual(result["interruptionCheckpoint"]["snapshot"]["holdsCompleted"], 4)
                    self.assertEqual(result["sidecarTrust"]["combat"], "frame-count-mismatch")
                else:
                    self.assertIn("interruption checkpoint: 1 completed step / 2 raw captures", process.stdout)
                    self.assertIn("retained Flow progress: holds=4 cycles=1", process.stdout)
                    self.assertIn("completion and progression are unconfirmed", process.stdout)
                self.assertEqual({p: p.read_bytes() for p in path.parent.iterdir()}, before)


if __name__ == "__main__":
    unittest.main()

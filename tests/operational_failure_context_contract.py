#!/usr/bin/env python3
"""Bounded context failure validation, historical compatibility and writer join."""
import copy
import contextlib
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
from operational_failure_review import valid_operational_failure, diagnostic_text
from report_session import (valid_session_context, valid_outcome_manifest, session_finalization,
                            SESSION_OUTCOME_ARTIFACTS, print_session_context)
from check_report_objective_outcome import valid_context
from combat_policy_review import valid_attack_exposure_policy
from basic_exercise_review import valid_initial_policy
from mdojo_reinterpretation import _artifact_schema_matches, inspect_bundle


def context():
    result = valid_context(mode="wellness", objective="cycles", goal=3)
    result.update(schema="mdojoxr.sessionRunContext.v28", gameplayDerivationRevision=14,
                  gameplayDerivationRevisionName="mdojoxr.gameplayDerivation.v14",
                  combatAttackExposure="block-exposure-v5", basicTrainingPolicy="basic-exercise-v2",
                  basicResearchPolicy="disabled",
                  firstOperationalFailure={"stage": "none", "resultKind": "none", "result": 0,
                                           "nativeStage": 0, "message": "", "detail": "",
                                           "textTruncated": False, "textEncoding": "latin1-bytes"})
    return result


class FailureContextContract(unittest.TestCase):
    def test_capture_diagnostics_survive_independent_review(self):
        # A rendering failure must remain reviewable without rewriting the
        # completed session or inventing a published image. Unknown values
        # still fail the closed vocabulary boundary.
        current = context()
        expected = session_finalization(current)
        for detail in ('allocation-failed', 'unsubmitted-capture',
                       'missing-render-time', 'invalid-recorded-view-inputs'):
            with self.subTest(detail=detail):
                failed = copy.deepcopy(current)
                failed.update(screenshotEvidenceStatus='readback-failed', screenshotEvidenceDetail=detail)
                self.assertTrue(valid_session_context(failed))
                self.assertEqual(session_finalization(failed), expected)
                display = io.StringIO()
                with contextlib.redirect_stdout(display):
                    print_session_context(failed)
                self.assertIn(f'readback-failed ({detail})', display.getvalue())
                failed['screenshotEvidenceDetail'] = detail + '-invented'
                self.assertFalse(valid_session_context(failed))

    def test_wall_time_limit_is_a_clean_explicit_termination(self):
        current = context()
        current['terminationReason'] = 'wall-time-limit'
        self.assertTrue(valid_session_context(current))
        self.assertEqual(session_finalization(current),
                         {'status': 'finalized', 'reason': 'wall-time-limit'})

    def test_new_context_and_historical_absence(self):
        current = context()
        self.assertTrue(valid_session_context(current))
        historical = copy.deepcopy(current)
        historical["schema"] = "mdojoxr.sessionRunContext.v27"
        del historical["firstOperationalFailure"]
        self.assertTrue(valid_session_context(historical))
        del current["firstOperationalFailure"]
        self.assertFalse(valid_session_context(current))

    def test_malformed_failure_is_rejected(self):
        for field, value in (("stage", "invented"), ("resultKind", []), ("result", True),
                             ("result", 2**31), ("nativeStage", -1), ("textTruncated", 1),
                             ("message", "x" * 256), ("detail", "\0"),
                             ("message", "\u0100"), ("textEncoding", "utf8")):
            invalid = context()
            invalid["firstOperationalFailure"][field] = value
            self.assertFalse(valid_operational_failure(invalid), (field, value))
        for value in (None, {}, [], {**context()["firstOperationalFailure"], "extra": 1}):
            invalid = context(); invalid["firstOperationalFailure"] = value
            self.assertFalse(valid_session_context(invalid))

    def test_cleanup_evidence_does_not_reclassify_session(self):
        current = context()
        before = session_finalization(current)
        current["firstOperationalFailure"].update(stage="presentation-retirement", resultKind="vulkan",
                                                result=-4, message="cleanup failed")
        self.assertTrue(valid_session_context(current))
        self.assertEqual(session_finalization(current), before)
        current["firstOperationalFailure"]["nativeStage"] = 1
        self.assertFalse(valid_operational_failure(current))

    def test_current_and_historical_commit_pairs(self):
        manifest = {"schema": "mdojoxr.sessionOutcome.v24", "recordingSessionId": 7001,
                    "frames": 24, "artifacts": dict(SESSION_OUTCOME_ARTIFACTS)}
        self.assertTrue(valid_outcome_manifest(manifest))
        manifest["schema"] = "mdojoxr.sessionOutcome.v23"
        self.assertFalse(valid_outcome_manifest(manifest))
        manifest["artifacts"]["context"] = "mdojoxr.sessionRunContext.v27"
        self.assertTrue(valid_outcome_manifest(manifest))

    def test_policy_and_bundle_schema_compatibility(self):
        for schema in ("mdojoxr.sessionRunContext.v27", "mdojoxr.sessionRunContext.v28"):
            current = context(); current["schema"] = schema
            self.assertTrue(valid_attack_exposure_policy(current))
            self.assertTrue(valid_initial_policy(current))
            self.assertTrue(_artifact_schema_matches("context", schema, "mdojoxr.sessionRunContext.v28"))
        self.assertEqual(diagnostic_text("caf\xc3\xa9\xc3"), "café\ufffd")

    @unittest.skipUnless(os.environ.get("MDOJO_CONTEXT_EMITTER"), "isolated C++ context emitter not supplied")
    def test_actual_bundle_and_originating_isolation(self):
        scratch = ROOT / "build" / "contract-failure-context"
        scratch.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=scratch) as directory:
            root = Path(directory)
            source = root / "source.mdojoxr"; source.write_bytes(b"originating sentinel")
            career = root / "career.json"; career.write_text("prior career")
            bundle = subprocess.check_output([os.environ["MDOJO_CONTEXT_EMITTER"],
                                               "--bundle-dir", str(root)], text=True).strip()
            inspection = inspect_bundle(Path(bundle))
            self.assertTrue(inspection.valid, inspection.errors)
            self.assertEqual(inspection.bundle.context["schema"], "mdojoxr.sessionRunContext.v28")
            self.assertEqual(source.read_bytes(), b"originating sentinel")
            self.assertEqual(career.read_text(), "prior career")

    @unittest.skipUnless(os.environ.get("MDOJO_CONTEXT_EMITTER"), "isolated C++ context emitter not supplied")
    def test_actual_cpp_writer_roundtrip(self):
        output = subprocess.check_output([os.environ["MDOJO_CONTEXT_EMITTER"], "--json-cases"])
        output.decode("ascii")  # arbitrary diagnostics must not produce malformed UTF-8
        cases = [json.loads(line) for line in output.splitlines()]
        self.assertEqual(len(cases), 5)
        for current in cases:
            self.assertTrue(valid_session_context(current), current)
            self.assertEqual(current["terminationReason"], "frame-limit")
        self.assertEqual(cases[0]["firstOperationalFailure"]["stage"], "none")
        failure = cases[1]["firstOperationalFailure"]
        self.assertEqual((failure["stage"], failure["resultKind"], failure["result"], failure["nativeStage"]),
                         ("xr-frame-preparation", "openxr", -7, 3))
        self.assertIn("utf8é fragment\ufffd", diagnostic_text(failure["message"]))
        worst = cases[4]["firstOperationalFailure"]
        self.assertEqual(worst["message"], "\x01" * 255)
        self.assertEqual(worst["detail"], "\x02" * 127)
        self.assertTrue(worst["textTruncated"])

    @unittest.skipUnless(os.environ.get("MDOJO_CONTEXT_EMITTER"), "isolated C++ context emitter not supplied")
    def test_actual_world_failure_roundtrip(self):
        output = subprocess.check_output(
            [os.environ["MDOJO_CONTEXT_EMITTER"], "--world-failure-json-cases"], timeout=15)
        output.decode("ascii")
        cases = [json.loads(line) for line in output.splitlines()]
        self.assertEqual(len(cases), 5)
        binding = "binding-id=18446744073709551615; binding-family="
        short = 'invalid "cell"\noriginal cause'
        expected = (
            ("none", 0, binding + "digital-panel; " + short, "world-code=8; world-operation=digital-enqueue", False),
            ("none", 0, (binding + "star-vista-drift; " + "x" * 512)[:255], "world-code=9; world-operation=motion-enqueue", True),
            ("none", 0, "scene lowering failed", "world-code=7; world-operation=scene-lowering", False),
            ("vulkan", -4, "earlier native failure", "", False),
            ("none", 0, binding + "star-vista-drift; " + short, "world-code=9; world-operation=motion-enqueue", False),
        )
        for current, (kind, code, message, detail, truncated) in zip(cases, expected):
            with self.subTest(kind=kind, detail=detail):
                self.assertTrue(valid_session_context(current), current)
                failure = current["firstOperationalFailure"]
                self.assertEqual((failure["stage"], failure["resultKind"], failure["result"], failure["nativeStage"]),
                                 ("session-execution", kind, code, 0))
                self.assertEqual(failure["message"], message)
                self.assertEqual(failure["detail"], detail)
                self.assertEqual(failure["textTruncated"], truncated)
                self.assertEqual(current["terminationReason"], "host-failure")
                self.assertEqual(session_finalization(current)["status"], "incomplete")
                self.assertEqual((current["recordedTrackingFrames"], current["completedSessionSteps"]), (9, 8))
                self.assertEqual((current["sourceElapsedSeconds"], current["rulesElapsedSeconds"],
                                  current["skippedSourceSeconds"]), (4.0, 3.5, 0.5))

    @unittest.skipUnless(os.environ.get("MDOJO_CONTEXT_EMITTER"), "isolated C++ context emitter not supplied")
    def test_actual_retained_xr_failure_roundtrip(self):
        output = subprocess.check_output(
            [os.environ["MDOJO_CONTEXT_EMITTER"], "--xr-frame-json-cases"])
        cases = [json.loads(line) for line in output.splitlines()]
        expected = (
            ("frame-limit", "none", "none", 0, 0),
            ("frame-limit", "session-execution", "openxr", -2, 11),
            ("replay-complete", "session-execution", "openxr", -2, 11),
            ("gameplay-complete", "session-execution", "openxr", -2, 11),
            ("host-failure", "session-execution", "vulkan", -4, 0),
        )
        self.assertEqual(len(cases), len(expected))
        for current, (termination, stage, kind, code, native_stage) in zip(cases, expected):
            with self.subTest(termination=termination, kind=kind):
                self.assertTrue(valid_session_context(current), current)
                failure = current["firstOperationalFailure"]
                self.assertEqual((failure["stage"], failure["resultKind"],
                                  failure["result"], failure["nativeStage"]),
                                 (stage, kind, code, native_stage))
                self.assertEqual(failure["message"], "" if stage == "none" else
                                 "OpenXR frame failed" if kind == "openxr" else
                                 "original submission exception")
                self.assertEqual(failure["detail"], "")
                self.assertFalse(failure["textTruncated"])
                self.assertEqual(current["terminationReason"], termination)
                self.assertEqual(current["recordingSessionId"], 7001)
                self.assertEqual(current["recordingState"], "completed")
                self.assertEqual(current["recordedTrackingFrames"], 9)
                self.assertEqual(current["completedSessionSteps"], 8)
                self.assertEqual(current["sourceElapsedSeconds"], 4.0)
                self.assertEqual(current["rulesElapsedSeconds"], 3.5)
                self.assertEqual(current["skippedSourceSeconds"], 0.5)
                # Operational evidence cannot reclassify durable completion.
                clean = copy.deepcopy(current)
                clean["firstOperationalFailure"] = copy.deepcopy(cases[0]["firstOperationalFailure"])
                self.assertEqual(session_finalization(current), session_finalization(clean))
                self.assertEqual(session_finalization(current)["status"],
                                 "incomplete" if termination == "host-failure" else "finalized")

    @unittest.skipUnless(os.environ.get("MDOJO_CONTEXT_EMITTER"), "isolated C++ context emitter not supplied")
    def test_actual_capture_admission_roundtrip(self):
        output = subprocess.check_output(
            [os.environ["MDOJO_CONTEXT_EMITTER"], "--capture-admission-json-cases"])
        cases = [json.loads(line) for line in output.splitlines()]
        expected = (
            ("target-frame-skipped", "target-frame-not-submitted"),
            ("admission-rejected", "profile-window-not-ready"),
            ("admission-rejected", "profile-window-not-ready"),
            ("frame-not-reached", "frame-not-reached"),
        )
        self.assertEqual(len(cases), len(expected))
        for index, (current, (status, detail)) in enumerate(zip(cases, expected)):
            with self.subTest(case=index):
                self.assertTrue(valid_session_context(current), current)
                self.assertEqual((current["screenshotEvidenceStatus"], current["screenshotEvidenceDetail"]),
                                 (status, detail))
                self.assertEqual(current["recordingSessionId"], 7001)
                self.assertEqual(current["recordingState"], "completed")
                self.assertEqual(current["recordedTrackingFrames"], 9)
                self.assertEqual(current["completedSessionSteps"], 8)
                self.assertEqual(current["terminationReason"], "frame-limit")
                self.assertEqual(session_finalization(current), {"status": "finalized", "reason": "frame-limit"})
                display = io.StringIO()
                with contextlib.redirect_stdout(display):
                    print_session_context(current)
                self.assertIn(f"screenshotEvidence: {status} ({detail})", display.getvalue())
                unknown = copy.deepcopy(current)
                unknown["screenshotEvidenceDetail"] = "profile-window-not-ready-invented"
                self.assertFalse(valid_session_context(unknown))


if __name__ == "__main__": unittest.main()

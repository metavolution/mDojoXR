#!/usr/bin/env python3
"""Malformed optional policy evidence cannot interrupt independent raw review."""
from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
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
import mdojo_session as reader
import report_session as review
from check_report_presentation_evidence import fnv1a64
from interruption_checkpoint_contract import inputs as checkpoint_inputs
from operational_failure_context_contract import context as current_context
from report_cli_provenance_contract import recording


MISSING = object()
INVALID = (
    ("array", []), ("object", {}), ("null", None), ("bool", True),
    ("integer", 1), ("float", .5), ("unknown", "foreign-choice"),
)
ENUM_FIELDS = (
    "selectedMode", "terminationReason", "recordingPolicy", "recordingState",
    "sceneRoomAsset", "sceneSaberAsset", "requestedDesktopQuality",
    "effectiveDesktopQuality", "meshAmbientProbe", "carriedFocus",
    "focusPolicyState", "interpretationKind", "careerSourceEligibility",
    "screenshotEvidenceStatus", "screenshotEvidenceDetail",
    "sceneRoomAssetFailureCode", "sceneSaberAssetFailureCode",
    "campaignStartLevel", "presentationRetirementStatus",
)


def replace(document, key, value):
    result = deepcopy(document)
    if value is MISSING:
        result.pop(key, None)
    else:
        result[key] = deepcopy(value)
    return result


class ReportSidecarTypeContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build" / "contract-report-sidecar-type"
        parent.mkdir(parents=True, exist_ok=True)
        temporary = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(temporary.cleanup)
        self.directory = Path(temporary.name)
        self.path = self.directory / "session.mdojoxr"
        self.path.write_bytes(recording())
        self.report = review.read_report(self.path)
        self.context = current_context()
        self.context.update(recordingSessionId=7001, recordedTrackingFrames=2,
                            completedSessionSteps=2, requestedDesktopQuality="high",
                            effectiveDesktopQuality="high", meshAmbientProbe="stable",
                            campaignStartLevel="none", tuningReachEmphasis=0.,
                            tuningSymmetryEmphasis=0., tuningSmoothnessEmphasis=0.)
        self.assertTrue(review.valid_session_context(self.context), "fixture must reach enum checks")
        self.legacy = {
            "schema": "mdojoxr.sessionRunContext.v1", "selectedMode": "basic",
            "objective": "none", "objectiveGoal": 0, "sourceTimeLimitSeconds": 0,
            "terminationReason": "window-closed",
        }
        self.manifest = {
            "schema": "mdojoxr.sessionOutcome.v24", "recordingSessionId": 7001,
            "frames": 2, "artifacts": dict(review.SESSION_OUTCOME_ARTIFACTS),
        }
        image = self.directory / "preview.ppm"
        image.write_bytes(b"P6\n1 1\n255\n\x10\x20\x30")
        self.presentation = {
            "schema": "mdojoxr.presentationEvidence.v3", "recordingSessionId": 7001,
            "frames": 2, "requestedFrame": 1, "imagePath": str(image),
            "imageBytes": image.stat().st_size, "imageFnv1a64": fnv1a64(image),
            "imageFormat": "ppm-p6", "imageWidth": 1, "imageHeight": 1,
            "nonBlackPixelCount": 1, "maxChannelValue": 0x30,
        }
        self.loaders = (
            ("combat", review.load_combat, review.COMBAT_SCHEMAS,
             {"schema": "mdojoxr.combatSummary.v1"}),
            ("movement", review.load_movement, review.MOVEMENT_SCHEMAS,
             {"schema": "mdojoxr.movementSummary.v3"}),
            ("achievements", review.load_achievements, review.ACHIEVEMENTS_SCHEMA,
             {"schema": "mdojoxr.achievements.v1", "count": 0, "unlocked": []}),
            ("career", review.load_career, review.CAREER_SCHEMA,
             {"schema": "mdojoxr.career.v1"}),
            ("context", review.load_session_context, review.SESSION_CONTEXT_SCHEMAS, self.context),
            ("outcome", review.load_outcome_manifest, review.SESSION_OUTCOME_SCHEMAS, self.manifest),
            ("presentation", review.load_presentation_evidence,
             review.PRESENTATION_EVIDENCE_SCHEMAS, self.presentation),
        )

    def test_all_loaders_reject_bad_schema_types_without_writing(self):
        path = self.directory / "sidecar.json"
        for label, loader, _, control in self.loaders:
            self.assertIsNotNone(loader(self.write(path, control)), label)
            for case, value in (*INVALID, ("missing", MISSING)):
                with self.subTest(loader=label, schema=case):
                    offered = replace(control, "schema", value)
                    self.write(path, offered)
                    before = path.read_bytes()
                    errors = io.StringIO()
                    with redirect_stderr(errors):
                        self.assertIsNone(loader(path))
                    self.assertIn("unexpected", errors.getvalue())
                    self.assertEqual(path.read_bytes(), before)

    @staticmethod
    def write(path, value):
        path.write_text(json.dumps(value))
        return path

    def test_shared_schema_gate_retains_every_recognized_version(self):
        path = self.directory / "recognized.json"
        for label, _, schemas, _ in self.loaders:
            versions = (schemas,) if isinstance(schemas, str) else sorted(schemas)
            for schema in versions:
                with self.subTest(loader=label, schema=schema):
                    value = {"schema": schema, "opaqueFutureField": [True, None]}
                    self.assertEqual(reader.load_sidecar(self.write(path, value), schemas, label), value)
        # Schema admission alone does not claim current combat/policy validity.
        self.assertEqual(review.load_session_context(self.write(path, self.legacy)), self.legacy)
        self.assertTrue(review.valid_outcome_manifest(self.manifest))
        historical = dict(self.manifest, schema="mdojoxr.sessionOutcome.v3",
                          artifacts=dict(review.SESSION_OUTCOME_ARTIFACTS_BY_SCHEMA[
                              "mdojoxr.sessionOutcome.v3"]))
        self.assertEqual(review.load_outcome_manifest(self.write(path, historical)), historical)

    def test_direct_schema_rejection_withholds_policy_and_checkpoint(self):
        report, context, combat = checkpoint_inputs()
        self.assertIsNotNone(review.interruption_checkpoint(report, context, combat))
        self.assertEqual(review.presentation_evidence_for_report(self.presentation, 2, 7001)[1], "accepted")
        for label, value in (*INVALID, ("missing", MISSING)):
            with self.subTest(schema=label):
                invalid = replace(self.context, "schema", value)
                self.assertFalse(review.valid_session_context(invalid))
                result = review.report_dict(self.path, self.report, context=invalid)
                self.assert_withdrawn_context(result)
                self.assertFalse(review.valid_outcome_manifest(replace(self.manifest, "schema", value)))
                self.assertEqual(review.presentation_evidence_for_report(
                    replace(self.presentation, "schema", value), 2, 7001), (None, "invalid-schema"))
                self.assertIsNone(review.interruption_checkpoint(
                    report, replace(context, "schema", value), combat))
                self.assertIsNone(review.interruption_checkpoint(
                    report, context, replace(combat, "schema", value)))

    def assert_withdrawn_context(self, result):
        self.assertIsNone(result["runContext"])
        self.assertEqual(result["sidecarTrust"]["runContext"], "invalid-context")
        self.assertIsNone(result["interruptionCheckpoint"])
        self.assertIsNone(result["objectiveOutcome"])
        self.assertEqual(result["sessionFinalization"]["status"], "unknown")
        self.assertNotEqual(result["artifactSetStatus"], "committed")
        self.assertEqual(result["session"]["recordingSessionId"], 7001)
        self.assertEqual(result["session"]["frames"], 2)

    def test_each_context_enum_rejects_malformed_values_without_mutation(self):
        self.assertTrue(all(field in self.context for field in ENUM_FIELDS))
        for field in ENUM_FIELDS:
            for label, value in INVALID:
                with self.subTest(field=field, value=label):
                    invalid = replace(self.context, field, value)
                    before = deepcopy(invalid)
                    self.assertFalse(review.valid_session_context(invalid))
                    self.assert_withdrawn_context(review.report_dict(
                        self.path, self.report, context=invalid))
                    self.assertEqual(invalid, before)

    def test_historical_optional_fields_and_required_current_fields(self):
        self.assertTrue(review.valid_session_context(self.legacy))
        optional = (("sceneRoomAsset", "unknown"), ("sceneSaberAsset", "unknown"),
                    ("requestedDesktopQuality", "high"), ("effectiveDesktopQuality", "high"),
                    ("meshAmbientProbe", "stable"))
        for field, control in optional:
            self.assertTrue(review.valid_session_context(dict(self.legacy, **{field: control})))
            for label, value in INVALID:
                with self.subTest(field=field, value=label):
                    self.assertFalse(review.valid_session_context(replace(self.legacy, field, value)))
        for field in ("selectedMode", "terminationReason", "recordingPolicy", "recordingState",
                      "focusPolicyState", "interpretationKind", "careerSourceEligibility",
                      "screenshotEvidenceStatus", "screenshotEvidenceDetail", "presentationRetirementStatus"):
            with self.subTest(missing=field):
                self.assertFalse(review.valid_session_context(replace(self.context, field, MISSING)))
        legacy = dict(self.legacy, careerSourceEligibility=[])
        output = io.StringIO()
        with redirect_stdout(output):
            review.print_session_context(legacy)
        self.assertIn("unknown", output.getvalue())
        self.assertNotIn("eligible", output.getvalue())

    def test_standalone_retirement_and_asset_projections_reject_bad_enums(self):
        for status, native in (("completed", 0), ("not-required", 0), ("failed", -4)):
            self.assertEqual(review.presentation_retirement_evidence({
                "presentationRetirementStatus": status, "presentationRetirementResult": native}),
                {"status": status, "nativeResult": native})
        for status, native in (("completed", -4), ("not-required", -4), ("failed", 0)):
            self.assertIsNone(review.presentation_retirement_evidence({
                "presentationRetirementStatus": status, "presentationRetirementResult": native}))
        self.assertEqual(review.preview_asset_failure_codes(self.context),
                         {"room": "none", "saber": "runtime-fallback"})
        for label, value in (*INVALID, ("missing", MISSING)):
            with self.subTest(value=label):
                invalid = replace(self.context, "presentationRetirementStatus", value)
                self.assertIsNone(review.presentation_retirement_evidence(invalid))
                for field in ("sceneRoomAssetFailureCode", "sceneSaberAssetFailureCode"):
                    self.assertIsNone(review.preview_asset_failure_codes(replace(self.context, field, value)))

    def invoke(self, *options):
        before = {path.name: path.read_bytes() for path in self.directory.iterdir()}
        process = subprocess.run(
            [sys.executable, str(ROOT / "tools/report_session.py"), str(self.path), *options],
            cwd=ROOT, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
            capture_output=True, text=True, timeout=20)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertNotIn("Traceback", process.stderr)
        self.assertEqual({path.name: path.read_bytes() for path in self.directory.iterdir()}, before)
        return process

    def test_real_cli_survives_malformed_schema_in_every_optional_lane(self):
        for lane, _, _, control in self.loaders:
            with self.subTest(lane=lane):
                path = self.directory / "career.json" if lane == "career" \
                    else Path(str(self.path) + f".{lane}.json")
                self.write(path, replace(control, "schema", []))
                for flags in (("--json",), ()):
                    result = self.invoke(*flags)
                    self.assertIn("unexpected", result.stderr)
                    if flags:
                        report = json.loads(result.stdout)
                        self.assertEqual(report["session"]["recordingSessionId"], 7001)
                        self.assertEqual(report["session"]["frames"], 2)
                        self.assertIsNone(report["interruptionCheckpoint"])
                        self.assertIsNone(report["objectiveOutcome"])
                        self.assertNotEqual(report["artifactSetStatus"], "committed")
                    else:
                        self.assertIn("frames=2", result.stdout)
                path.unlink()

    def test_real_cli_survives_malformed_context_enums(self):
        path = Path(str(self.path) + ".context.json")
        for field, value in (("selectedMode", []), ("recordingPolicy", {}),
                             ("carriedFocus", []), ("screenshotEvidenceStatus", 1),
                             ("presentationRetirementStatus", {})):
            with self.subTest(field=field):
                self.write(path, replace(self.context, field, value))
                for flags in (("--json",), ()):
                    result = self.invoke(*flags)
                    self.assertIn("invalid session run context", result.stderr)
                    if flags:
                        report = json.loads(result.stdout)
                        # File loading withdraws invalid policy before report admission.
                        self.assertIsNone(report["runContext"])
                        self.assertEqual(report["sidecarTrust"]["runContext"], "absent")
                        self.assertIsNone(report["interruptionCheckpoint"])
                        self.assertEqual(report["session"]["frames"], 2)
                    else:
                        self.assertIn("frames=2", result.stdout)

    def test_real_cli_preserves_valid_current_context_and_presentation(self):
        self.write(Path(str(self.path) + ".context.json"), self.context)
        self.write(Path(str(self.path) + ".presentation.json"), self.presentation)
        result = self.invoke("--json")
        self.assertEqual(result.stderr, "")
        report = json.loads(result.stdout)
        self.assertEqual(report["sidecarTrust"]["runContext"], "accepted")
        self.assertEqual(report["runContext"], self.context)
        self.assertEqual(report["sidecarTrust"]["presentationEvidence"], "accepted")
        self.assertEqual(report["presentationEvidence"]["status"], "captured-signal-uninspected")
        self.assertEqual(self.invoke().stderr, "")


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Real CLI preserves the existing report admission reasons; no mocked reader."""
from copy import deepcopy
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import mdojo_session as reader
import report_session as review
from operational_failure_context_contract import context as current_context


def recording():
    frames = []
    for index in range(2):
        values = [index, index * .02, index * 20_000_000]
        values += [0, 1.7, 0, 0, 0, 0, 1]
        values += [-.4, 1.4, -.4, 0, 0, 0, 1]
        values += [.4, 1.4, -.4, 0, 0, 0, 1]
        values += [1, 1, 1, 1] + [0.0] * 10
        frames.append(struct.pack(reader.FRAME_FMT_V1, *values) + bytes(8))
    payload = b"".join(frames)
    crc = zlib.crc32(payload)
    return (struct.pack(reader.HEADER_FMT, b"MDOJOXR1", 2, 0, 7001, 160,
                        0x01020304, bytes(24)) +
            struct.pack(reader.CHUNK_HDR_FMT, b"CHNK", 2, 0, 20_000_000, crc, bytes(12)) +
            payload + struct.pack(reader.CHUNK_FTR_FMT, b"CHND", crc))


class ReportCliProvenanceContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build" / "contract-report-cli-provenance"
        parent.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(dir=parent)
        self.path = Path(self.temporary.name) / "session.mdojoxr"
        self.path.write_bytes(recording())
        # Historical schemas exercise compatibility without inventing current
        # combat/exercise receipt content. These four schemas match manifest v3.
        self.sidecars = {
            "combat": {"schema": "mdojoxr.combatSummary.v1", "mode": "basic",
                       "recordingSessionId": 7001, "frames": 2, "deflections": 1,
                       "offHandBlocks": 0, "bestCombo": 0},
            "movement": {"schema": "mdojoxr.movementSummary.v1",
                         "recordingSessionId": 7001, "frames": 2, "durationSeconds": .02,
                         "overheadPrompts": 1, "lowGuardPrompts": 0,
                         "sidewaysPrompts": 0, "offHandPrompts": 0},
            "achievements": {"schema": "mdojoxr.achievements.v1",
                             "recordingSessionId": 7001, "count": 0, "unlocked": []},
            "context": {"schema": "mdojoxr.sessionRunContext.v5", "recordingSessionId": 7001,
                        "selectedMode": "basic", "objective": "score", "objectiveGoal": 1,
                        "sourceTimeLimitSeconds": 0, "terminationReason": "gameplay-complete",
                        "sourceElapsedSeconds": .02, "rulesElapsedSeconds": .02,
                        "skippedSourceSeconds": 0., "recordingPolicy": "best-effort",
                        "recordingState": "completed", "recordedTrackingFrames": 2,
                        "completedSessionSteps": 2},
            "outcome": {"schema": "mdojoxr.sessionOutcome.v3", "recordingSessionId": 7001,
                        "frames": 2, "artifacts": {
                            "combat": "mdojoxr.combatSummary.v1",
                            "movement": "mdojoxr.movementSummary.v1",
                            "achievements": "mdojoxr.achievements.v1",
                            "context": "mdojoxr.sessionRunContext.v5"}},
        }

    def tearDown(self):
        self.temporary.cleanup()

    def write_sidecars(self, values):
        for lane in self.sidecars:
            path = Path(str(self.path) + f".{lane}.json")
            if lane in values:
                path.write_text(json.dumps(values[lane]), encoding="utf-8")
            else:
                path.unlink(missing_ok=True)

    def invoke(self, *options):
        before = {p: p.read_bytes() for p in self.path.parent.iterdir()}
        result = subprocess.run(
            [sys.executable, str(ROOT / "tools/report_session.py"), str(self.path), *options],
            cwd=ROOT, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
            capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual({p: p.read_bytes() for p in self.path.parent.iterdir()}, before)
        return result.stdout

    def json_report(self):
        report = review.read_report(self.path)
        expected = review.report_dict(
            self.path, report,
            combat=review.load_combat(review.combat_sidecar_path(self.path)),
            movement=review.load_movement(review.movement_sidecar_path(self.path)),
            achievements=review.load_achievements(review.achievements_sidecar_path(self.path)),
            context=review.load_session_context(review.session_context_sidecar_path(self.path)),
            outcome_manifest=review.load_outcome_manifest(review.outcome_manifest_sidecar_path(self.path)))
        actual = json.loads(self.invoke("--json"))
        self.assertEqual(actual["sidecarTrust"], expected["sidecarTrust"])
        self.assertEqual(actual, expected)
        return actual

    def test_absent_and_committed_controls(self):
        absent = self.json_report()
        self.assertTrue(all(reason == "absent" for reason in absent["sidecarTrust"].values()))
        self.write_sidecars(self.sidecars)
        self.assertEqual(self.json_report()["artifactSetStatus"], "committed")

    def test_interrupted_current_context_keeps_divergent_count_rejections(self):
        values = deepcopy(self.sidecars)
        values.pop("outcome")
        values["combat"]["frames"] = values["movement"]["frames"] = 1
        context = current_context()
        context.update(recordingSessionId=7001, selectedMode="basic", objective="score",
                       objectiveGoal=1, recordedTrackingFrames=2, completedSessionSteps=1,
                       terminationReason="host-failure")
        context["firstOperationalFailure"].update(stage="session-execution", message="domain failure probe")
        self.assertTrue(review.valid_session_context(context))
        values["context"] = context
        self.write_sidecars(values)
        result = self.json_report()
        self.assertEqual(result["sidecarTrust"]["combat"], "frame-count-mismatch")
        self.assertEqual(result["sidecarTrust"]["movement"], "frame-count-mismatch")
        self.assertEqual(result["frameCountProvenance"], {
            "recordedTrackingFrames": 2, "completedSessionSteps": 1})
        self.assertEqual(result["sessionFinalization"]["status"], "incomplete")
        self.assertIsNone(result["combat"])
        self.assertEqual(result["combatPrompts"], [])
        text = self.invoke()
        self.assertIn("combat: ignored (frame-count-mismatch versus raw recording)", text)
        self.assertIn("movement coaching: ignored (frame-count-mismatch versus raw recording)", text)

    def test_copied_sidecars_keep_their_identity_rejection(self):
        keys = {"combat": "combat", "movement": "movement", "achievements": "achievements",
                "context": "runContext", "outcome": "outcomeManifest"}
        for lane, key in keys.items():
            with self.subTest(lane=lane):
                values = deepcopy(self.sidecars)
                values[lane]["recordingSessionId"] = 7002
                self.write_sidecars(values)
                result = self.json_report()
                self.assertEqual(result["sidecarTrust"][key], "recording-id-mismatch")
                self.assertEqual(result["artifactSetStatus"],
                                 "rejected" if lane == "outcome" else "commit-invalidated")

    def test_stale_manifest_remains_rejected_not_missing(self):
        values = deepcopy(self.sidecars)
        values["outcome"]["frames"] = 1
        self.write_sidecars(values)
        result = self.json_report()
        self.assertEqual(result["sidecarTrust"]["outcomeManifest"], "frame-count-mismatch")
        self.assertEqual(result["artifactSetStatus"], "rejected")
        self.assertIn("outcome manifest: ignored (frame-count-mismatch versus raw recording)", self.invoke())

    def test_stale_context_keeps_its_raw_count_rejection(self):
        values = deepcopy(self.sidecars)
        values["context"]["recordedTrackingFrames"] = 1
        self.write_sidecars(values)
        self.assertEqual(self.json_report()["sidecarTrust"]["runContext"], "frame-count-mismatch")

    def test_continuity_rejection_keeps_its_recovery_action(self):
        context = current_context()
        context.update(recordingSessionId=7001, recordedTrackingFrames=2, completedSessionSteps=2,
                       trackingSourceTransitions=1, trackingSourceMixed=True,
                       careerSourceEligibility="mixed-source")
        self.assertTrue(review.valid_session_context(context))
        self.write_sidecars({"context": context})
        result = self.json_report()
        self.assertEqual(result["sidecarTrust"]["runContext"], "tracking-source-transition-mismatch")
        self.assertIn("source continuity disagrees", result["continuationActions"][0])


if __name__ == "__main__":
    unittest.main()

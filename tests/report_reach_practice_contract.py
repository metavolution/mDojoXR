#!/usr/bin/env python3
"""Main report integration: one validated read, opt-in output, no origin writes."""
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import report_session
import mdojo_session as session_reader
import reach_practice
import reach_observation
import recording_identity
from mdojo_session import HEADER_FMT, FRAME_FMT_V1, CHUNK_HDR_FMT, CHUNK_FTR_FMT
from compare_reach_practice_contract import recording, replacement_during_read


class ReportPracticeContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build" / "contract-report-practice"; parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.path = Path(self.temp.name) / "observed.mdojoxr"
        frames = []
        for index in range(421):
            values = [index,index*.05,index*50_000_000]
            values += [0,0,0,0,0,0,1]*2 + [.4,0,-.4,0,0,0,1]
            values += [1,1,1,0] + [0.0]*10
            frames.append(struct.pack(FRAME_FMT_V1,*values)+bytes(8))
        payload = b"".join(frames); crc = zlib.crc32(payload)
        self.raw = (struct.pack(HEADER_FMT,b"MDOJOXR1",2,0,55,160,0x01020304,bytes(24)) +
                    struct.pack(CHUNK_HDR_FMT,b"CHNK",421,0,420*50_000_000,crc,bytes(12)) +
                    payload + struct.pack(CHUNK_FTR_FMT,b"CHND",crc))
        self.path.write_bytes(self.raw)

    def tearDown(self): self.temp.cleanup()

    def test_default_has_no_practice_work_or_output(self):
        with patch.object(recording_identity,"file_digest") as digest, \
             patch.object(session_reader.hashlib, "sha256",
                          side_effect=AssertionError("default report requested input digest")), \
             patch.object(reach_practice,"observation_practice_plan") as plan:
            report = report_session.read_report(self.path)
        digest.assert_not_called(); plan.assert_not_called()
        self.assertNotIn("reachPractice",report_session.report_dict(self.path,report))

    def test_opt_in_reuses_one_read_and_matches_standalone(self):
        with patch.object(report_session,"read_session",wraps=report_session.read_session) as reader:
            report = report_session.read_report(self.path,include_reach_practice=True)
        self.assertEqual(reader.call_count,1)
        expected = reach_practice.recording_plan(self.path)
        self.assertEqual(report.reach_practice,expected)
        self.assertEqual([s["phase"] for s in expected["sequence"]["steps"]],
                         ["reference", "explore", "settle"])
        self.assertEqual(expected["sequence"]["totalSuggestedSeconds"], 20)
        result = report_session.report_dict(self.path,report)
        self.assertEqual(result["reachPractice"],expected)
        self.assertEqual(result["schema"],"mdojoxr.sessionReport.v1")
        self.assertEqual(self.path.read_bytes(),self.raw)

    def test_incomplete_tail_withholds_cards_preserves_partial_report(self):
        self.path.write_bytes(self.raw+b"tail")
        report = report_session.read_report(self.path,include_reach_practice=True)
        self.assertTrue(report.dropped_tail)
        self.assertEqual(report.frames,421)
        self.assertEqual(report.reach_practice["status"],"unavailable")
        self.assertEqual(report.reach_practice["cards"],[])
        self.assertEqual(report.reach_practice["readiness"],
                         {"status":"unavailable","gates":[],"blockingGates":[]})
        self.assertEqual(report.reach_practice["sequence"]["status"], "unavailable")
        self.assertEqual(report.reach_practice["sequence"]["steps"], [])
        self.assertEqual(report.reach_practice["sequence"]["totalSuggestedSeconds"], 0)

    def test_mixed_current_source_withholds_practice_without_losing_report(self):
        raw = recording(source=lambda index: int(index > 210))
        self.path.write_bytes(raw)
        with patch.object(report_session, "read_session", wraps=report_session.read_session) as reader:
            report = report_session.read_report(self.path, include_reach_practice=True)
        self.assertEqual(reader.call_count, 1)
        self.assertEqual(report.frames, 421)
        self.assertFalse(report.dropped_tail)
        plan = report.reach_practice
        self.assertEqual(plan, reach_practice.recording_plan(self.path))
        self.assertEqual(plan["status"], "unavailable")
        self.assertEqual(plan["reason"], "mixed-tracking-sources")
        self.assertEqual(plan["cards"], [])
        self.assertEqual(plan["sequence"]["steps"], [])
        self.assertEqual(plan["recording"]["sourceKinds"], [0, 1])
        command = [sys.executable, str(ROOT / "tools/report_session.py"),
                   str(self.path), "--reach-practice"]
        result = subprocess.run([*command, "--json"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["reachPractice"], plan)
        prose = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(prose.returncode, 0, prose.stderr)
        self.assertIn("mixed input", prose.stdout)
        self.assertIn("Suggestions withheld: mixed-tracking-sources", prose.stdout)
        self.assertNotIn("Optional practice sequence", prose.stdout)
        self.assertEqual(self.path.read_bytes(), raw)
        self.assertEqual(list(self.path.parent.iterdir()), [self.path])
        self.path.write_bytes(raw + b"tail")
        partial = report_session.read_report(self.path, include_reach_practice=True)
        self.assertEqual(partial.reach_practice["reason"], "incomplete-recording-tail")
        self.assertEqual(partial.reach_practice["recording"]["sourceKinds"], [0, 1])
        self.assertEqual(partial.reach_practice["sequence"]["steps"], [])

    def test_short_recording_readiness_matches_both_cli_paths(self):
        raw = self.raw[:struct.calcsize(HEADER_FMT)]
        self.path.write_bytes(raw)
        common = [sys.executable, str(self.path), "--json"]
        report = subprocess.run([common[0], str(ROOT/"tools/report_session.py"),
                                 *common[1:], "--reach-practice"], capture_output=True, text=True)
        standalone = subprocess.run([common[0], str(ROOT/"tools/reach_practice.py"),
                                     *common[1:]], capture_output=True, text=True)
        self.assertEqual(report.returncode, 0, report.stderr)
        self.assertEqual(standalone.returncode, 0, standalone.stderr)
        plan = json.loads(report.stdout)["reachPractice"]
        self.assertEqual(plan, json.loads(standalone.stdout))
        self.assertEqual(plan["readiness"]["blockingGates"], ["left","right","bilateral"])
        for tool, extra in (("report_session.py", ["--reach-practice"]),
                            ("reach_practice.py", [])):
            done = subprocess.run([sys.executable, str(ROOT/"tools"/tool), str(self.path),
                                   *extra], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertIn("bilateral: 0s accepted / 2s required", done.stdout)
            self.assertIn("not a wall-clock countdown", done.stdout)
        self.assertEqual(list(self.path.parent.iterdir()), [self.path])
        self.assertEqual(self.path.read_bytes(), raw)

    def test_changed_recording_rejected(self):
        with patch.object(recording_identity,"file_digest",return_value="a"*64):
            with self.assertRaisesRegex(ValueError,"recording changed"):
                report_session.read_report(self.path,include_reach_practice=True)

    def test_replace_restore_cannot_publish_misbound_practice(self):
        replacement = recording(left=(-.4, 0, -.4), source=0, session_id=55)
        self.assertEqual(len(replacement), len(self.raw))
        self.assertNotEqual(replacement, self.raw)
        for consumer in (lambda: reach_practice.recording_plan(self.path),
                         lambda: report_session.read_report(self.path, include_reach_practice=True)):
            with self.subTest(consumer=consumer), replacement_during_read(self.path, replacement) as reads:
                with self.assertRaisesRegex(ValueError, "recording changed"):
                    consumer()
                self.assertEqual(reads, [self.path])
            self.assertEqual(self.path.read_bytes(), self.raw)
            self.assertEqual(list(self.path.parent.iterdir()), [self.path])

    def test_standalone_practice_prepares_one_decode_pass_and_checks_after_policy(self):
        with patch.object(reach_observation, "parse_tracking_frame",
                          wraps=reach_observation.parse_tracking_frame) as decode:
            plan = reach_practice.recording_plan(self.path)
        self.assertEqual(decode.call_count, 421)
        self.assertEqual(plan["recording"]["frames"], 421)
        original_projection = reach_practice.observation_practice_plan
        def mutate_after_policy(observation):
            result = original_projection(observation)
            self.path.write_bytes(self.raw + b"changed")
            return result
        with patch.object(reach_practice, "observation_practice_plan", side_effect=mutate_after_policy):
            with self.assertRaisesRegex(ValueError, "recording changed during review"):
                reach_practice.recording_plan(self.path)

    def test_cli_json_prose_and_no_artifact_writes(self):
        command = [sys.executable,str(ROOT/"tools/report_session.py"),str(self.path),"--reach-practice"]
        done = subprocess.run(command+["--json"],capture_output=True,text=True)
        self.assertEqual(done.returncode,0,done.stderr)
        plan = json.loads(done.stdout)["reachPractice"]
        cards = plan["cards"]
        self.assertEqual(cards[0]["region"],"front-left mid")
        standalone = subprocess.run([sys.executable, str(ROOT/"tools/reach_practice.py"),
                                     str(self.path), "--json"], capture_output=True, text=True)
        self.assertEqual(standalone.returncode, 0, standalone.stderr)
        self.assertEqual(plan["sequence"], json.loads(standalone.stdout)["sequence"])
        done = subprocess.run(command,capture_output=True,text=True)
        self.assertEqual(done.returncode,0,done.stderr)
        self.assertIn("Mirrored practice: suggested",done.stdout)
        self.assertIn("front-left mid",done.stdout)
        self.assertIn("Optional practice sequence", done.stdout)
        self.assertIn("20 suggested seconds", done.stdout)
        self.assertIn("1. Reference", done.stdout)
        self.assertEqual(list(self.path.parent.iterdir()),[self.path])
        self.assertEqual(self.path.read_bytes(),self.raw)


if __name__ == "__main__": unittest.main()

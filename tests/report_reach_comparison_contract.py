#!/usr/bin/env python3
"""Opt-in main-report comparison: shared reads, partial evidence and no writes."""
from contextlib import redirect_stdout, redirect_stderr
import io
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import compare_reach_practice as comparison
import reach_practice
import reach_observation
import recording_identity
import reach_map
import report_session
from compare_reach_practice_contract import recording, replacement_during_read


class ReportComparisonContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/contract-report-reach-comparison"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.baseline = Path(self.temp.name) / "baseline.mdojoxr"
        self.current = Path(self.temp.name) / "current.mdojoxr"
        self.baseline.write_bytes(recording())
        self.current.write_bytes(recording(left=(-.4, 0, -.4), session_id=74))

    def tearDown(self):
        self.temp.cleanup()

    def test_default_does_no_comparison_or_hash_work(self):
        with patch.object(reach_observation, "session_observation") as project, \
             patch.object(recording_identity, "file_digest") as digest:
            report = report_session.read_report(self.current)
        project.assert_not_called()
        digest.assert_not_called()
        output = report_session.report_dict(self.current, report)
        self.assertIsNone(report.reach_practice_comparison)
        self.assertNotIn("reachPracticeComparison", output)
        self.assertNotIn("reachPractice", output)

    def test_combined_self_review_hashes_same_path_once_and_aliases_separately(self):
        alias = self.current.parent / 'alias.mdojoxr'
        alias.symlink_to(self.current)
        for baseline in (self.current, alias):
            with self.subTest(baseline=baseline), \
                 patch.object(recording_identity, 'file_digest', wraps=recording_identity.file_digest) as digest:
                report = report_session.read_report(self.current,
                    reach_practice_baseline=baseline, include_reach_practice=True,
                    include_activity_review=True, include_reach_discoveries=True,
                    include_reach_journey=True)
            self.assertEqual([call.args[0] for call in digest.call_args_list],
                             [self.current] if baseline == self.current else [alias, self.current])
            self.assertEqual(report.reach_journey['status'], 'available')
            self.assertEqual(report.reach_practice_comparison['discoveries']['newlyVisitedRegionCount'], 0)

    def test_opt_in_reuses_current_read_and_matches_standalone(self):
        with patch.object(report_session, "read_session", wraps=report_session.read_session) as reader, \
             patch.object(reach_observation, "read_session", wraps=reach_observation.read_session) as baseline_reader:
            report = report_session.read_report(self.current, reach_practice_baseline=self.baseline)
        self.assertEqual([call.args[0] for call in reader.call_args_list], [self.current])
        self.assertEqual([call.args[0] for call in baseline_reader.call_args_list], [self.baseline])
        self.assertEqual(report.reach_practice_comparison,
                         comparison.compare_recordings(self.baseline, self.current))
        output = report_session.report_dict(self.current, report)
        self.assertEqual(output["reachPracticeComparison"], report.reach_practice_comparison)
        self.assertEqual(report.session_id, 74)
        self.assertEqual(report.frames, 421)
        self.assertNotIn("reachPractice", output)

    def test_both_features_share_one_current_map(self):
        with patch.object(reach_observation, "build_reach_map_from_frames",
                          wraps=reach_observation.build_reach_map_from_frames) as build:
            report = report_session.read_report(self.current, include_reach_practice=True,
                                                 reach_practice_baseline=self.baseline)
        self.assertEqual(build.call_count, 2)  # Exactly one current + one baseline map.
        self.assertEqual(report.reach_practice, reach_practice.recording_plan(self.current))
        output = report_session.report_dict(self.current, report)
        self.assertIn("reachPractice", output)
        self.assertIn("reachPracticeComparison", output)

    def test_report_reach_and_sources_share_one_frame_decode_pass(self):
        for practice, baseline in ((True, None), (False, self.baseline),
                                   (True, self.baseline), (True, self.current)):
            with self.subTest(practice=practice, baseline=baseline), \
                 patch.object(report_session, "parse_tracking_frame",
                              wraps=report_session.parse_tracking_frame) as current_decode, \
                 patch.object(reach_observation, "parse_tracking_frame",
                              wraps=reach_observation.parse_tracking_frame) as baseline_decode, \
                 patch.object(reach_map, "parse_tracking_frame",
                              side_effect=AssertionError("map must reuse decoded frames")):
                report = report_session.read_report(self.current, include_reach_practice=practice,
                                                     reach_practice_baseline=baseline)
            self.assertEqual(current_decode.call_count, 421)
            self.assertEqual(baseline_decode.call_count, 421 if baseline == self.baseline else 0)
            self.assertEqual(report.frames, 421)
            if practice:
                self.assertEqual(report.reach_practice["recording"]["sourceKinds"], [1])

    def test_partial_current_shares_decode_without_building_a_map(self):
        self.current.write_bytes(self.current.read_bytes() + b"tail")
        with patch.object(report_session, "parse_tracking_frame",
                          wraps=report_session.parse_tracking_frame) as decode, \
             patch.object(reach_observation, "build_reach_map_from_frames",
                          side_effect=AssertionError("partial evidence cannot make a map")):
            report = report_session.read_report(self.current, include_reach_practice=True,
                                                 reach_practice_baseline=self.current)
        self.assertEqual(decode.call_count, 421)
        self.assertEqual(report.frames, 421)
        self.assertEqual(report.reach_practice["recording"]["sourceKinds"], [1])
        self.assertEqual(report.reach_practice_comparison["incompleteRecordings"], ["baseline", "current"])

    def test_decoded_single_pass_map_matches_raw_adapter(self):
        from mdojo_session import read_session, parse_tracking_frame
        for source, step in ((1, .05), (1, .2), (lambda index: int(index > 210), .05)):
            self.current.write_bytes(recording(source=source, step=step))
            session = read_session(self.current)
            frames = (parse_tracking_frame(raw) for raw in session.frames)
            self.assertEqual(reach_map.build_reach_map_from_frames(frames),
                             reach_map.build_reach_map(session.frames))
            self.assertEqual(list(frames), [])
        self.assertEqual(reach_map.build_reach_map_from_frames(iter(())), reach_map.ReachMap())

    def test_self_comparison_and_symlink_alias_read_once(self):
        alias = self.current.parent / "alias.mdojoxr"
        alias.symlink_to(self.current)
        # Use a recording with actual suggestions for the self-comparison.
        with patch.object(report_session, "read_session", wraps=report_session.read_session) as reader, \
             patch.object(reach_observation, "build_reach_map_from_frames", wraps=reach_observation.build_reach_map_from_frames) as build:
            report = report_session.read_report(self.baseline, reach_practice_baseline=self.baseline)
        self.assertEqual(reader.call_count, 1)
        self.assertEqual(build.call_count, 1)
        self.assertTrue(report.reach_practice_comparison["followups"])
        self.assertTrue(all(f["observationChange"] == "similar-observation"
                            for f in report.reach_practice_comparison["followups"]))
        for baseline in (self.current, alias):
            with patch.object(report_session, "read_session", wraps=report_session.read_session) as reader:
                report = report_session.read_report(self.current, reach_practice_baseline=baseline)
            self.assertEqual(reader.call_count, 1)
            self.assertEqual(report.reach_practice_comparison["recordings"]["baseline"]["path"], str(baseline))

    def test_partial_inputs_withhold_comparison_preserve_current_report(self):
        originals = {"baseline": self.baseline.read_bytes(), "current": self.current.read_bytes()}
        for lane in ("baseline", "current", "both"):
            self.baseline.write_bytes(originals["baseline"] + (b"tail" if lane in ("baseline", "both") else b""))
            self.current.write_bytes(originals["current"] + (b"tail" if lane in ("current", "both") else b""))
            report = report_session.read_report(self.current, include_reach_practice=True,
                                                 reach_practice_baseline=self.baseline)
            plan = report.reach_practice_comparison
            self.assertEqual(plan["status"], "unavailable")
            self.assertEqual(plan["reason"], "incomplete-recording-tail")
            self.assertEqual(plan["followups"], [])
            expected = ["baseline", "current"] if lane == "both" else [lane]
            self.assertEqual(plan["incompleteRecordings"], expected)
            for partial in expected:
                self.assertEqual(plan["readiness"][partial],
                                 {"status": "unavailable", "gates": [], "blockingGates": []})
            self.assertEqual(report.frames, 421)
            self.assertEqual(report.session_id, 74)
            self.assertEqual(report.dropped_tail, lane in ("current", "both"))

    def test_partial_self_and_alias_reuse_keep_both_lanes_unavailable(self):
        self.current.write_bytes(self.current.read_bytes() + b"tail")
        alias = self.current.parent / "alias.mdojoxr"
        alias.symlink_to(self.current)
        for baseline in (self.current, alias):
            with patch.object(report_session, "read_session", wraps=report_session.read_session) as reader, \
                 patch.object(reach_observation, "read_session", side_effect=AssertionError("duplicate read")), \
                 patch.object(reach_observation, "build_reach_map_from_frames", side_effect=AssertionError("partial map")):
                report = report_session.read_report(self.current, include_reach_practice=True,
                                                     reach_practice_baseline=baseline)
            self.assertEqual(reader.call_count, 1)
            plan = report.reach_practice_comparison
            self.assertEqual(plan["incompleteRecordings"], ["baseline", "current"])
            self.assertEqual(plan["followups"], [])
            self.assertEqual(plan["recordings"]["baseline"]["path"], str(baseline))
            self.assertEqual(report.reach_practice["cards"], [])
            self.assertTrue(report.dropped_tail)

    def test_replace_restore_cannot_publish_misbound_combined_report(self):
        before = {p: p.read_bytes() for p in self.baseline.parent.iterdir()}
        for path, session_id in ((self.baseline, 73), (self.current, 74)):
            replacement = recording(left=(.4, 0, -.4), session_id=session_id)
            self.assertEqual(len(replacement), len(before[path]))
            self.assertNotEqual(replacement, before[path])
            with self.subTest(path=path), replacement_during_read(path, replacement) as reads:
                with self.assertRaisesRegex(report_session.SessionFormatError, "recording changed"):
                    report_session.read_report(self.current, include_reach_practice=True,
                                               reach_practice_baseline=self.baseline)
                self.assertEqual(reads, [path])
            self.assertEqual(before, {p: p.read_bytes() for p in self.baseline.parent.iterdir()})

    def test_changed_current_and_baseline_rejected_before_publication(self):
        original_read = reach_observation.read_session
        current_bytes = self.current.read_bytes()
        def mutate_current(path, **options):
            session = original_read(path, **options)
            if path == self.baseline:
                self.current.write_bytes(current_bytes + b"changed")
            return session
        with patch.object(reach_observation, "read_session", side_effect=mutate_current):
            with self.assertRaisesRegex(report_session.SessionFormatError, "recording changed"):
                report_session.read_report(self.current, reach_practice_baseline=self.baseline)
        self.current.write_bytes(current_bytes)
        original_compare = comparison.compare_observations
        baseline_bytes = self.baseline.read_bytes()
        def mutate_baseline(*observations):
            result = original_compare(*observations)
            self.baseline.write_bytes(baseline_bytes + b"changed")
            return result
        with patch.object(comparison, "compare_observations", side_effect=mutate_baseline):
            with self.assertRaisesRegex(report_session.SessionFormatError, "baseline recording changed"):
                report_session.read_report(self.current, reach_practice_baseline=self.baseline)

    def test_baseline_mutation_during_current_cards_rejects_combined_report(self):
        original_plan = reach_practice.observation_practice_plan
        baseline_bytes = self.baseline.read_bytes()
        def mutate_during_cards(*args, **kwargs):
            plan = original_plan(*args, **kwargs)
            self.baseline.write_bytes(baseline_bytes + b"changed")
            return plan
        with patch.object(reach_practice, "observation_practice_plan", side_effect=mutate_during_cards):
            with self.assertRaisesRegex(report_session.SessionFormatError, "baseline recording changed"):
                report_session.read_report(self.current, include_reach_practice=True,
                                           reach_practice_baseline=self.baseline)

    def test_reused_baseline_alias_is_revalidated_after_projection(self):
        alias = self.current.parent / "alias.mdojoxr"
        alias.symlink_to(self.current)
        original_compare = comparison.compare_observations
        def retarget(*observations):
            result = original_compare(*observations)
            alias.unlink()
            alias.symlink_to(self.baseline)
            return result
        with patch.object(comparison, "compare_observations", side_effect=retarget):
            with self.assertRaisesRegex(report_session.SessionFormatError, "baseline recording changed"):
                report_session.read_report(self.current, reach_practice_baseline=alias)

    def test_source_admission_still_owned_by_shared_comparator(self):
        for source, reason in ((2, "different-tracking-sources"),
                               (lambda index: int(index > 210), "mixed-tracking-sources")):
            self.baseline.write_bytes(recording(source=source))
            plan = report_session.read_report(self.current, reach_practice_baseline=self.baseline).reach_practice_comparison
            self.assertEqual(plan["status"], "unavailable")
            self.assertEqual(plan["reason"], reason)
            self.assertEqual(plan["followups"], [])

    def test_practice_source_gate_is_independent_of_baseline_source_gate(self):
        single = recording()
        mixed = recording(source=lambda index: int(index > 210))
        for lane in ("baseline", "current"):
            with self.subTest(mixed=lane):
                self.baseline.write_bytes(mixed if lane == "baseline" else single)
                self.current.write_bytes(mixed if lane == "current" else single)
                report = report_session.read_report(self.current, include_reach_practice=True,
                                                     reach_practice_baseline=self.baseline)
                comparison_plan = report.reach_practice_comparison
                self.assertEqual(comparison_plan["reason"], "mixed-tracking-sources")
                self.assertEqual(comparison_plan["followups"], [])
                practice = report.reach_practice
                if lane == "current":
                    self.assertEqual(practice["status"], "unavailable")
                    self.assertEqual(practice["reason"], "mixed-tracking-sources")
                    self.assertEqual(practice["sequence"]["steps"], [])
                else:
                    self.assertEqual(practice["status"], "suggested")
                    self.assertEqual(len(practice["sequence"]["steps"]), 3)
                self.assertEqual(self.current.read_bytes(), mixed if lane == "current" else single)
                self.assertEqual(self.baseline.read_bytes(), mixed if lane == "baseline" else single)

    def test_cli_formats_and_no_origin_artifact_writes(self):
        sidecar = self.baseline.with_suffix(".context.json")
        sidecar.write_text('{"untrusted": "cannot drive raw comparison"}')
        before = {path.name: path.read_bytes() for path in self.current.parent.iterdir()}
        command = [sys.executable, str(ROOT / "tools/report_session.py"), str(self.current),
                   "--reach-practice-baseline", str(self.baseline)]
        data = subprocess.run([*command, "--json"], text=True, capture_output=True)
        prose = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(data.returncode, 0, data.stderr)
        self.assertEqual(prose.returncode, 0, prose.stderr)
        self.assertEqual(json.loads(data.stdout)["reachPracticeComparison"],
                         comparison.compare_recordings(self.baseline, self.current))
        self.assertIn("Reach-practice follow-up: compared", prose.stdout)
        self.assertIn("larger share", prose.stdout)
        self.assertIn("source=mock-saber", prose.stdout)
        self.assertEqual(before, {path.name: path.read_bytes() for path in self.current.parent.iterdir()})
        self.baseline.write_bytes(self.baseline.read_bytes() + b"tail")
        partial = subprocess.run([*command, "--json"], text=True, capture_output=True)
        self.assertEqual(partial.returncode, 0, partial.stderr)
        self.assertEqual(json.loads(partial.stdout)["reachPracticeComparison"]["followups"], [])

    def test_missing_baseline_fails_explicit_request_without_json(self):
        self.baseline.unlink()
        command = [sys.executable, str(ROOT / "tools/report_session.py"), str(self.current),
                   "--reach-practice-baseline", str(self.baseline), "--json"]
        failed = subprocess.run(command, text=True, capture_output=True)
        self.assertNotEqual(failed.returncode, 0)
        self.assertEqual(failed.stdout, "")
        self.assertIn("report failed", failed.stderr)

    def test_svg_mode_reuses_completed_comparison_reads_and_skips_sidecars(self):
        output = io.StringIO()
        with patch.object(report_session, "read_session", wraps=report_session.read_session) as current_reader, \
             patch.object(reach_observation, "read_session", wraps=reach_observation.read_session) as baseline_reader, \
             patch.object(reach_observation, "build_reach_map_from_frames", wraps=reach_observation.build_reach_map_from_frames) as maps, \
             patch.object(report_session, "discover_bundles", side_effect=AssertionError("unexpected bundle read")), \
             patch.object(report_session, "load_combat", side_effect=AssertionError("unexpected sidecar read")), \
             patch.object(report_session, "load_career", side_effect=AssertionError("unexpected career read")), \
             redirect_stdout(output):
            code = report_session.main([str(self.current), "--reach-practice-baseline", str(self.baseline),
                                        "--reach-practice-svg"])
        self.assertEqual(code, 0)
        self.assertEqual(current_reader.call_count, 1)
        self.assertEqual(baseline_reader.call_count, 1)
        self.assertEqual(maps.call_count, 2)
        drawing = ET.fromstring(output.getvalue())
        data = json.loads(drawing.find("{http://www.w3.org/2000/svg}metadata").text)
        self.assertEqual(data, comparison.compare_recordings(self.baseline, self.current))

    def test_svg_partial_input_and_source_mismatch_withhold_bars(self):
        original_baseline, original_current = self.baseline.read_bytes(), self.current.read_bytes()
        for lane in ("baseline", "current", "both", "source"):
            self.baseline.write_bytes(original_baseline + (b"tail" if lane in ("baseline", "both") else b""))
            self.current.write_bytes(original_current + (b"tail" if lane in ("current", "both") else b""))
            if lane=="source": self.current.write_bytes(recording(source=2))
            output = io.StringIO()
            with redirect_stdout(output):
                code = report_session.main([str(self.current), "--reach-practice-baseline", str(self.baseline),
                                            "--reach-practice-svg"])
            self.assertEqual(code, 0)
            drawing = ET.fromstring(output.getvalue())
            self.assertEqual(drawing.findall(".//{http://www.w3.org/2000/svg}rect[@data-series]"), [])
            data = json.loads(drawing.find("{http://www.w3.org/2000/svg}metadata").text)
            self.assertEqual(data["status"], "unavailable")
            self.assertEqual(data["reason"], "different-tracking-sources" if lane=="source" else "incomplete-recording-tail")
            if lane!="source":
                self.assertIn("Incomplete recording tail: " + ", ".join(data["incompleteRecordings"]),
                              " ".join(drawing.itertext()))

    def test_svg_self_alias_reuse_and_default_no_formatter_work(self):
        with patch.object(comparison, "comparison_svg", side_effect=AssertionError("unexpected formatting")):
            report_session.read_report(self.current, reach_practice_baseline=self.baseline)
        alias = self.baseline.parent / "alias.mdojoxr"; alias.symlink_to(self.baseline)
        with patch.object(report_session, "read_session", wraps=report_session.read_session) as reader, \
             patch.object(reach_observation, "read_session", side_effect=AssertionError("duplicate read")), \
             patch.object(reach_observation, "build_reach_map_from_frames", wraps=reach_observation.build_reach_map_from_frames) as maps, \
             redirect_stdout(io.StringIO()):
            self.assertEqual(report_session.main([str(self.baseline), "--reach-practice-baseline", str(alias),
                                                 "--reach-practice-svg"]), 0)
        self.assertEqual(reader.call_count, 1)
        self.assertEqual(maps.call_count, 1)

    def test_svg_invalid_options_rejected_before_raw_reads(self):
        base = [str(self.current), "--reach-practice-baseline", str(self.baseline), "--reach-practice-svg"]
        invalid = [[str(self.current), "--reach-practice-svg"], [*base, "--json"], [*base, "--reach-practice"]]
        for option in ("--combat", "--movement-summary", "--achievements", "--career", "--context",
                       "--outcome-manifest", "--presentation-evidence", "--reinterpretation"):
            invalid.append([*base, option, "missing"])
        with patch.object(report_session, "read_report", side_effect=AssertionError("unexpected raw read")):
            for args in invalid:
                with redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as failure:
                    report_session.main(args)
                self.assertEqual(failure.exception.code, 2)

    def test_svg_cli_read_only_and_hard_or_changed_inputs_emit_nothing(self):
        before = {p.name: p.read_bytes() for p in self.current.parent.iterdir()}
        command = [sys.executable, str(ROOT / "tools/report_session.py"), str(self.current),
                   "--reach-practice-baseline", str(self.baseline), "--reach-practice-svg"]
        done = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        ET.fromstring(done.stdout)
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.current.parent.iterdir()})
        original_compare = comparison.compare_observations
        baseline_bytes = self.baseline.read_bytes()
        def mutate(*observations):
            result = original_compare(*observations)
            self.baseline.write_bytes(baseline_bytes+b"changed")
            return result
        with patch.object(comparison, "compare_observations", side_effect=mutate), \
             redirect_stdout(io.StringIO()) as output, redirect_stderr(io.StringIO()):
            self.assertEqual(report_session.main(command[2:]), 1)
        self.assertEqual(output.getvalue(), "")
        self.baseline.unlink()
        failed = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(failed.returncode, 1)
        self.assertEqual(failed.stdout, "")


if __name__ == "__main__":
    unittest.main()

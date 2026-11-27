#!/usr/bin/env python3
"""Opt-in main-report discoveries: shared observations and independent raw evidence."""
from contextlib import redirect_stderr, redirect_stdout
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import compare_reach_practice as comparison
import reach_observation
import report_session as report_tool
from reach_map import ReachMap
from mdojo_session import SOURCE_DESKTOP, SOURCE_LIVE_XR
from compare_reach_practice_contract import recording, replacement_during_read


class ReportReachDiscoveryContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/contract-report-reach-discovery"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.baseline = Path(self.temp.name) / "baseline.mdojoxr"
        self.current = Path(self.temp.name) / "current.mdojoxr"
        self.before = recording(source=SOURCE_DESKTOP)
        self.after = recording(left=(-.4, 0, -.4), source=SOURCE_DESKTOP, session_id=74)
        self.baseline.write_bytes(self.before)
        self.current.write_bytes(self.after)

    def review(self, **options):
        return report_tool.read_report(self.current, reach_practice_baseline=self.baseline,
                                        include_reach_discoveries=True, **options)

    def args(self, *extra):
        return [str(self.current), "--reach-practice-baseline", str(self.baseline),
                "--reach-discoveries", *extra]

    def test_requires_explicit_baseline_before_io_in_api_and_cli(self):
        with patch.object(report_tool, "read_session", side_effect=AssertionError("unexpected IO")):
            with self.assertRaisesRegex(report_tool.SessionFormatError, "require.*baseline"):
                report_tool.read_report(self.current, include_reach_discoveries=True)
            with redirect_stdout(io.StringIO()) as output, redirect_stderr(io.StringIO()) as errors:
                with self.assertRaises(SystemExit) as failure:
                    report_tool.main([str(self.current), "--reach-discoveries", "--json"])
            self.assertEqual(failure.exception.code, 2)
            self.assertEqual(output.getvalue(), "")
            self.assertIn("requires --reach-practice-baseline", errors.getvalue())

    def test_default_and_plain_comparison_do_no_discovery_work(self):
        with patch.object(comparison, "_discover_admitted_maps", side_effect=AssertionError("default discovery work")):
            default = report_tool.read_report(self.current)
            plain = report_tool.read_report(self.current, reach_practice_baseline=self.baseline)
        self.assertNotIn("reachPracticeComparison", report_tool.report_dict(self.current, default))
        self.assertNotIn("discoveries", plain.reach_practice_comparison)

    def test_main_report_exactly_matches_standalone_discovery_comparison(self):
        report = self.review()
        expected = comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)
        self.assertEqual(report.reach_practice_comparison, expected)
        result = report_tool.report_dict(self.current, report)
        self.assertEqual(result["reachPracticeComparison"], expected)
        self.assertEqual(expected["discoveries"]["newlyVisitedRegionCount"], 1)
        self.assertEqual(report.frames, 421)
        self.assertEqual(report.session_id, 74)

    def test_practice_activity_and_discoveries_share_current_stream(self):
        with patch.object(report_tool, "read_session", wraps=report_tool.read_session) as current_read, \
             patch.object(reach_observation, "read_session", wraps=reach_observation.read_session) as baseline_read, \
             patch.object(report_tool, "parse_tracking_frame", wraps=report_tool.parse_tracking_frame) as current_decode, \
             patch.object(reach_observation, "parse_tracking_frame", wraps=reach_observation.parse_tracking_frame) as baseline_decode, \
             patch.object(reach_observation, "build_reach_map_from_frames",
                          wraps=reach_observation.build_reach_map_from_frames) as maps:
            report = self.review(include_reach_practice=True, include_activity_review=True)
        self.assertEqual(current_read.call_count, 1)
        self.assertEqual(baseline_read.call_count, 1)
        self.assertEqual(current_decode.call_count, 421)
        self.assertEqual(baseline_decode.call_count, 421)
        self.assertEqual(maps.call_count, 2)
        result = report_tool.report_dict(self.current, report)
        self.assertIn("reachPractice", result)
        self.assertEqual(result["activityReview"]["status"], "available")
        self.assertEqual(result["reachPracticeComparison"]["discoveries"]["status"], "compared")

    def test_self_alias_reuses_one_admitted_map_without_new_discoveries(self):
        alias = self.current.parent / "alias.mdojoxr"
        alias.symlink_to(self.current)
        with patch.object(report_tool, "read_session", wraps=report_tool.read_session) as read, \
             patch.object(reach_observation, "read_session", side_effect=AssertionError("duplicate read")), \
             patch.object(reach_observation, "build_reach_map_from_frames",
                          wraps=reach_observation.build_reach_map_from_frames) as maps:
            report = report_tool.read_report(self.current, reach_practice_baseline=alias,
                                             include_reach_discoveries=True)
        self.assertEqual(read.call_count, 1)
        self.assertEqual(maps.call_count, 1)
        plan = report.reach_practice_comparison
        self.assertEqual(plan["recordings"]["baseline"]["path"], str(alias))
        self.assertEqual(plan["discoveries"]["newlyVisitedRegionCount"], 0)

    def test_partial_inputs_withhold_discovery_and_retain_partial_report(self):
        for lane in ("baseline", "current", "both"):
            with self.subTest(lane=lane):
                self.baseline.write_bytes(self.before + (b"tail" if lane in ("baseline", "both") else b""))
                self.current.write_bytes(self.after + (b"tail" if lane in ("current", "both") else b""))
                with patch.object(comparison, "_discover_admitted_maps", side_effect=AssertionError("partial discovery")):
                    report = self.review(include_activity_review=True)
                discovery = report.reach_practice_comparison["discoveries"]
                self.assertEqual(discovery["status"], "unavailable")
                self.assertEqual(discovery["reason"], "incomplete-recording-tail")
                self.assertEqual(discovery["cards"], [])
                self.assertIsNone(discovery["newlyVisitedRegionCount"])
                self.assertEqual(report.frames, 421)
                self.assertEqual(report.dropped_tail, lane in ("current", "both"))

    def test_different_and_mixed_sources_do_not_reach_discovery_projection(self):
        for source, reason in ((SOURCE_LIVE_XR, "different-tracking-sources"),
                               (lambda index: SOURCE_LIVE_XR if index > 210 else SOURCE_DESKTOP,
                                "mixed-tracking-sources")):
            self.current.write_bytes(recording(source=source))
            with patch.object(comparison, "_discover_admitted_maps", side_effect=AssertionError("unadmitted discovery")):
                report = self.review()
            discovery = report.reach_practice_comparison["discoveries"]
            self.assertEqual(discovery["status"], "unavailable")
            self.assertEqual(discovery["reason"], reason)
            self.assertIsNone(discovery["newlyVisitedRegionCount"])

    def test_long_gaps_withhold_cards_without_inventing_zero_count(self):
        self.current.write_bytes(recording(step=.2, source=SOURCE_DESKTOP))
        discovery = self.review().reach_practice_comparison["discoveries"]
        self.assertEqual(discovery["status"], "still-sampling")
        self.assertEqual(discovery["cards"], [])
        self.assertIsNone(discovery["newlyVisitedRegionCount"])

    def test_mutation_during_discovery_rejects_before_any_cli_output(self):
        real_discover = comparison._discover_admitted_maps
        for path, raw in ((self.baseline, self.before), (self.current, self.after)):
            with self.subTest(path=path):
                def mutate(*maps):
                    result = real_discover(*maps)
                    path.write_bytes(raw + b"changed")
                    return result

                with patch.object(comparison, "_discover_admitted_maps", side_effect=mutate), \
                     redirect_stdout(io.StringIO()) as output, redirect_stderr(io.StringIO()) as errors:
                    self.assertEqual(report_tool.main(self.args("--json")), 1)
                self.assertEqual(output.getvalue(), "")
                self.assertIn("changed", errors.getvalue())
                path.write_bytes(raw)

    def test_exact_admitted_bytes_must_match_requested_path(self):
        replacement = recording(left=(.4, 0, -.4), source=SOURCE_DESKTOP, session_id=75)
        with replacement_during_read(self.current, replacement):
            with self.assertRaisesRegex(report_tool.SessionFormatError, "changed"):
                self.review()
        self.assertEqual(self.current.read_bytes(), self.after)

    def test_retargeted_baseline_alias_cannot_publish_a_discovery(self):
        alias = self.current.parent / "alias.mdojoxr"
        alias.symlink_to(self.baseline)
        real_discover = comparison._discover_admitted_maps

        def retarget(*maps):
            result = real_discover(*maps)
            alias.unlink()
            alias.symlink_to(self.current)
            return result

        with patch.object(comparison, "_discover_admitted_maps", side_effect=retarget):
            with self.assertRaisesRegex(report_tool.SessionFormatError, "baseline recording changed"):
                report_tool.read_report(self.current, reach_practice_baseline=alias,
                                        include_reach_discoveries=True)

    def test_cli_json_prose_svg_and_originating_files(self):
        sidecar = self.current.with_suffix(".context.json")
        sidecar.write_text('{"untrusted": "cannot drive discoveries"}')
        originals = {path: path.read_bytes() for path in self.current.parent.iterdir()}
        for mode in ([], ["--json"], ["--reach-practice-svg"]):
            with redirect_stdout(io.StringIO()) as output, redirect_stderr(io.StringIO()) as errors:
                self.assertEqual(report_tool.main(self.args(*mode)), 0, errors.getvalue())
            if mode == ["--json"]:
                discovery = json.loads(output.getvalue())["reachPracticeComparison"]["discoveries"]
                self.assertEqual(discovery["newlyVisitedRegionCount"], 1)
            elif mode == ["--reach-practice-svg"]:
                root = ET.fromstring(output.getvalue())
                metadata = root.find("{http://www.w3.org/2000/svg}metadata")
                self.assertEqual(json.loads(metadata.text)["discoveries"]["newlyVisitedRegionCount"], 1)
            else:
                self.assertIn("Newly visited reach regions: compared", output.getvalue())
        self.assertEqual({path: path.read_bytes() for path in originals}, originals)

    def test_corruption_and_discovery_failure_emit_no_partial_json(self):
        broken = bytearray(self.after)
        broken[-1] ^= 1
        self.current.write_bytes(broken)
        with redirect_stdout(io.StringIO()) as output, redirect_stderr(io.StringIO()):
            self.assertEqual(report_tool.main(self.args("--json")), 1)
        self.assertEqual(output.getvalue(), "")
        self.current.write_bytes(self.after)
        with patch.object(comparison, "_discover_admitted_maps", side_effect=ValueError("fixture projection failure")), \
             redirect_stdout(io.StringIO()) as output, redirect_stderr(io.StringIO()) as errors:
            self.assertEqual(report_tool.main(self.args("--json")), 1)
        self.assertEqual(output.getvalue(), "")
        self.assertIn("reach-practice comparison unavailable: fixture projection failure", errors.getvalue())

    def test_shared_projection_can_discover_without_baseline_suggestions(self):
        baseline, current = ReachMap(), ReachMap()
        for reach in (baseline, current):
            reach.left.tracked_seconds = reach.right.tracked_seconds = 20
            reach.bilateral_tracked_seconds = 10
        current.left.seconds[7][1] = 1
        facts = {"sourceKinds": [SOURCE_DESKTOP]}
        result = comparison.compare_observations((baseline, facts), (current, facts), include_discoveries=True)
        self.assertEqual(result["status"], "no-baseline-suggestions")
        self.assertEqual(result["discoveries"]["newlyVisitedRegionCount"], 1)


if __name__ == "__main__":
    unittest.main()

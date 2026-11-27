#!/usr/bin/env python3
"""Baseline-relative discovery, exposure normalization and read-only CLI evidence."""
from contextlib import redirect_stdout
from copy import deepcopy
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
import reach_practice
from reach_map import ReachMap, ENVELOPE_SECTORS
from mdojo_session import SOURCE_DESKTOP, SOURCE_LIVE_XR
from compare_reach_practice_contract import recording


def ready(seconds=20):
    reach = ReachMap()
    reach.left.tracked_seconds = reach.right.tracked_seconds = seconds
    reach.bilateral_tracked_seconds = 10
    return reach


class ReachDiscoveryContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/contract-reach-discovery"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.baseline = Path(self.temp.name) / "baseline.mdojoxr"
        self.current = Path(self.temp.name) / "current.mdojoxr"
        self.baseline.write_bytes(recording(source=SOURCE_DESKTOP))
        self.current.write_bytes(recording(left=(-.4, 0, -.4), source=SOURCE_DESKTOP, session_id=74))

    def test_discovery_without_any_baseline_mirrored_suggestion(self):
        baseline, current = ready(), ready()
        current.left.seconds[7][1] = 1
        self.assertEqual(comparison.compare_maps(baseline, current)["status"], "no-baseline-suggestions")
        result = comparison.discover_maps(baseline, current)
        self.assertEqual(result["status"], "compared")
        self.assertEqual(result["newlyVisitedRegionCount"], 1)
        card = result["cards"][0]
        self.assertEqual((card["hand"], card["region"]), ("left", "front-left mid"))
        self.assertEqual(card["baseline"], {"dwellSeconds": 0, "observedSeconds": 20, "share01": 0})
        self.assertEqual(card["current"]["share01"], .05)
        self.assertEqual(card["shareChangePercentagePoints"], 5)

    def test_visited_threshold_is_required_and_previously_visited_is_not_new(self):
        for before, after, expected in ((0, .499, 0), (.49, .5, 1), (.5, 1, 0), (1, 2, 0)):
            with self.subTest(before=before, after=after):
                baseline, current = ready(), ready()
                baseline.left.seconds[0][1] = before
                current.left.seconds[0][1] = after
                self.assertEqual(comparison.discover_maps(baseline, current)["newlyVisitedRegionCount"], expected)

    def test_longer_recording_same_or_lower_share_does_not_invent_discovery(self):
        for after, expected in ((.8, 0), (.7, 0), (.80001, 0), (.801, 1)):
            with self.subTest(after=after):
                baseline, current = ready(), ready(40)
                baseline.left.seconds[7][1] = .4
                current.left.seconds[7][1] = after
                self.assertEqual(comparison.discover_maps(baseline, current)["newlyVisitedRegionCount"], expected)

    def test_each_hand_uses_its_own_exposure_not_peer_quieting(self):
        baseline, current = ready(), ready()
        current.left.tracked_seconds = 40
        baseline.left.seconds[7][1] = .4
        current.left.seconds[7][1] = .8
        baseline.right.seconds[1][1] = 10
        self.assertEqual(comparison.discover_maps(baseline, current)["cards"], [])

    def test_bounded_deterministic_ranking_and_independent_values(self):
        baseline, current = ready(), ready()
        for hand in (current.left, current.right):
            for sector in ENVELOPE_SECTORS:
                for band in (0, 1, 2):
                    hand.seconds[sector][band] = .6
        original = deepcopy((baseline, current))
        result = comparison.discover_maps(baseline, current)
        self.assertEqual(result["newlyVisitedRegionCount"], 30)
        self.assertEqual(len(result["cards"]), 3)
        self.assertEqual([(c["hand"], c["sector"], c["band"]) for c in result["cards"]],
                         [("left", 6, 1), ("right", 6, 1), ("left", 7, 1)])
        self.assertEqual(result, comparison.discover_maps(baseline, current))
        result["cards"][0]["current"]["dwellSeconds"] = 999
        self.assertEqual((baseline, current), original)

    def test_largest_share_gain_ranks_first_and_back_overhead_are_excluded(self):
        baseline, current = ready(), ready()
        current.left.seconds[7][0] = 2
        current.left.seconds[0][1] = 1
        current.right.seconds[3][1] = 3
        current.right.seconds[6][3] = 3
        result = comparison.discover_maps(baseline, current)
        self.assertEqual(result["newlyVisitedRegionCount"], 2)
        self.assertEqual(result["cards"][0]["region"], "front-left low")

    def test_readiness_withholds_unknown_count_and_explains_missing_observation(self):
        for field in ("left", "right", "bilateral"):
            baseline, current = ready(), ready()
            if field == "bilateral":
                current.bilateral_tracked_seconds = 1
            else:
                getattr(current, field).tracked_seconds = 19
            result = comparison.discover_maps(baseline, current)
            self.assertEqual(result["status"], "still-sampling")
            self.assertEqual(result["cards"], [])
            self.assertIsNone(result["newlyVisitedRegionCount"])
            self.assertEqual(result["readiness"]["current"]["blockingGates"], [field])

    def test_invalid_maps_never_become_discoveries(self):
        for value in (float("nan"), float("inf"), -1, 21):
            baseline, current = ready(), ready()
            current.left.seconds[7][1] = value
            with self.subTest(value=value), self.assertRaises(ValueError):
                comparison.discover_maps(baseline, current)

    def test_comparison_admits_each_map_only_once_with_discoveries(self):
        baseline, current = ready(), ready()
        current.left.seconds[7][1] = 1
        validated = []
        validate = reach_practice.practice_readiness

        def admit(reach):
            validated.append(id(reach))
            return validate(reach)

        facts = {"sourceKinds": [SOURCE_DESKTOP]}
        with patch.object(reach_practice, "practice_readiness", side_effect=admit), \
             patch.object(comparison, "practice_readiness", side_effect=admit):
            result = comparison.compare_observations((baseline, facts), (current, facts),
                                                     include_discoveries=True)
        self.assertEqual(validated, [id(baseline), id(current)])
        self.assertEqual(result["discoveries"]["newlyVisitedRegionCount"], 1)

    def test_discovery_readiness_does_not_alias_parent_comparison(self):
        baseline, current = ready(), ready()
        current.left.tracked_seconds = 19
        facts = {"sourceKinds": [SOURCE_DESKTOP]}
        result = comparison.compare_observations((baseline, facts), (current, facts),
                                                 include_discoveries=True)
        parent = deepcopy(result["readiness"])
        child = result["discoveries"]["readiness"]
        child["baseline"]["gates"][0]["observedSeconds"] = 999
        child["current"]["blockingGates"].clear()
        child["baseline"]["status"] = "mutated"
        self.assertEqual(result["readiness"], parent)

    def test_public_entry_still_admits_both_maps(self):
        baseline, current = ready(), ready()
        with patch.object(comparison, "practice_readiness", wraps=comparison.practice_readiness) as admit:
            comparison.discover_maps(baseline, current)
        self.assertEqual([id(call.args[0]) for call in admit.call_args_list], [id(baseline), id(current)])

    def test_invalid_maps_reject_before_projection_at_both_entry_points(self):
        for lane in ("baseline", "current"):
            with self.subTest(lane=lane):
                maps = {"baseline": ready(), "current": ready()}
                maps[lane].left.seconds[7][1] = float("nan")
                facts = {"sourceKinds": [SOURCE_DESKTOP]}
                with patch.object(comparison, "_discover_admitted_maps",
                                  side_effect=AssertionError("invalid map reached projection")):
                    with self.assertRaises(ValueError):
                        comparison.discover_maps(maps["baseline"], maps["current"])
                    with self.assertRaises(ValueError):
                        comparison.compare_observations((maps["baseline"], facts), (maps["current"], facts),
                                                        include_discoveries=True)

    def test_real_recordings_are_bound_and_default_path_does_no_discovery_work(self):
        with patch.object(comparison, "_discover_admitted_maps", side_effect=AssertionError("default added discovery work")):
            self.assertNotIn("discoveries", comparison.compare_recordings(self.baseline, self.current))
        result = comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)
        self.assertEqual(result["discoveries"]["status"], "compared")
        self.assertEqual(result["discoveries"]["newlyVisitedRegionCount"], 1)
        self.assertEqual(result["discoveries"]["cards"][0]["region"], "front-left mid")
        self.assertEqual(result["recordings"]["current"]["sha256"], reach_observation.file_digest(self.current))

    def test_different_and_mixed_sources_withhold_discovery_before_projection(self):
        for source, reason in ((SOURCE_LIVE_XR, "different-tracking-sources"),
                               (lambda i: SOURCE_LIVE_XR if i > 210 else SOURCE_DESKTOP,
                                "mixed-tracking-sources")):
            self.current.write_bytes(recording(source=source))
            with patch.object(comparison, "_discover_admitted_maps", side_effect=AssertionError("unadmitted discovery")):
                result = comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)
            self.assertEqual(result["discoveries"]["status"], "unavailable")
            self.assertEqual(result["discoveries"]["reason"], reason)
            self.assertEqual(result["discoveries"]["cards"], [])
            self.assertIsNone(result["discoveries"]["newlyVisitedRegionCount"])

    def test_long_sample_gaps_withhold_discovery(self):
        self.current.write_bytes(recording(step=.2, source=SOURCE_DESKTOP))
        result = comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)
        self.assertEqual(result["discoveries"]["status"], "still-sampling")
        self.assertEqual(result["discoveries"]["cards"], [])

    def test_partial_corrupt_and_mid_projection_mutation_remain_rejected(self):
        original = self.current.read_bytes()
        self.current.write_bytes(original + b"tail")
        with self.assertRaisesRegex(ValueError, "incomplete tail"):
            comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)
        broken = bytearray(original)
        broken[-5] ^= 1
        self.current.write_bytes(broken)
        with self.assertRaises(comparison.SessionFormatError):
            comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)
        self.current.write_bytes(original)
        real_discover = comparison._discover_admitted_maps

        def mutate(*maps):
            result = real_discover(*maps)
            self.current.write_bytes(original + b"changed")
            return result

        with patch.object(comparison, "_discover_admitted_maps", side_effect=mutate):
            with self.assertRaisesRegex(ValueError, "changed during comparison"):
                comparison.compare_recordings(self.baseline, self.current, include_discoveries=True)

    def test_same_path_reuses_admitted_input_without_manufacturing_discovery(self):
        with patch.object(reach_observation, "read_session", wraps=reach_observation.read_session) as read:
            result = comparison.compare_recordings(self.current, self.current, include_discoveries=True)
        self.assertEqual(read.call_count, 1)
        self.assertEqual(result["discoveries"]["newlyVisitedRegionCount"], 0)

    def test_cli_json_prose_svg_leave_originating_files_unchanged(self):
        sidecar = self.current.with_suffix(".context.json")
        sidecar.write_text('{"untrusted": "must not create discoveries"}')
        originals = {path: path.read_bytes() for path in self.current.parent.iterdir()}
        for mode in ([], ["--json"], ["--svg"]):
            argv = ["compare_reach_practice.py", str(self.baseline), str(self.current), "--discoveries", *mode]
            with patch.object(sys, "argv", argv), redirect_stdout(io.StringIO()) as output:
                comparison.main()
            if mode == ["--json"]:
                self.assertEqual(json.loads(output.getvalue())["discoveries"]["newlyVisitedRegionCount"], 1)
            elif mode == ["--svg"]:
                root = ET.fromstring(output.getvalue())
                metadata = root.find("{http://www.w3.org/2000/svg}metadata")
                self.assertEqual(json.loads(metadata.text)["discoveries"]["schema"], comparison.DISCOVERY_SCHEMA)
            else:
                self.assertIn("Newly visited reach regions: compared", output.getvalue())
                self.assertIn("front-left mid", output.getvalue())
        self.assertEqual({path: path.read_bytes() for path in originals}, originals)

    def test_svg_discovery_rows_stay_bounded_and_inside_footer(self):
        baseline, current = ready(), ready()
        for sector in ENVELOPE_SECTORS:
            current.left.seconds[sector][1] = .6
        result = comparison.compare_maps(baseline, current)
        result["discoveries"] = comparison.discover_maps(baseline, current)
        root = ET.fromstring(comparison.comparison_svg(result))
        ns = {"s": "http://www.w3.org/2000/svg"}
        rows = [node for node in root.findall(".//s:text", ns) if "data-discovery" in node.attrib]
        self.assertEqual(len(rows), 3)
        height = float(root.attrib["height"])
        self.assertTrue(all(float(node.attrib["y"]) + 20 < height - 48 for node in rows))
        result["discoveries"]["cards"] *= 2
        with self.assertRaisesRegex(ValueError, "bounded reach discoveries"):
            comparison.comparison_svg(result)


if __name__ == "__main__":
    unittest.main()

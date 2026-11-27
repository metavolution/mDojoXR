#!/usr/bin/env python3
"""Evidence-aware mirrored practice contracts; no compilation or runtime launch."""
import copy
from contextlib import redirect_stdout
import io
import json
import math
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
from reach_practice import SCHEMA, practice_cards, recording_plan, print_practice_plan
from reach_map import ReachMap
from mdojo_session import HEADER_FMT, FRAME_FMT_V1, CHUNK_HDR_FMT, CHUNK_FTR_FMT
from compare_reach_practice_contract import recording
import reach_practice


class PracticeContract(unittest.TestCase):
    def ready(self):
        reach = ReachMap()
        reach.left.tracked_seconds = reach.right.tracked_seconds = 20
        reach.bilateral_tracked_seconds = 10
        return reach

    def test_correct_hand_and_mirrored_direction(self):
        reach = self.ready(); reach.right.seconds[1][1] = 3
        plan = practice_cards(reach)
        self.assertEqual(plan["status"], "suggested")
        card = plan["cards"][0]
        self.assertEqual((card["hand"], card["sector"], card["band"]), ("left", 7, 1))
        self.assertEqual(card["referenceRegion"], "front-right mid")
        self.assertAlmostEqual(sum(v*v for v in card["bodyFrameDirection"].values()), 1)
        self.assertLess(card["bodyFrameDirection"]["x"], 0)

    def test_missing_and_short_observation_yield_no_verdict(self):
        for hand, duration in (("left", 0), ("right", 19.99)):
            reach = self.ready(); getattr(reach, hand).tracked_seconds = duration
            reach.bilateral_tracked_seconds = min(duration, 10)
            reach.right.seconds[1][1] = 1
            self.assertEqual(practice_cards(reach)["status"], "still-sampling")
            self.assertEqual(practice_cards(reach)["cards"], [])
        reach = self.ready(); reach.bilateral_tracked_seconds = 1.99
        self.assertEqual(practice_cards(reach)["cards"], [])

    def test_quiet_balanced_rest_and_excluded_regions_are_not_deficits(self):
        reach = self.ready()
        self.assertEqual(practice_cards(reach)["status"], "no-mirrored-gap-observed")
        reach.right.seconds[1][1] = reach.left.seconds[7][1] = 1
        reach.right.seconds[0][3] = 1  # Overhead is excluded from cards.
        reach.right.seconds[4][1] = 1  # Back sector is excluded.
        self.assertEqual(practice_cards(reach)["cards"], [])

    def test_readiness_explains_each_missing_gate_without_mutation(self):
        reach = ReachMap()
        reach.left.tracked_seconds = 5
        reach.right.tracked_seconds = 19
        reach.bilateral_tracked_seconds = .5
        before = copy.deepcopy(reach)
        plan = practice_cards(reach)
        readiness = plan["readiness"]
        self.assertEqual(plan["schema"], "mdojoxr.reachPractice.v2")
        self.assertEqual(readiness["status"], "still-sampling")
        self.assertEqual(readiness["blockingGates"], ["left", "right", "bilateral"])
        self.assertEqual([g["remainingObservedSeconds"] for g in readiness["gates"]],
                         [15, 1, 1.5])
        self.assertEqual(plan["cards"], [])
        self.assertEqual(reach, before)

    def test_gate_thresholds_drive_card_admission(self):
        for name, threshold in (("left", 20), ("right", 20), ("bilateral", 2)):
            with self.subTest(gate=name):
                reach = self.ready()
                reach.right.seconds[1][1] = 1
                def set_duration(value):
                    if name == "bilateral": reach.bilateral_tracked_seconds = value
                    else: getattr(reach, name).tracked_seconds = value
                set_duration(math.nextafter(threshold, 0))
                plan = practice_cards(reach)
                self.assertEqual(plan["readiness"]["blockingGates"], [name])
                self.assertEqual(plan["status"], "still-sampling")
                self.assertEqual(plan["cards"], [])
                set_duration(threshold)
                plan = practice_cards(reach)
                self.assertEqual(plan["status"], "suggested")
                self.assertEqual(plan["readiness"]["status"], "ready")
                self.assertEqual(plan["readiness"]["blockingGates"], [])
                self.assertTrue(all(g["remainingObservedSeconds"] == 0
                                    for g in plan["readiness"]["gates"]))

    def test_ready_does_not_imply_a_mirrored_gap(self):
        reach = self.ready()
        reach.left.tracked_seconds = reach.right.tracked_seconds = 100
        reach.bilateral_tracked_seconds = 50
        plan = practice_cards(reach)
        self.assertEqual(plan["readiness"]["status"], "ready")
        self.assertEqual(plan["status"], "no-mirrored-gap-observed")
        self.assertTrue(all(g["remainingObservedSeconds"] == 0
                            for g in plan["readiness"]["gates"]))

    def test_prose_reports_only_missing_gates_and_small_deficits(self):
        reach = self.ready()
        reach.left.tracked_seconds = 19.996
        output = io.StringIO()
        with redirect_stdout(output): print_practice_plan(practice_cards(reach))
        prose = output.getvalue()
        self.assertIn("left:", prose)
        self.assertIn("0.004s more accepted observation", prose)
        self.assertNotIn("right:", prose)
        self.assertNotIn("bilateral:", prose)
        self.assertIn("not a wall-clock countdown", prose)

    def test_normalized_exposure_prevents_false_priority(self):
        reach = self.ready(); reach.right.tracked_seconds = 100
        reach.left.seconds[7][1] = .4; reach.right.seconds[1][1] = 1
        self.assertEqual(practice_cards(reach)["cards"], [])
        reach.right.seconds[1][1] = 3
        card = practice_cards(reach)["cards"][0]
        self.assertAlmostEqual(card["normalizedDwellGap01"], .01)

    def test_bounded_deterministic_ranking(self):
        reach = self.ready()
        for s in (0,1,2):
            for b in (0,1,2): reach.right.seconds[s][b] = 1
        before = copy.deepcopy(reach)
        plan = practice_cards(reach)
        self.assertEqual(len(plan["cards"]), 3)
        self.assertTrue(all(c["band"] == 1 for c in plan["cards"]))
        self.assertEqual(plan, practice_cards(reach))
        self.assertEqual(reach, before)

    def test_only_selected_candidates_materialize_directions_and_region_names(self):
        reach = self.ready()
        for sector in reach_practice.ENVELOPE_SECTORS:
            for band in reach_practice.BAND_ORDER:
                reach.right.seconds[sector][band] = .5  # Fifteen eligible mirrored gaps.
        before = copy.deepcopy(reach)
        with (patch.object(reach_practice, 'cell_direction', wraps=reach_practice.cell_direction) as directions,
              patch.object(reach_practice, 'cell_name', wraps=reach_practice.cell_name) as names):
            selected = reach_practice.practice_selection(reach)
        self.assertEqual([(c['hand'], c['sector'], c['band']) for c in selected['cards']],
                         [('left', 6, 1), ('left', 7, 1), ('left', 0, 1)])
        self.assertEqual([args.args for args in directions.call_args_list], [(6, 1), (7, 1), (0, 1)])
        self.assertEqual(names.call_count, 2 * len(selected['cards']))
        self.assertEqual(reach, before)

    def test_invalid_evidence_rejected(self):
        for value in (-1, math.inf, math.nan):
            reach = self.ready(); reach.left.seconds[0][0] = value
            with self.assertRaises(ValueError): practice_cards(reach)
        reach = self.ready(); reach.left.seconds[0][0] = 21
        with self.assertRaises(ValueError): practice_cards(reach)
        reach = self.ready(); reach.bilateral_tracked_seconds = 21
        with self.assertRaises(ValueError): practice_cards(reach)

    def test_readiness_can_be_read_without_card_or_sequence_work(self):
        reach = self.ready()
        reach.right.seconds[1][1] = 3
        before = copy.deepcopy(reach)
        expected = practice_cards(reach)["readiness"]
        with patch.object(reach_practice, "practice_selection",
                          side_effect=AssertionError("readiness selected cards")), \
             patch.object(reach_practice, "_practice_sequence",
                          side_effect=AssertionError("readiness built a drill sequence")):
            self.assertEqual(reach_practice.practice_readiness(reach), expected)
            reach.left.tracked_seconds = math.nan
            with self.assertRaisesRegex(ValueError, "invalid observed reach grid"):
                reach_practice.practice_readiness(reach)
        reach.left.tracked_seconds = before.left.tracked_seconds
        self.assertEqual(reach, before)

    def test_selection_is_the_same_bounded_policy_without_sequence(self):
        for ready in (True, False):
            with self.subTest(ready=ready):
                reach = self.ready()
                reach.right.seconds[1][1] = 3
                if not ready:
                    reach.left.tracked_seconds = 19
                plan = practice_cards(reach)
                with patch.object(reach_practice, "_practice_sequence",
                                  side_effect=AssertionError("selection built a drill sequence")):
                    selected = reach_practice.practice_selection(reach)
                self.assertEqual(selected, {key: value for key, value in plan.items()
                                            if key != "sequence"})

    def test_sequence_revisits_reference_then_explores_gap_and_settles(self):
        reach = self.ready(); reach.right.seconds[1][1] = 3
        before = copy.deepcopy(reach)
        plan = practice_cards(reach)
        sequence = plan["sequence"]
        self.assertEqual(sequence["schema"], "mdojoxr.reachPracticeSequence.v1")
        self.assertEqual(sequence["status"], "suggested")
        self.assertEqual(sequence["pace"], "self-paced")
        self.assertEqual(sequence["totalSuggestedSeconds"], 20)
        steps = sequence["steps"]
        self.assertEqual([s["phase"] for s in steps], ["reference", "explore", "settle"])
        self.assertEqual([s["suggestedSeconds"] for s in steps], [5, 10, 5])
        self.assertEqual([s["sourceCardIndex"] for s in steps], [0, 0, 0])
        reference, explore, settle = steps
        self.assertEqual((reference["hand"], reference["region"]), ("right", "front-right mid"))
        self.assertEqual((explore["hand"], explore["region"]), ("left", "front-left mid"))
        self.assertEqual(explore["bodyFrameDirection"], plan["cards"][0]["bodyFrameDirection"])
        self.assertAlmostEqual(reference["bodyFrameDirection"]["x"],
                               -explore["bodyFrameDirection"]["x"])
        for step in steps[:2]:
            self.assertAlmostEqual(sum(v*v for v in step["bodyFrameDirection"].values()), 1)
            self.assertIn("comfortable", step["prompt"])
        self.assertNotIn("bodyFrameDirection", settle)
        self.assertNotIn("hand", settle)
        self.assertEqual(reach, before)
        self.assertEqual(plan, practice_cards(reach))
        # A UI annotating one projection cannot corrupt the underlying card.
        explore["bodyFrameDirection"]["x"] = 999
        self.assertNotEqual(plan["cards"][0]["bodyFrameDirection"]["x"], 999)

    def test_sequence_is_capped_and_follows_both_hands_card_ranking(self):
        reach = self.ready()
        reach.right.seconds[1][1] = 4
        reach.left.seconds[6][2] = 3
        reach.right.seconds[0][0] = 2
        reach.left.seconds[0][2] = 1
        plan = practice_cards(reach)
        self.assertEqual(len(plan["cards"]), 3)
        sequence = plan["sequence"]
        self.assertEqual(len(sequence["steps"]), 9)
        self.assertEqual(sequence["totalSuggestedSeconds"], 60)
        self.assertEqual(sequence["totalSuggestedSeconds"],
                         sum(s["suggestedSeconds"] for s in sequence["steps"]))
        for i, card in enumerate(plan["cards"]):
            reference, explore, settle = sequence["steps"][3*i:3*i+3]
            self.assertEqual(reference["hand"], card["referenceHand"])
            self.assertEqual(reference["region"], card["referenceRegion"])
            self.assertEqual(explore["hand"], card["hand"])
            self.assertEqual(explore["region"], card["region"])
            self.assertTrue(all(s["sourceCardIndex"] == i for s in (reference, explore, settle)))
            self.assertIn(card["band"], (0, 1, 2))
        self.assertEqual({c["hand"] for c in plan["cards"]}, {"left", "right"})

    def test_sequence_is_withheld_until_evidence_supports_cards(self):
        for reach, expected in ((ReachMap(), "still-sampling"),
                                (self.ready(), "no-mirrored-gap-observed")):
            sequence = practice_cards(reach)["sequence"]
            self.assertEqual(sequence["status"], expected)
            self.assertEqual(sequence["steps"], [])
            self.assertEqual(sequence["totalSuggestedSeconds"], 0)

    def test_sequence_prose_is_optional_and_does_not_credit_observation(self):
        reach = self.ready(); reach.right.seconds[1][1] = 3
        output = io.StringIO()
        with redirect_stdout(output): print_practice_plan(practice_cards(reach))
        prose = output.getvalue()
        self.assertIn("Optional practice sequence", prose)
        self.assertIn("20 suggested seconds", prose)
        self.assertIn("self-paced", prose)
        self.assertLess(prose.index("1. Reference"), prose.index("2. Explore"))
        self.assertLess(prose.index("2. Explore"), prose.index("3. Settle"))
        self.assertIn("Skip any step", prose)
        output = io.StringIO()
        with redirect_stdout(output): print_practice_plan(practice_cards(ReachMap()))
        self.assertNotIn("Optional practice sequence", output.getvalue())

    def test_mixed_recording_withholds_cards_and_sequence_before_policy(self):
        parent = ROOT / "build/contract-reach-practice"
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            path = Path(temp) / "mixed.mdojoxr"
            raw = recording(source=lambda index: int(index > 210))
            path.write_bytes(raw)
            plan = recording_plan(path)
            self.assertEqual(plan["status"], "unavailable")
            self.assertEqual(plan["reason"], "mixed-tracking-sources")
            self.assertEqual(plan["cards"], [])
            self.assertEqual(plan["sequence"]["status"], "unavailable")
            self.assertEqual(plan["sequence"]["steps"], [])
            self.assertEqual(plan["sequence"]["totalSuggestedSeconds"], 0)
            self.assertEqual(plan["recording"]["sourceKinds"], [0, 1])
            self.assertEqual(plan["recording"]["frames"], 421)
            with patch("reach_practice.practice_cards", side_effect=AssertionError("mixed policy")):
                self.assertEqual(recording_plan(path), plan)
            done = subprocess.run([sys.executable, str(ROOT / "tools/reach_practice.py"),
                                   str(path), "--json"], capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            self.assertEqual(json.loads(done.stdout), plan)
            output = io.StringIO()
            with redirect_stdout(output): print_practice_plan(plan)
            self.assertIn("mixed-tracking-sources", output.getvalue())
            self.assertIn("mixed input", output.getvalue())
            self.assertNotIn("Optional practice sequence", output.getvalue())
            self.assertEqual(path.read_bytes(), raw)
            self.assertEqual(list(path.parent.iterdir()), [path])

    def test_homogeneous_sources_keep_drills_and_expose_input_provenance(self):
        parent = ROOT / "build/contract-reach-practice"
        parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            path = Path(temp) / "single.mdojoxr"
            for source in (0, 1, 2, 3):
                with self.subTest(source=source):
                    raw = recording(source=source)
                    path.write_bytes(raw)
                    plan = recording_plan(path)
                    self.assertEqual(plan["status"], "suggested")
                    self.assertEqual(plan["recording"]["sourceKinds"], [source])
                    self.assertEqual(len(plan["sequence"]["steps"]), 3)
                    output = io.StringIO()
                    with redirect_stdout(output): print_practice_plan(plan)
                    self.assertIn("Recording source:", output.getvalue())
                    self.assertIn("live tracking" if source == 0 else "synthetic input",
                                  output.getvalue())
                    self.assertEqual(path.read_bytes(), raw)

    def test_recording_identity_cli_and_incomplete_tail(self):
        parent = ROOT / "build" / "contract-reach-practice"; parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            path = Path(temp) / "empty.mdojoxr"
            original = struct.pack(HEADER_FMT, b"MDOJOXR1", 2, 0, 42, 160, 0x01020304, bytes(24))
            path.write_bytes(original)
            command = [sys.executable, str(ROOT / "tools/reach_practice.py"), str(path), "--json"]
            done = subprocess.run(command, capture_output=True, text=True)
            self.assertEqual(done.returncode, 0, done.stderr)
            plan = json.loads(done.stdout)
            self.assertEqual(plan["schema"], SCHEMA)
            self.assertEqual(plan["readiness"]["blockingGates"], ["left", "right", "bilateral"])
            self.assertEqual(plan["recording"]["sessionId"], 42)
            self.assertEqual(plan["status"], "still-sampling")
            self.assertEqual(path.read_bytes(), original)
            path.write_bytes(original + b"tail")
            with self.assertRaisesRegex(ValueError, "incomplete tail"): recording_plan(path)
            done = subprocess.run(command, capture_output=True, text=True)
            self.assertNotEqual(done.returncode, 0)
            self.assertEqual(done.stdout, "")

    def test_complete_recording_reaches_cards_but_source_gaps_do_not(self):
        parent = ROOT / "build" / "contract-reach-practice"; parent.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=parent) as temp:
            path = Path(temp) / "observed.mdojoxr"
            def recording(step):
                frames = []
                for index in range(421):
                    values = [index, index * step, index * 50_000_000]
                    values += [0,0,0, 0,0,0,1]  # Head at origin, identity quaternion.
                    values += [0,0,0, 0,0,0,1]  # Left resting but tracked.
                    values += [.4,0,-.4, 0,0,0,1]  # Right front-right mid.
                    values += [1,1,1,0] + [0.0]*10
                    frames.append(struct.pack(FRAME_FMT_V1, *values) + bytes(8))
                payload = b"".join(frames); crc = zlib.crc32(payload)
                return (struct.pack(HEADER_FMT,b"MDOJOXR1",2,0,43,160,0x01020304,bytes(24)) +
                        struct.pack(CHUNK_HDR_FMT,b"CHNK",421,0,420*50_000_000,crc,bytes(12)) +
                        payload + struct.pack(CHUNK_FTR_FMT,b"CHND",crc))
            path.write_bytes(recording(.05))
            plan = recording_plan(path)
            self.assertEqual(plan["status"], "suggested")
            self.assertEqual(plan["cards"][0]["region"], "front-left mid")
            self.assertEqual(plan["recording"]["frames"],421)
            path.write_bytes(recording(.2))  # Each interval exceeds observed-continuity gate.
            plan = recording_plan(path)
            self.assertEqual(plan["status"], "still-sampling")
            self.assertEqual(plan["cards"], [])
            self.assertEqual(plan["readiness"]["blockingGates"], ["left", "right", "bilateral"])


if __name__ == "__main__": unittest.main()

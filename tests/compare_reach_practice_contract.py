#!/usr/bin/env python3
"""Read-only follow-up comparison: exposure, source gates and binary integrity."""
import copy
from contextlib import contextmanager, redirect_stdout
import hashlib
import io
import json
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import compare_reach_practice as comparison
import mdojo_session as session_reader
import reach_observation
import recording_identity
import reach_practice
from reach_map import ReachMap
from mdojo_session import HEADER_FMT, FRAME_FMT_V1, CHUNK_HDR_FMT, CHUNK_FTR_FMT


def observed(seconds=20, dwell=0.2, reference=3):
    reach = ReachMap()
    reach.left.tracked_seconds = reach.right.tracked_seconds = seconds
    reach.bilateral_tracked_seconds = 10
    reach.left.seconds[7][1] = dwell
    reach.right.seconds[1][1] = reference
    return reach


def recording(left=(0, 0, 0), source=1, step=.05, session_id=73):
    frames = []
    for index in range(421):
        kind = source(index) if callable(source) else source
        values = [index, index * step, index * 50_000_000]
        values += [0, 0, 0, 0, 0, 0, 1]
        values += [*left, 0, 0, 0, 1]
        values += [.4, 0, -.4, 0, 0, 0, 1]
        values += [1, 1, 1, kind] + [0.0] * 10
        frames.append(struct.pack(FRAME_FMT_V1, *values) + bytes(8))
    payload = b"".join(frames)
    crc = zlib.crc32(payload)
    return (struct.pack(HEADER_FMT, b"MDOJOXR1", 2, 0, session_id, 160, 0x01020304, bytes(24)) +
            struct.pack(CHUNK_HDR_FMT, b"CHNK", 421, 0, 420 * 50_000_000, crc, bytes(12)) +
            payload + struct.pack(CHUNK_FTR_FMT, b"CHND", crc))


@contextmanager
def replacement_during_read(path, replacement):
    """Read real replacement bytes, then restore A before any path recheck."""
    original_read = Path.read_bytes
    original = original_read(path)
    reads = []

    def read(candidate):
        if candidate != path:
            return original_read(candidate)
        reads.append(candidate)
        path.write_bytes(replacement)
        try:
            return original_read(candidate)
        finally:
            path.write_bytes(original)

    with patch.object(Path, "read_bytes", new=read):
        yield reads


class ComparisonContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/contract-compare-reach-practice"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.baseline = Path(self.temp.name) / "baseline.mdojoxr"
        self.current = Path(self.temp.name) / "current.mdojoxr"
        self.baseline.write_bytes(recording())
        self.current.write_bytes(recording(left=(-.4, 0, -.4), session_id=74))

    def tearDown(self):
        self.temp.cleanup()

    def test_verification_deduplicates_only_within_one_barrier(self):
        expected = reach_observation.file_digest(self.baseline)
        checks = [(self.baseline, expected, 'baseline recording changed'),
                  (self.baseline, expected, 'current recording changed')]
        with patch.object(recording_identity, 'file_digest', wraps=recording_identity.file_digest) as digest:
            reach_observation.verify_recording_inputs(iter(checks))
        digest.assert_called_once_with(self.baseline)
        self.baseline.write_bytes(recording(left=(.5, 0, -.5)))
        with self.assertRaisesRegex(session_reader.SessionFormatError, 'baseline recording changed'):
            reach_observation.verify_recording_inputs(checks)

    def test_verification_rejects_conflicting_identities_for_same_path(self):
        expected = reach_observation.file_digest(self.baseline)
        checks = [(self.baseline, expected, 'baseline recording changed'),
                  (self.baseline, 'f' * 64, 'current recording changed')]
        with patch.object(recording_identity, 'file_digest', wraps=recording_identity.file_digest) as digest:
            with self.assertRaisesRegex(session_reader.SessionFormatError, 'current recording changed'):
                reach_observation.verify_recording_inputs(checks)
        digest.assert_called_once_with(self.baseline)

    def test_verification_applies_limits_per_requested_path(self):
        # The current recording's activity budget is not a baseline policy.
        self.baseline.write_bytes(self.baseline.read_bytes() + b'larger baseline payload')
        checks = [(path, recording_identity.file_digest(path), 'recording changed')
                  for path in (self.baseline, self.current)]
        limit = self.current.stat().st_size
        with patch.object(recording_identity, 'file_digest',
                          wraps=recording_identity.file_digest) as digest:
            recording_identity.verify_recording_inputs(checks, max_bytes_by_path={self.current: limit})
        self.assertEqual(digest.call_args_list[0].kwargs, {})
        self.assertEqual(digest.call_args_list[1].kwargs, {'max_bytes': limit})
        with self.assertRaisesRegex(session_reader.SessionFormatError, 'exceeds byte budget'):
            recording_identity.verify_recording_inputs(checks, max_bytes_by_path={self.current: limit - 1})
        for invalid in (-1, True, 1.5):
            with self.subTest(budget=invalid), self.assertRaisesRegex(
                    session_reader.SessionFormatError, 'invalid recording verification byte budget'):
                recording_identity.file_digest(self.current, max_bytes=invalid)

    def test_verification_hashes_distinct_files_and_empty_has_no_io(self):
        checks = [(path, reach_observation.file_digest(path), 'recording changed')
                  for path in (self.baseline, self.current)]
        with patch.object(recording_identity, 'file_digest', wraps=recording_identity.file_digest) as digest:
            reach_observation.verify_recording_inputs(())
            digest.assert_not_called()
            reach_observation.verify_recording_inputs(checks)
        self.assertEqual([call.args[0] for call in digest.call_args_list],
                         [self.baseline, self.current])

    def test_alias_retarget_during_verification_is_not_hidden_by_path_reuse(self):
        alias = self.baseline.parent / 'alias.mdojoxr'
        alias.symlink_to(self.baseline)
        digest = reach_observation.file_digest
        expected = digest(self.baseline)
        def retarget(path):
            value = digest(path)
            if path == self.baseline:
                alias.unlink()
                alias.symlink_to(self.current)
            return value
        with patch.object(recording_identity, 'file_digest', side_effect=retarget) as checked:
            with self.assertRaisesRegex(session_reader.SessionFormatError, 'alias recording changed'):
                reach_observation.verify_recording_inputs([
                    (self.baseline, expected, 'baseline recording changed'),
                    (alias, expected, 'alias recording changed')])
        self.assertEqual([call.args[0] for call in checked.call_args_list], [self.baseline, alias])

    def test_missing_input_does_not_become_a_verified_observation(self):
        missing = self.baseline.parent / 'missing.mdojoxr'
        with self.assertRaises(FileNotFoundError):
            reach_observation.verify_recording_inputs([(missing, 'a' * 64, 'recording changed')])

    def test_more_less_and_same_observed_share(self):
        for dwell, change in ((2, "more-observed"), (.2, "similar-observation"),
                              (.1, "less-observed")):
            result = comparison.compare_maps(observed(), observed(dwell=dwell))
            self.assertEqual(result["status"], "compared")
            followup = result["followups"][0]
            self.assertEqual((followup["hand"], followup["region"]), ("left", "front-left mid"))
            self.assertEqual(followup["observationChange"], change)
            self.assertAlmostEqual(followup["shareChangePercentagePoints"], (dwell - .2) * 5)
            self.assertEqual(followup["current"]["visited"], dwell >= .5)

    def test_longer_exposure_and_raw_visit_do_not_fake_increased_share(self):
        result = comparison.compare_maps(observed(dwell=.4),
                                         observed(seconds=40, dwell=.8, reference=6))
        card = result["followups"][0]
        self.assertFalse(card["baseline"]["visited"])
        self.assertTrue(card["current"]["visited"])
        self.assertEqual(card["observationChange"], "similar-observation")
        self.assertAlmostEqual(card["shareChangePercentagePoints"], 0)

    def test_peer_quieting_does_not_fake_target_exploration(self):
        result = comparison.compare_maps(observed(), observed(reference=0))
        card = result["followups"][0]
        self.assertEqual(card["observationChange"], "similar-observation")
        self.assertGreater(card["baseline"]["normalizedMirroredGap01"], 0)
        self.assertEqual(card["current"]["normalizedMirroredGap01"], 0)

    def test_numerical_band_and_small_change_prose(self):
        tiny = comparison.compare_maps(observed(), observed(dwell=.20001))
        self.assertEqual(tiny["followups"][0]["observationChange"], "similar-observation")
        result = comparison.compare_maps(observed(), observed(dwell=.20004))
        self.assertEqual(result["followups"][0]["observationChange"], "more-observed")
        output = io.StringIO()
        with redirect_stdout(output):
            comparison.print_comparison(result)
        self.assertIn("change=+0.0002 percentage points", output.getvalue())

    def test_readiness_and_no_baseline_suggestions(self):
        for side in ("baseline", "current"):
            maps = {"baseline": observed(), "current": observed()}
            maps[side].bilateral_tracked_seconds = 1.99
            result = comparison.compare_maps(**maps)
            self.assertEqual(result["status"], "still-sampling")
            self.assertEqual(result["followups"], [])
            self.assertEqual(result["readiness"][side]["blockingGates"], ["bilateral"])
        result = comparison.compare_maps(observed(dwell=0, reference=0), observed())
        self.assertEqual(result["status"], "no-baseline-suggestions")
        self.assertEqual(result["followups"], [])

    def test_bounded_order_and_no_map_mutation(self):
        baseline = observed()
        for sector in (0, 1, 2, 6):
            baseline.right.seconds[sector][1] = 1
        current = observed(dwell=1)
        originals = copy.deepcopy((baseline, current))
        first = comparison.compare_maps(baseline, current)
        self.assertEqual(first, comparison.compare_maps(baseline, current))
        self.assertEqual(len(first["followups"]), 3)
        self.assertEqual((baseline, current), originals)

    def test_invalid_grid_is_not_comparison_evidence(self):
        for value in (float("nan"), float("inf"), -1):
            current = observed()
            current.left.seconds[7][1] = value
            with self.assertRaises(ValueError):
                comparison.compare_maps(observed(), current)

    def test_comparison_does_not_build_practice_sequences(self):
        with patch.object(reach_practice, "_practice_sequence",
                          side_effect=AssertionError("comparison constructed unused drill sequence")):
            result = comparison.compare_maps(observed(), observed(dwell=2))
        self.assertEqual(result["status"], "compared")
        self.assertEqual(result["followups"][0]["observationChange"], "more-observed")

    def test_comparison_selects_only_baseline_cards(self):
        baseline, current = observed(), observed(dwell=2)
        with patch.object(comparison, "practice_selection",
                          wraps=reach_practice.practice_selection) as select:
            result = comparison.compare_maps(baseline, current)
        select.assert_called_once_with(baseline)
        self.assertEqual(result["readiness"]["current"], reach_practice.practice_readiness(current))

    def test_partial_peer_gets_readiness_validation_without_selection(self):
        recording_facts = {"sourceKinds": [1]}
        peer = observed()
        with patch.object(comparison, "practice_selection",
                          side_effect=AssertionError("partial comparison selected cards")), \
             patch.object(reach_practice, "_practice_sequence",
                          side_effect=AssertionError("partial comparison constructed drill sequence")):
            for partial_first in (False, True):
                observations = ((None, recording_facts), (peer, recording_facts))
                if not partial_first:
                    observations = tuple(reversed(observations))
                result = comparison.compare_observations(*observations)
                self.assertEqual(result["reason"], "incomplete-recording-tail")
                self.assertEqual(result["followups"], [])
                complete = "current" if partial_first else "baseline"
                self.assertEqual(result["readiness"][complete]["status"], "ready")
            peer.left.seconds[7][1] = math.nan
            with self.assertRaisesRegex(ValueError, "invalid observed reach grid"):
                comparison.compare_observations((None, recording_facts), (peer, recording_facts))

    def test_recording_binding_single_reads_and_new_feature(self):
        with patch.object(reach_observation, "read_session", wraps=reach_observation.read_session) as reader:
            result = comparison.compare_recordings(self.baseline, self.current)
        self.assertEqual(reader.call_count, 2)
        self.assertEqual(result["schema"], comparison.SCHEMA)
        self.assertEqual(result["followups"][0]["observationChange"], "more-observed")
        self.assertAlmostEqual(result["followups"][0]["current"]["share01"], 1)
        for name, path in (("baseline", self.baseline), ("current", self.current)):
            receipt = result["recordings"][name]
            self.assertEqual(receipt["sha256"], hashlib.sha256(path.read_bytes()).hexdigest())
            self.assertEqual(receipt["frames"], 421)
            self.assertEqual(receipt["sourceKinds"], [1])

    def test_input_digest_is_opt_in_and_covers_partial_tail(self):
        original = self.baseline.read_bytes()
        for tail in (b"", b"tail"):
            data = original + tail
            self.baseline.write_bytes(data)
            expected = hashlib.sha256(data).hexdigest()
            with self.subTest(tail=tail):
                with patch.object(session_reader.hashlib, "sha256",
                                  side_effect=AssertionError("ordinary reader requested a digest")):
                    legacy = session_reader.read_session(self.baseline)
                self.assertIsNone(legacy.input_sha256)
                for budget in (None, len(data)):
                    with patch.object(session_reader.hashlib, "sha256", wraps=hashlib.sha256) as digest:
                        bound = session_reader.read_session(self.baseline, max_bytes=budget,
                                                           include_input_digest=True)
                    digest.assert_called_once_with(data)
                    self.assertEqual(bound.input_sha256, expected)
                    self.assertEqual((bound.header, bound.chunks, bound.frames, bound.dropped_tail, bound.notes),
                                     (legacy.header, legacy.chunks, legacy.frames, legacy.dropped_tail, legacy.notes))
                self.assertEqual(bound.dropped_tail, bool(tail))
                self.assertEqual(self.baseline.read_bytes(), data)

    def test_invalid_input_cannot_reach_digest_or_observation(self):
        original = self.baseline.read_bytes()
        corrupt = bytearray(original)
        corrupt[-5] ^= 1
        for data, budget in ((corrupt, len(corrupt)), (original, len(original) - 1)):
            self.baseline.write_bytes(data)
            with self.subTest(budget=budget), \
                 patch.object(session_reader.hashlib, "sha256",
                              side_effect=AssertionError("rejected input reached digest")):
                with self.assertRaises(session_reader.SessionFormatError):
                    session_reader.read_session(self.baseline, max_bytes=budget,
                                                include_input_digest=True)
            self.assertEqual(self.baseline.read_bytes(), data)
        self.baseline.write_bytes(original)
        legacy = session_reader.read_session(self.baseline)
        with patch.object(reach_observation, "build_reach_map_from_frames",
                          side_effect=AssertionError("unbound input reached projection")):
            with self.assertRaisesRegex(ValueError, "input identity unavailable"):
                reach_observation.session_observation(legacy, self.baseline)

    def test_replace_restore_cannot_bind_other_bytes_in_either_lane(self):
        before = {p: p.read_bytes() for p in self.baseline.parent.iterdir()}
        for path, session_id in ((self.baseline, 73), (self.current, 74)):
            replacement = recording(left=(.4, 0, -.4), session_id=session_id)
            self.assertEqual(len(replacement), len(before[path]))
            self.assertNotEqual(replacement, before[path])
            with self.subTest(path=path), replacement_during_read(path, replacement) as reads:
                with self.assertRaisesRegex(ValueError, "recording changed during comparison"):
                    comparison.compare_recordings(self.baseline, self.current)
                self.assertEqual(reads, [path])
            self.assertEqual(before, {p: p.read_bytes() for p in self.baseline.parent.iterdir()})

    def test_self_comparison_and_alias_share_one_validated_observation(self):
        alias = self.baseline.parent / "alias.mdojoxr"
        alias.symlink_to(self.baseline)
        for current in (self.baseline, alias):
            with patch.object(reach_observation, "read_session", wraps=reach_observation.read_session) as reader, \
                 patch.object(reach_observation, "build_reach_map_from_frames", wraps=reach_observation.build_reach_map_from_frames) as build, \
                 patch.object(recording_identity, "file_digest", wraps=recording_identity.file_digest) as digest:
                result = comparison.compare_recordings(self.baseline, current)
            self.assertEqual(reader.call_count, 1)
            self.assertEqual(build.call_count, 1)
            # Identical requested paths share one final hash; distinct aliases
            # still revalidate independently even when admission reused a map.
            self.assertEqual(digest.call_count, 1 if current == self.baseline else 2)
            self.assertEqual(result["recordings"]["current"]["path"], str(current))
            self.assertTrue(result["followups"])
            self.assertTrue(all(f["observationChange"] == "similar-observation"
                                for f in result["followups"]))

    def test_retargeted_alias_is_checked_before_publication_in_either_lane(self):
        alias = self.baseline.parent / "alias.mdojoxr"
        original_compare = comparison.compare_observations
        def retarget(*observations):
            result = original_compare(*observations)
            alias.unlink()
            alias.symlink_to(self.current)
            return result
        for lane in ("baseline", "current"):
            if alias.is_symlink():
                alias.unlink()
            alias.symlink_to(self.baseline)
            paths = (alias, self.baseline) if lane == "baseline" else (self.baseline, alias)
            with patch.object(comparison, "compare_observations", side_effect=retarget):
                with self.assertRaisesRegex(ValueError, "changed during comparison"):
                    comparison.compare_recordings(*paths)

    def test_different_and_mixed_sources_withhold_followups(self):
        for source, reason in ((2, "different-tracking-sources"),
                               (lambda index: int(index > 210), "mixed-tracking-sources")):
            self.current.write_bytes(recording(source=source))
            result = comparison.compare_recordings(self.baseline, self.current)
            self.assertEqual(result["status"], "unavailable")
            self.assertEqual(result["reason"], reason)
            self.assertEqual(result["followups"], [])
        # Equal mixtures still cannot establish comparable source exposure.
        self.baseline.write_bytes(self.current.read_bytes())
        self.assertEqual(comparison.compare_recordings(self.baseline, self.current)["reason"],
                         "mixed-tracking-sources")

    def test_long_gaps_withhold_comparison(self):
        self.current.write_bytes(recording(step=.2))
        result = comparison.compare_recordings(self.baseline, self.current)
        self.assertEqual(result["status"], "still-sampling")
        self.assertEqual(result["followups"], [])
        self.assertEqual(result["readiness"]["current"]["blockingGates"], ["left", "right", "bilateral"])

    def test_incomplete_corrupt_and_changed_inputs_rejected(self):
        original = self.baseline.read_bytes()
        self.baseline.write_bytes(original + b"tail")
        with self.assertRaisesRegex(ValueError, "incomplete tail"):
            comparison.compare_recordings(self.baseline, self.current)
        broken = bytearray(original)
        broken[-5] ^= 1
        self.baseline.write_bytes(broken)
        with self.assertRaises(comparison.SessionFormatError):
            comparison.compare_recordings(self.baseline, self.current)
        self.baseline.write_bytes(original)
        # A baseline edit during CURRENT analysis must also be caught.
        original_build = reach_observation.build_reach_map_from_frames
        calls = 0
        def mutate_during_current(frames):
            nonlocal calls
            calls += 1
            reach = original_build(frames)
            if calls == 2:
                self.baseline.write_bytes(original + b"changed")
            return reach
        with patch.object(reach_observation, "build_reach_map_from_frames", side_effect=mutate_during_current):
            with self.assertRaisesRegex(ValueError, "changed during comparison"):
                comparison.compare_recordings(self.baseline, self.current)

    def test_cli_prose_json_and_origin_artifacts_unchanged(self):
        sidecar = self.baseline.with_suffix(".context.json")
        sidecar.write_text('{"untrusted": "must not drive comparison"}')
        before = {p.name: p.read_bytes() for p in self.baseline.parent.iterdir()}
        command = [sys.executable, str(ROOT / "tools/compare_reach_practice.py"),
                   str(self.baseline), str(self.current)]
        prose = subprocess.run(command, text=True, capture_output=True)
        data = subprocess.run([*command, "--json"], text=True, capture_output=True)
        self.assertEqual(prose.returncode, 0, prose.stderr)
        self.assertEqual(data.returncode, 0, data.stderr)
        self.assertIn("larger share", prose.stdout)
        self.assertIn("observed share", prose.stdout)
        self.assertIn("source=mock-saber", prose.stdout)
        self.assertEqual(json.loads(data.stdout), comparison.compare_recordings(self.baseline, self.current))
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.baseline.parent.iterdir()})
        self.current.write_bytes(self.current.read_bytes() + b"tail")
        failed = subprocess.run([*command, "--json"], text=True, capture_output=True)
        self.assertNotEqual(failed.returncode, 0)
        self.assertEqual(failed.stdout, "")

    def test_shortfall_prose_uses_existing_observation_gates(self):
        short = observed()
        short.bilateral_tracked_seconds = 1.99
        result = comparison.compare_maps(observed(), short)
        output = io.StringIO()
        with redirect_stdout(output):
            comparison.print_comparison(result)
        self.assertIn("current: bilateral needs", output.getvalue())
        self.assertNotIn("baseline: bilateral needs", output.getvalue())

    def test_svg_normalized_bars_bearing_metadata_and_immutability(self):
        result = comparison.compare_maps(observed(), observed(seconds=40, dwell=4, reference=6))
        original = copy.deepcopy(result)
        drawing = ET.fromstring(comparison.comparison_svg(result))
        ns = {"s": "http://www.w3.org/2000/svg"}
        self.assertEqual(json.loads(drawing.find("s:metadata", ns).text), result)
        bars = {r.get("data-series"): float(r.get("width")) for r in
                drawing.findall(".//s:rect[@data-series]", ns)}
        self.assertEqual(bars, {"baseline": 7.0, "current": 70.0})  # 1% vs 10% of one 700px scale.
        bearing = drawing.find(".//s:line[@data-bearing]", ns)
        self.assertLess(float(bearing.get("x2")), float(bearing.get("x1")))
        self.assertLess(float(bearing.get("y2")), float(bearing.get("y1")))
        text = " ".join(drawing.itertext())
        self.assertIn("4.00s / 40.00s observed", text)
        self.assertIn("unbound map projection", text)
        self.assertIn("not technique, ability or health grades", text)
        self.assertEqual(result, original)

    def test_svg_source_bound_identity_and_xml_escaping(self):
        result = comparison.compare_recordings(self.baseline, self.current)
        result["recordings"]["baseline"]["path"] = '<script>&"\x01\uffff\udcff.mdojoxr'
        svg = comparison.comparison_svg(result)
        drawing = ET.fromstring(svg)
        ns = {"s": "http://www.w3.org/2000/svg"}
        self.assertEqual(json.loads(drawing.find("s:metadata", ns).text), result)
        self.assertEqual(drawing.findall(".//s:script", ns), [])
        self.assertIn("source: mock-saber", " ".join(drawing.itertext()))
        self.assertIn(result["recordings"]["baseline"]["sha256"], svg)
        self.assertNotIn("<script>", svg)
        self.assertEqual(drawing.findall(".//s:image", ns), [])

    def test_svg_withholds_bars_for_sampling_incompatible_and_empty_inputs(self):
        short = observed(); short.bilateral_tracked_seconds = 1.99
        results = [comparison.compare_maps(observed(), short),
                   comparison.compare_maps(observed(dwell=0, reference=0), observed())]
        self.current.write_bytes(recording(source=2))
        results.append(comparison.compare_recordings(self.baseline, self.current))
        for result in results:
            drawing = ET.fromstring(comparison.comparison_svg(result))
            self.assertEqual(drawing.findall(".//{http://www.w3.org/2000/svg}rect[@data-series]"), [])
            self.assertIn(result["status"], " ".join(drawing.itertext()))
        self.assertIn("bilateral needs", comparison.comparison_svg(results[0]))
        self.assertIn("different-tracking-sources", comparison.comparison_svg(results[2]))

    def test_svg_panel_cap_and_numeric_fail_closed(self):
        baseline = observed()
        for sector in (0, 1, 2, 6): baseline.right.seconds[sector][1] = 1
        result = comparison.compare_maps(baseline, observed(dwell=1))
        svg = comparison.comparison_svg(result)
        drawing = ET.fromstring(svg)
        bars = drawing.findall(".//{http://www.w3.org/2000/svg}rect[@data-series]")
        self.assertEqual(len(bars), 6)
        self.assertLess(len(svg), 20000)
        result["followups"].append(copy.deepcopy(result["followups"][0]))
        with self.assertRaisesRegex(ValueError, "bounded practice-card"):
            comparison.comparison_svg(result)
        for value in (float("nan"), float("inf"), -1, 2):
            result = comparison.compare_maps(observed(), observed())
            result["followups"][0]["current"]["share01"] = value
            with self.assertRaises(ValueError): comparison.comparison_svg(result)
        result = comparison.compare_maps(observed(), observed())
        result["followups"][0]["bodyFrameDirection"]["x"] = 2
        with self.assertRaisesRegex(ValueError, "bearing"):
            comparison.comparison_svg(result)

    def test_svg_cli_complete_output_read_only_and_bad_inputs_emit_nothing(self):
        before = {p.name: p.read_bytes() for p in self.baseline.parent.iterdir()}
        command = [sys.executable, str(ROOT / "tools/compare_reach_practice.py"),
                   str(self.baseline), str(self.current), "--svg"]
        completed = subprocess.run(command, text=True, capture_output=True)
        self.assertEqual(completed.returncode, 0, completed.stderr)
        drawing = ET.fromstring(completed.stdout)
        data = json.loads(drawing.find("{http://www.w3.org/2000/svg}metadata").text)
        self.assertEqual(data, comparison.compare_recordings(self.baseline, self.current))
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.baseline.parent.iterdir()})
        exclusive = subprocess.run([*command, "--json"], text=True, capture_output=True)
        self.assertNotEqual(exclusive.returncode, 0)
        self.assertEqual(exclusive.stdout, "")
        self.current.write_bytes(self.current.read_bytes() + b"tail")
        failed = subprocess.run(command, text=True, capture_output=True)
        self.assertNotEqual(failed.returncode, 0)
        self.assertEqual(failed.stdout, "")


if __name__ == "__main__":
    unittest.main()

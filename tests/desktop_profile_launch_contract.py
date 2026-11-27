#!/usr/bin/env python3
"""Fresh desktop launch agreement using real validators and tiny report producers."""
from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
import io
import json
import hashlib
import os
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import run_desktop_demo_profile as runner
import gfx_profile_evidence_contract as fixtures
import room03b2_evidence_contract as room_fixtures
import quest_room03b2 as room_validator

WORKLOADS = {
    "basic-demo": "scripted-desktop-basic-demo-v3-source-time",
    "off": "existing-session-no-scripted-route",
    "benchmark": "scripted-desktop-benchmark-v1-fixed-60hz-input",
}
SCENES = {"room01": "room01", "room01s": "room01s",
          "forest": "forest-lichtung", "astra": "forest-astra"}


@unittest.skipUnless(os.name == "posix", "POSIX executable fixture producer")
class DesktopProfileLaunchContract(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.EvidenceContract()
        self.fixture.setUp()
        self.addCleanup(self.fixture.tearDown)
        self.base = self.fixture.base
        self.case = 0

    def profile(self, preset="desktop-high", sequence="basic-demo", room="room01"):
        doc = deepcopy(self.fixture.profile)
        profile, detail = preset.split("-")
        doc["workloadControl"] = WORKLOADS[sequence]
        doc["stageSamples"] = 900
        doc["metrics"]["stagesMs"] = fixtures.STAGES_MS.copy()
        doc["metadata"].update(platform="desktop-wsi", graphicsProfile=profile,
                               graphicsDetail=detail, scene={
            "room": SCENES[room], "recipe": None, "adoption": {
                "effectiveRoom": SCENES[room], "roomAdopted": True,
                "petalsAdopted": False, "petalsDrawEligible": False,
                "blossomsAdopted": False, "blossomsDrawEligible": False}})
        return doc

    def producer(self, doc):
        self.case += 1
        case = self.base / str(self.case)
        case.mkdir()
        source = case / "input.json"
        source.write_text(json.dumps(doc, allow_nan=False))
        binary = case / "fixture-app"
        binary.write_text(
            f"#!{sys.executable}\nfrom pathlib import Path\nimport sys\n"
            "report = next(arg.split('=', 1)[1] for arg in sys.argv if arg.startswith('--gfx-profile-report='))\n"
            f"Path(report).write_bytes(Path({str(source)!r}).read_bytes())\n")
        binary.chmod(0o700)
        return case, binary

    def run_profile(self, doc, preset="desktop-high", sequence="basic-demo", room="room01",
                    recorded=False):
        runner.validate_profile(doc)  # Mismatch fixtures must be structurally valid.
        case, binary = self.producer(doc)
        suffix = "-recorded" if recorded else ""
        self.run_dir = case / "runs" / (preset + "-" + sequence + suffix)
        completed = runner.run_live_preset(binary, case / "runs", preset, sequence, 1100, 0,
                                            room, timeout_seconds=3, record_interactions=recorded)
        return completed.report_path

    def receipt(self):
        return json.loads((self.run_dir / "launch.json").read_text())

    def test_complete_valid_reports_with_wrong_launch_identity_fail(self):
        changes = [("platform", "test-wsi"), ("graphicsProfile", "mobile"),
                   ("graphicsDetail", "low"), ("room", "room01s"),
                   ("workloadControl", WORKLOADS["off"])]
        for key, value in changes:
            with self.subTest(field=key):
                doc = self.profile()
                if key == "room":
                    doc["metadata"]["scene"] = self.profile(room=value)["metadata"]["scene"]
                elif key == "workloadControl":
                    doc[key] = value
                else:
                    doc["metadata"][key] = value
                with self.assertRaisesRegex(ValueError, "live profile.*mismatch"):
                    self.run_profile(doc)
                receipt = self.receipt()
                self.assertEqual(receipt["status"], "failed")
                self.assertEqual(receipt["exitCode"], 0)
                self.assertIn("mismatch", receipt["failure"])

    def test_all_presets_sequences_and_room_aliases_match(self):
        for preset in runner.PRESET_ARGS:
            for sequence in WORKLOADS:
                for room in SCENES:
                    with self.subTest(preset=preset, sequence=sequence, room=room):
                        self.run_profile(self.profile(preset, sequence, room), preset, sequence, room)
                        self.assertEqual(self.receipt()["status"], "completed")

    def test_fresh_run_requires_known_requested_scene(self):
        for scene in (None, {}, {"room": None}):
            with self.subTest(scene=scene):
                doc = self.profile()
                doc["metadata"]["scene"] = scene
                with self.assertRaisesRegex(ValueError, "live profile.*room.*mismatch"):
                    self.run_profile(doc)
                self.assertEqual(self.receipt()["status"], "failed")

    def test_flow_uri_binds_native_adoption_and_rejects_mismatches(self):
        uri = room_validator.ROOM05C_URI
        facts = room_fixtures.facts_fixture('high', sky=False)
        facts['uri'] = facts['requestedUri'] = uri
        facts['intentSha256'] = hashlib.sha256(uri.encode()).hexdigest()
        insert = deepcopy(facts['domains'][2])
        insert.update(id='flow-inserts', contentSha256=hashlib.sha256(b'flow-inserts').hexdigest(), realization=None)
        facts['domains'].append(insert)
        facts['cpu']['uniqueTriangles'] += insert['uniqueTriangles']
        facts['cpu']['expandedTriangles'] += insert['expandedTriangles']
        facts['cpu']['uniquePreparedTextureBytes'] += insert['textureBytes']
        facts['outputSha256'] = room_fixtures.composition_digest(facts)
        scene = {'room': 'room05c', 'recipe': {'schema': room_validator.ROOM05C_SCHEMA,
                 'uri': uri, 'requestedUri': uri, 'tier': 'high',
                 'floor': 'owned-procedural2b2-court-v1'}, 'adoption': {
                 'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
                 'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room05c',
                 'requestedProceduralUri': uri, 'procedural2b': facts}}
        doc = self.profile(sequence='benchmark')
        doc['metadata'].update(scene=scene, roomState='procedural-requested')
        self.run_profile(doc, sequence='benchmark', room=uri)
        self.assertIn('--test-window=quiet', self.receipt()['command'])
        self.assertIn('--room=' + uri, self.receipt()['command'])
        with self.assertRaises(ValueError):
            self.run_profile(doc, sequence='benchmark', room=uri.replace('seed=42', 'seed=43'))
        self.assertEqual(self.receipt()['status'], 'failed')
        for invalid in ('room05c', 'room05b', uri.replace('&tier=high', ''), uri + '&seed=1'):
            with self.subTest(uri=invalid), self.assertRaises(ValueError):
                runner.validate_live_room(invalid)

    def test_flowbridge_uri_binds_native_adoption(self):
        uri = room_validator.ROOM05B_URI
        facts = room_fixtures.facts_fixture('high', sky=False)
        facts['uri'] = facts['requestedUri'] = uri
        facts['intentSha256'] = hashlib.sha256(uri.encode()).hexdigest()
        insert = facts['domains'][2]
        insert.update(id='flow-inserts', contentSha256=hashlib.sha256(b'flow-inserts').hexdigest(), realization=None)
        facts['outputSha256'] = room_fixtures.composition_digest(facts)
        scene = {'room': 'room05b', 'recipe': {'schema': room_validator.ROOM05B_SCHEMA,
                 'uri': uri, 'requestedUri': uri, 'tier': 'high',
                 'floor': 'owned-procedural2b2-court-v1'}, 'adoption': {
                 'roomAdopted': True, 'petalsAdopted': False, 'petalsDrawEligible': False,
                 'blossomsAdopted': False, 'blossomsDrawEligible': False, 'effectiveRoom': 'room05b',
                 'requestedProceduralUri': uri, 'procedural2b': facts}}
        doc = self.profile(sequence='benchmark')
        doc['metadata'].update(scene=scene, roomState='procedural-requested')
        self.run_profile(doc, sequence='benchmark', room=uri)
        self.assertIn('--room=' + uri, self.receipt()['command'])
        with self.assertRaises(ValueError):
            self.run_profile(doc, sequence='benchmark', room=uri.replace('seed=42', 'seed=43'))

    def test_child_timeout_is_bounded_before_launch(self):
        with self.assertRaisesRegex(ValueError, '170'):
            runner.run_live_preset(Path('missing'), self.base, 'desktop-high', 'benchmark',
                                   1300, 0, timeout_seconds=171)

    def test_gpu_pass_timing_requires_explicit_opt_in_and_complete_cohort(self):
        doc = self.profile(sequence='benchmark')
        doc['graphPassTiming'] = fixtures.EvidenceContract.graph_pass_timing()
        case, binary = self.producer(doc)
        with binary.open('a') as stream:
            stream.write("\nimport os\nassert os.environ.get('MGFX_GPU_TIMING') == '1'\n")
        result = runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'benchmark',
                                        1300, 0, timeout_seconds=3, gpu_pass_timing=True)
        launch = json.loads((case / 'runs/desktop-high-benchmark/launch.json').read_text())
        self.assertTrue(launch['gpuPassTimingRequested'])
        self.assertEqual(result.summary['graphPassTiming']['knownSamples'], 900)
        self.assertEqual(launch['status'], 'completed')
        for block in (None, fixtures.EvidenceContract.graph_pass_timing(899),
                      fixtures.EvidenceContract.graph_pass_timing(0)):
            failed = self.profile(sequence='benchmark')
            if block is not None:
                failed['graphPassTiming'] = block
            case, binary = self.producer(failed)
            with self.subTest(block=block), self.assertRaisesRegex(ValueError, 'unavailable or incomplete'):
                runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'benchmark',
                                       1300, 0, timeout_seconds=3, gpu_pass_timing=True)
            launch = json.loads((case / 'runs/desktop-high-benchmark/launch.json').read_text())
            self.assertEqual(launch['status'], 'failed')
            self.assertTrue(launch['gpuPassTimingRequested'])

    def test_gpu_pass_timing_not_inherited_or_silently_emitted(self):
        doc = self.profile(sequence='benchmark')
        case, binary = self.producer(doc)
        with binary.open('a') as stream:
            stream.write("\nimport os\nassert 'MGFX_GPU_TIMING' not in os.environ\n")
        with patch.dict(os.environ, {'MGFX_GPU_TIMING': '1'}):
            result = runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'benchmark',
                                            1300, 0, timeout_seconds=3)
        self.assertNotIn('graphPassTiming', result.summary)
        launch = json.loads((case / 'runs/desktop-high-benchmark/launch.json').read_text())
        self.assertFalse(launch['gpuPassTimingRequested'])
        doc['graphPassTiming'] = fixtures.EvidenceContract.graph_pass_timing()
        case, binary = self.producer(doc)
        with self.assertRaisesRegex(ValueError, 'without an explicit request'):
            runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'benchmark',
                                   1300, 0, timeout_seconds=3)
        launch = json.loads((case / 'runs/desktop-high-benchmark/launch.json').read_text())
        self.assertEqual(launch['status'], 'failed')

    def test_cpu_timing_receipt_scope_validation(self):
        doc = dict(schema='mdojoxr.desktop-mesh-recorded-command-counts.v1',
                   scope='current-renderer-generation-including-shadow-and-view-passes',
                   deviceGeneration=1, qualityGeneration=1, directCalls=3,
                   indirectCalls=2, indirectPackets=8, limits='recorded CPU commands')
        runner.validate_mesh_command_receipt(doc)
        for changes in ({'scope': 'gpu'}, {'directCalls': True}, {'qualityGeneration': 0}):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                runner.validate_mesh_command_receipt({**doc, **changes})

    def test_cpu_timing_launch_binds_current_generation_receipt(self):
        doc = self.profile(sequence='benchmark')
        doc['metadata']['cpuTimingEnabled'] = True
        case, binary = self.producer(doc)
        counts = dict(schema='mdojoxr.desktop-mesh-recorded-command-counts.v1',
                      scope='current-renderer-generation-including-shadow-and-view-passes',
                      deviceGeneration=1, qualityGeneration=1, directCalls=3,
                      indirectCalls=2, indirectPackets=8, limits='recorded CPU commands')
        with binary.open('a') as stream:
            stream.write("\nimport os\nassert os.environ.get('MGFX_FRAME_TIMING') == '1'\n")
            stream.write(f"Path(report + '.mesh-commands.json').write_text({json.dumps(json.dumps(counts))})\n")
        runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'benchmark', 1300, 0,
                               timeout_seconds=3, cpu_timing=True)
        launch = json.loads((case / 'runs/desktop-high-benchmark/launch.json').read_text())
        self.assertTrue(launch['cpuTimingRequested'])
        self.assertEqual(launch['meshCommands']['path'], 'profile.json.mesh-commands.json')

    def test_valid_old_basic_route_is_rejected_for_fresh_run(self):
        for workload in ("scripted-desktop-basic-demo-v1", "scripted-desktop-basic-demo-v2-source-time"):
            with self.subTest(workload=workload):
                doc = self.profile()
                doc["workloadControl"] = workload
                with self.assertRaisesRegex(ValueError, "live profile.*workloadControl.*mismatch"):
                    self.run_profile(doc)

    def test_benchmark_sample_completeness_is_independent(self):
        doc = self.profile(sequence="benchmark")
        doc.update(status="incomplete", measurementObserved=1, available=1,
                   lastObservedSubmission=181, stageSamples=1)
        with self.assertRaisesRegex(ValueError, "complete GPU and stage"):
            self.run_profile(doc, sequence="benchmark")
        self.assertEqual(self.receipt()["status"], "failed")
        doc = self.profile(sequence="benchmark")
        doc["workloadControl"] = WORKLOADS["basic-demo"]
        with self.assertRaisesRegex(ValueError, "live profile.*workloadControl.*mismatch"):
            self.run_profile(doc, sequence="benchmark")

    def test_benchmark_capture_is_rejected_before_launch(self):
        case, binary = self.producer(self.profile(sequence='benchmark'))
        with self.assertRaisesRegex(ValueError, 'benchmark capture is unsupported'):
            runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'benchmark',
                                   1100, 181, timeout_seconds=3)
        self.assertFalse((case / 'runs').exists())
        # The existing Basic-demo screenshot path remains independently available.
        case, binary = self.producer(self.profile(sequence='basic-demo'))
        runner.run_live_preset(binary, case / 'runs', 'desktop-high', 'basic-demo',
                               1100, 60, timeout_seconds=3)
        receipt = json.loads((case / 'runs/desktop-high-basic-demo/launch.json').read_text())
        self.assertIn('--screenshot=60', receipt['command'])

    def test_matching_partial_and_unavailable_diagnostics_remain_readable(self):
        doc = self.profile()
        doc.update(status="incomplete", measurementObserved=1, available=1,
                   lastObservedSubmission=181, stageSamples=1)
        self.run_profile(doc)
        self.assertEqual(self.receipt()["profileStatus"], "incomplete")
        doc = self.profile()
        doc.update(status="unavailable", facility="unsupported", warmupObserved=0,
                   measurementObserved=0, available=0, firstMeasuredSubmission=0,
                   lastObservedSubmission=0, stageSamples=0, metrics=None, identity=None)
        self.run_profile(doc)
        self.assertEqual(self.receipt()["profileStatus"], "unavailable")

    def test_normal_fallback_keeps_requested_and_effective_facts_separate(self):
        doc = self.profile(room="room01s")
        doc["metadata"]["roomState"] = "fallback"
        doc["metadata"]["scene"]["adoption"].update(roomAdopted=False, effectiveRoom="procedural-shell")
        path = self.run_profile(doc, room="room01s")
        scene = runner.summarize_profile(path)["scene"]
        self.assertEqual(scene, doc["metadata"]["scene"])
        self.assertFalse(scene["adoption"]["roomAdopted"])

    def test_recorded_artifact_gates_are_not_replaced_by_profile_agreement(self):
        with self.assertRaisesRegex(ValueError, "recorded interaction requirements failed"):
            self.run_profile(self.profile(), recorded=True)
        receipt = self.receipt()
        self.assertEqual(receipt["status"], "failed")
        self.assertFalse(receipt["interaction"]["passed"])
        interaction = json.loads((self.run_dir / "interaction.json").read_text())
        self.assertIn("oneRecording", interaction["failedChecks"])

    def test_live_acceptance_reuses_one_validated_read(self):
        with patch.object(runner, "load", wraps=runner.load) as load:
            self.run_profile(self.profile())
        self.assertEqual(load.call_count, 1)

    def test_live_cli_keeps_accepted_summary_after_report_replacement(self):
        accepted = self.profile()
        replacement = self.profile(preset="mobile-high", room="room01s", sequence="off")
        replacement["metrics"].update(averageMs=8, p50Ms=8, p95Ms=8, p99Ms=8, maxMs=8)
        runner.validate_profile(replacement)
        case, binary = self.producer(accepted)
        output = case / "summary.json"
        real_launch = runner.run_live_preset
        changed_paths = []

        def launch_then_replace(*args, **kwargs):
            result = real_launch(*args, **kwargs)
            path = result.report_path
            path.write_text(json.dumps(replacement))
            changed_paths.append(path)
            return result

        with patch.object(runner, "run_live_preset", side_effect=launch_then_replace), \
             redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            code = runner.main(["--binary", str(binary), "--out-dir", str(case / "runs"),
                                "--presets", "desktop-high", "--json-out", str(output)])
        self.assertEqual(code, 0)
        summary = json.loads(output.read_text())["runs"][0]
        self.assertEqual(summary["graphicsProfile"], "desktop")
        self.assertEqual(summary["scene"]["room"], "room01")
        self.assertEqual(summary["workloadControl"], WORKLOADS["basic-demo"])
        self.assertEqual(summary["metrics"]["averageMs"], accepted["metrics"]["averageMs"])
        self.assertEqual(json.loads(changed_paths[0].read_text()), replacement)

    def test_live_cli_reads_each_preset_once_and_keeps_cohorts_separate(self):
        case, binary = self.producer(self.profile())
        low = case / "low.json"
        low.write_text(json.dumps(self.profile(preset="desktop-low")))
        binary.write_text(
            f"#!{sys.executable}\nfrom pathlib import Path\nimport sys\n"
            "report = next(arg.split('=', 1)[1] for arg in sys.argv if arg.startswith('--gfx-profile-report='))\n"
            f"source = {str(case / 'input.json')!r} if '--graphics-detail=high' in sys.argv else {str(low)!r}\n"
            "Path(report).write_bytes(Path(source).read_bytes())\n")
        output = case / "summary.json"
        with patch.object(runner, "load", wraps=runner.load) as load, \
             redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()):
            code = runner.main(["--binary", str(binary), "--out-dir", str(case / "runs"),
                                "--presets", "desktop-high,desktop-low", "--json-out", str(output)])
        self.assertEqual(code, 0)
        summaries = json.loads(output.read_text())["runs"]
        self.assertEqual([summary["graphicsDetail"] for summary in summaries], ["high", "low"])
        self.assertNotEqual(summaries[0]["file"], summaries[1]["file"])
        self.assertEqual(load.call_count, 2)

    def test_recorded_cli_retains_assessment_hash_gate(self):
        for tampered in (False, True):
            with self.subTest(tampered=tampered):
                case, binary = self.producer(self.profile())
                profile_path = case / "profile.json"
                profile_path.write_bytes((case / "input.json").read_bytes())
                completed = runner.LiveProfileResult(profile_path, runner.summarize_profile(profile_path))
                interaction_path = case / "interaction.json"
                interaction_path.write_text(json.dumps({"passed": True}))
                binding = {"path": interaction_path.name, "sha256": runner.digest(interaction_path),
                           "passed": True}
                (case / "launch.json").write_text(json.dumps({"interaction": binding}))
                if tampered:
                    interaction_path.write_text(json.dumps({"passed": False}))
                output = case / "summary.json"
                with patch.object(runner, "run_live_preset", return_value=completed), \
                     redirect_stdout(io.StringIO()), redirect_stderr(io.StringIO()) as errors:
                    code = runner.main(["--binary", str(binary), "--presets", "desktop-high",
                                        "--record-interactions", "--json-out", str(output)])
                if tampered:
                    self.assertEqual(code, 2)
                    self.assertFalse(output.exists())
                    self.assertIn("changed after launch assessment", errors.getvalue())
                else:
                    self.assertEqual(code, 0)
                    reference = json.loads(output.read_text())["recordedInteractions"][0]
                    self.assertTrue(reference["passed"])
                    self.assertEqual(reference["sha256"], binding["sha256"])

    def test_historical_summarize_cli_still_accepts_archived_routes(self):
        for workload in ("scripted-desktop-basic-demo-v1", "scripted-desktop-basic-demo-v2-source-time"):
            with self.subTest(workload=workload):
                doc = deepcopy(self.fixture.profile)
                doc["workloadControl"] = workload
                path = self.base / "archive.json"
                path.write_text(json.dumps(doc))
                with redirect_stdout(io.StringIO()) as output:
                    self.assertEqual(runner.main(["--summarize", str(path)]), 0)
                self.assertIn(workload, output.getvalue())


if __name__ == "__main__":
    unittest.main()

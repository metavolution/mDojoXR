#!/usr/bin/env python3
"""Small offline evidence contracts; fixtures make no GPU/device claims."""
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from check_gfx_profile_evidence import admit, compare, load, validate_profile

STAGES_MS = {
    "shadowsAndGlobal": 1.2,
    "sceneAndViewPost": 3.1,
    "exposure": 0.4,
    "compositionAndHud": 1.3,
}


class EvidenceContract(unittest.TestCase):
    @staticmethod
    def pass_selections(known=900, **overrides):
        block = dict(schema="frame-pass-selection-v1",
                     scope="measured-retired-frame-selections",
                     knownSamples=known, unknownSamples=900-known,
                     shadowCasterSamples=known, shadowRasterSamples=known,
                     shadowLayoutOnlySamples=0, translucentSamples=known,
                     genericCullingSamples=known)
        block.update(overrides)
        return block

    @staticmethod
    def graph_pass_timing(known=900):
        return dict(schema='graph-pass-retired-cohort-v1',
                    scope='measured-retired-submissions-by-native-serial',
                    intervalScope='top-before-pass-barriers-to-bottom-after-pass',
                    enabled=True, knownSamples=known, unknownSamples=900-known,
                    unknownReasons=dict(missing=900-known, identity=0, truncated=0,
                                        invalid=0, capacity=0, allocation=0),
                    targetGeneration=3 if known else 0,
                    firstNativeSubmissionSerial=5000 if known else 0,
                    lastNativeSubmissionSerial=6000 if known else 0,
                    graphAverageMs=2.5 if known else None,
                    passes=[dict(name='scene opaque', samples=known, averageMs=4.0,
                                 maxMs=5.0, imageBarrierAverage=2.5,
                                 bufferBarrierAverage=1.0)] if known else [],
                    limits='Independent pass averages do not form a frame envelope.')

    def test_graph_pass_cohorts_and_legacy_omission(self):
        validate_profile(self.profile)
        for known in (0, 1, 450, 900):
            doc = copy.deepcopy(self.profile)
            doc['graphPassTiming'] = self.graph_pass_timing(known)
            validate_profile(doc)
        # Pass means can exceed graph mean and serials are not logical-window IDs.
        doc = copy.deepcopy(self.profile)
        doc['graphPassTiming'] = self.graph_pass_timing()
        self.assertGreater(doc['graphPassTiming']['passes'][0]['averageMs'],
                           doc['graphPassTiming']['graphAverageMs'])
        self.assertNotEqual(doc['graphPassTiming']['firstNativeSubmissionSerial'],
                            doc['firstMeasuredSubmission'])
        validate_profile(doc)

    def test_graph_pass_rejects_invalid_cohort_and_entries(self):
        good = self.graph_pass_timing()
        invalid = [None, [], dict(good, extra=0), dict(good, enabled=False),
                   dict(good, schema='other'), dict(good, scope='logical-window'),
                   dict(good, intervalScope='all-frame'), dict(good, limits='  '),
                   dict(good, unknownSamples=1), dict(good, knownSamples=True),
                   dict(good, targetGeneration=0),
                   dict(good, targetGeneration=1 << 64),
                   dict(good, firstNativeSubmissionSerial=6001),
                   dict(good, lastNativeSubmissionSerial=0),
                   dict(good, graphAverageMs=None), dict(good, graphAverageMs=float('nan')),
                   dict(good, passes=[]), dict(good, passes=[good['passes'][0]]*97),
                   dict(good, passes=[good['passes'][0]]*2)]
        for key in good:
            item = good.copy(); del item[key]; invalid.append(item)
        for reasons in ({}, dict(good['unknownReasons'], extra=0),
                        dict(good['unknownReasons'], missing=1),
                        dict(good['unknownReasons'], identity=True),
                        dict(good['unknownReasons'], invalid=-1)):
            invalid.append(dict(good, unknownReasons=reasons))
        sample = good['passes'][0]
        for key in sample:
            item = sample.copy(); del item[key]
            invalid.append(dict(good, passes=[item]))
        for fields in ({'name': ''}, {'name': 'é'}, {'name': 'x'*128},
                       {'name': 'a\nb'}, {'samples': True}, {'samples': 0},
                       {'samples': 901}, {'averageMs': -1}, {'averageMs': float('inf')},
                       {'averageMs': 6}, {'maxMs': float('nan')},
                       {'bufferBarrierAverage': 2**32}, {'imageBarrierAverage': -1},
                       {'bufferBarrierAverage': True}, {'imageBarrierAverage': 10**400},
                       {'extra': 1}):
            invalid.append(dict(good, passes=[dict(sample, **fields)]))
        zero = self.graph_pass_timing(0)
        invalid.extend([dict(zero, targetGeneration=1),
                        dict(zero, graphAverageMs=0), dict(zero, passes=[sample])])
        for block in invalid:
            with self.subTest(block=str(block)[:200]), self.assertRaises(ValueError):
                doc = copy.deepcopy(self.profile)
                doc['graphPassTiming'] = block
                validate_profile(doc)

    def test_graph_pass_instrumentation_must_match_but_observations_may_differ(self):
        observed = copy.deepcopy(self.profile)
        observed['graphPassTiming'] = self.graph_pass_timing()
        a, _ = self.fixture('graph-observed', observed)
        b, _ = self.fixture('graph-absent')
        self.assertTrue(admit(a)['baselineAdmitted'])
        self.assertIn('graph-pass-instrumentation-differs', compare(admit(a), admit(b)))
        self.assertIn('graph-pass-instrumentation-differs', compare(admit(b), admit(a)))

        varied = copy.deepcopy(self.profile)
        varied['graphPassTiming'] = self.graph_pass_timing(450)
        varied['graphPassTiming']['passes'][0].update(averageMs=3.0, maxMs=6.0)
        c, _ = self.fixture('graph-varied', varied)
        self.assertTrue(admit(c)['baselineAdmitted'])
        self.assertEqual(compare(admit(a), admit(c)), [])

        legacy, _ = self.fixture('graph-other-absent')
        self.assertEqual(compare(admit(b), admit(legacy)), [])

    def test_guide_recording_scope_and_counts(self):
        validate_profile(self.profile)  # Legacy reports omit the optional field.
        guide = dict(schema='guide-draw-recording-v1',
                     scope='measured-retired-frame-recorded-commands',
                     knownSamples=600, unknownSamples=300,
                     recordedViewSamples=[300, 300], allViewsSamples=150)
        valid = copy.deepcopy(self.profile)
        valid['guideDrawRecording'] = guide
        validate_profile(valid)
        mono = copy.deepcopy(valid)
        mono['identity']['views'] = 1
        mono['guideDrawRecording']['recordedViewSamples'] = [300]
        mono['guideDrawRecording']['allViewsSamples'] = 300
        validate_profile(mono)
        malformed = [None, [], dict(guide, extra=0), dict(guide, knownSamples=0),
                     dict(guide, unknownSamples=299), dict(guide, schema='unknown'),
                     dict(guide, scope='gpu-execution'), dict(guide, recordedViewSamples=[1]),
                     dict(guide, recordedViewSamples=[601, 0]),
                     dict(guide, recordedViewSamples=[500, 500], allViewsSamples=0),
                     dict(guide, recordedViewSamples=[100, 300], allViewsSamples=150),
                     dict(guide, allViewsSamples=True), dict(guide, knownSamples=-1)]
        for key in guide:
            missing = guide.copy(); del missing[key]; malformed.append(missing)
        for block in malformed:
            with self.subTest(block=block), self.assertRaises(ValueError):
                doc = copy.deepcopy(self.profile)
                doc['guideDrawRecording'] = block
                validate_profile(doc)
        mono['guideDrawRecording']['allViewsSamples'] = 299
        with self.assertRaises(ValueError): validate_profile(mono)

    def test_guide_recording_cpp_producer(self):
        producer = os.environ.get('MDOJO_GFX_PROFILE_CONTRACT')
        if not producer:
            self.skipTest('set MDOJO_GFX_PROFILE_CONTRACT to the standalone CPU contract')
        output = self.base / 'guide-producer'
        subprocess.run([producer, str(output)], check=True, capture_output=True,
                       text=True, timeout=30)
        report = json.loads((output / 'guide-recording.json').read_text())
        validate_profile(report)
        self.assertEqual(report['guideDrawRecording'], dict(
            schema='guide-draw-recording-v1', scope='measured-retired-frame-recorded-commands',
            knownSamples=600, unknownSamples=300,
            recordedViewSamples=[300, 300], allViewsSamples=150))

    def test_frame_pass_selections_legacy_unknown_and_partial(self):
        validate_profile(self.profile)  # Archived omission remains readable.
        for block in (self.pass_selections(0), self.pass_selections(),
                      self.pass_selections(450, shadowRasterSamples=225,
                                           shadowLayoutOnlySamples=225)):
            doc = copy.deepcopy(self.profile)
            doc['framePassSelections'] = block
            validate_profile(doc)

    def test_frame_pass_selections_reject_malformed(self):
        valid = self.pass_selections()
        invalid = [None, [], dict(valid, extra=0),
                   dict(valid, schema="unknown"), dict(valid, scope="gpu-draw-counts"),
                   dict(valid, unknownSamples=1), dict(valid, knownSamples=901),
                   dict(valid, shadowLayoutOnlySamples=1)]
        for key in valid:
            missing = valid.copy()
            del missing[key]
            invalid.append(missing)
        count_keys = set(valid) - {'schema', 'scope'}
        for key in count_keys:
            for value in (True, False, -1, 1.5, "1", None, float('inf'), float('nan')):
                invalid.append(dict(valid, **{key: value}))
        for key in count_keys - {'knownSamples', 'unknownSamples'}:
            invalid.append(dict(valid, **{key: 901}))
            invalid.append(self.pass_selections(0, **{key: 1}))
        for block in invalid:
            with self.subTest(block=block), self.assertRaises(ValueError):
                doc = copy.deepcopy(self.profile)
                doc['framePassSelections'] = block
                validate_profile(doc)

    def test_frame_pass_selections_do_not_change_comparison_or_admission(self):
        known = copy.deepcopy(self.profile)
        known['framePassSelections'] = self.pass_selections()
        unknown = copy.deepcopy(self.profile)
        unknown['framePassSelections'] = self.pass_selections(0)
        a, _ = self.fixture('known-selections', known)
        b, _ = self.fixture('unknown-selections', unknown)
        legacy, _ = self.fixture('legacy-selections')
        admitted_a, admitted_b = admit(a), admit(b)
        self.assertTrue(admitted_a['baselineAdmitted'])
        self.assertTrue(admitted_b['baselineAdmitted'])
        self.assertEqual(compare(admitted_a, admitted_b), [])
        self.assertEqual(compare(admitted_a, admit(legacy)), [])
        for status in ('invalidated', 'incomplete', 'unavailable'):
            bad = copy.deepcopy(known)
            bad['status'] = status
            path, _ = self.fixture(status + '-with-selections', bad)
            self.assertFalse(admit(path)['baselineAdmitted'])

    def test_frame_pass_selections_from_actual_cpp_producer(self):
        producer = os.environ.get('MDOJO_GFX_PROFILE_CONTRACT')
        if not producer:
            self.skipTest('set MDOJO_GFX_PROFILE_CONTRACT to the standalone CPU contract')
        output = self.base / 'producer'
        subprocess.run([producer, str(output)], check=True, capture_output=True,
                       text=True, timeout=30)
        reports = {}
        for kind in ('known', 'unknown', 'mixed', 'series'):
            reports[kind] = json.loads((output / f'pass-selections-{kind}.json').read_text())
            validate_profile(reports[kind])
        self.assertEqual(reports['known']['framePassSelections'], self.pass_selections())
        self.assertEqual(reports['unknown']['framePassSelections'], self.pass_selections(0))
        mixed = reports['mixed']
        self.assertEqual(mixed['framePassSelections'], self.pass_selections(
            450, shadowCasterSamples=225, shadowRasterSamples=225,
            shadowLayoutOnlySamples=225, translucentSamples=225, genericCullingSamples=225))
        self.assertEqual((mixed['available'], mixed['unavailable']), (675, 225))
        paths = {}
        for kind in ('known', 'unknown', 'mixed'):
            paths[kind], _ = self.fixture('cpp-' + kind, reports[kind])
        known, unknown = admit(paths['known']), admit(paths['unknown'])
        self.assertEqual(compare(known, unknown), [])
        self.assertFalse(admit(paths['mixed'])['baselineAdmitted'])
        windows = reports['series']['series']['windows']
        self.assertEqual(len(windows), 2)
        for window in windows:
            validate_profile(window)
        self.assertEqual(windows[0]['framePassSelections'], self.pass_selections())
        self.assertEqual(windows[1]['framePassSelections'], self.pass_selections(
            shadowCasterSamples=0, shadowRasterSamples=0, shadowLayoutOnlySamples=900,
            translucentSamples=0, genericCullingSamples=0))

    def test_frame_pass_selections_preserve_recipe_comparison(self):
        from material_texture_assignments_contract import recipe_snapshot
        from check_gfx_profile_evidence import compare_room01s_recipes
        from room01s_recipe_comparison import ASSIGNMENT_POLICY
        left = recipe_snapshot('control', 'composite-fxaa')
        right = recipe_snapshot('candidate', 'direct2')
        before = compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY)
        self.assertTrue(before['admitted'], before['reasons'])
        left['profile']['framePassSelections'] = self.pass_selections()
        right['profile']['framePassSelections'] = self.pass_selections(0)
        self.assertEqual(compare_room01s_recipes(left, right, policy=ASSIGNMENT_POLICY), before)

    def recipe_profile(self, direct=False):
        profile = copy.deepcopy(self.profile)
        plan = dict(requestedPath='direct' if direct else 'composite',
                    effectivePath='direct' if direct else 'composite',
                    requestedSamples=2 if direct else 1, samples=2 if direct else 1,
                    downgraded=False, blocker='none', sampleCountReduced=False, fxaa=not direct, taa=False)
        recipe = dict(presentation=plan, sceneColorFormat=43 if direct else 97,
                      sceneDepthFormat=126, outputColorFormat=43,
                      bloomEnabled=not direct, autoExposureEnabled=False)
        profile.update(renderRecipeSchema='accepted-render-recipe-v1',
                       stageLayout='direct-scene-hud-resolve-v1' if direct else 'composite-view-post-v1',
                       stageSamples=900, bloomScopeSchema='per-view-bloom-v1', bloomSamples=0)
        profile['identity']['renderRecipe'] = recipe
        profile['metadata']['presentationPlan'] = copy.deepcopy(plan)
        profile['metrics']['stagesMs'] = (dict(shadowsAndGlobal=1, sceneAndHudResolve=4,
                                              transportTransitions=.5) if direct else STAGES_MS.copy())
        if not direct: profile['metrics']['stagesMs']['exposure'] = None
        return profile

    def test_retired_recipe_and_stage_layout(self):
        for direct in (False, True):
            profile = self.recipe_profile(direct)
            validate_profile(profile)
            mutations = [(['stageLayout'], 'legacy-coarse-v1'),
                         (['identity', 'renderRecipe', 'sceneColorFormat'], 0),
                         (['identity', 'renderRecipe', 'sceneDepthFormat'], True),
                         (['metadata', 'presentationPlan', 'samples'], 4),
                         (['renderRecipeSchema'], 'unknown')]
            if direct:
                mutations += [(['identity', 'renderRecipe', 'bloomEnabled'], True),
                              (['identity', 'renderRecipe', 'autoExposureEnabled'], True),
                              (['identity', 'renderRecipe', 'sceneColorFormat'], 97),
                              (['identity', 'sceneExtent', 'width'], 100),
                              (['metrics', 'stagesMs'], STAGES_MS.copy()),
                              (['bloomSamples'], 1)]
            else:
                mutations += [(['metrics', 'stagesMs', 'exposure'], 0.0)]
            for keys, value in mutations:
                bad = copy.deepcopy(profile); parent = bad
                for key in keys[:-1]: parent = parent[key]
                parent[keys[-1]] = value
                with self.subTest(direct=direct, keys=keys), self.assertRaises(ValueError):
                    validate_profile(bad)
        original, _ = self.fixture('legacy')
        composite, _ = self.fixture('composite-recipe', self.recipe_profile())
        direct, _ = self.fixture('direct-recipe', self.recipe_profile(True))
        reasons = compare(admit(original), admit(composite))
        self.assertIn('render-recipe-schema-differs', reasons)
        reasons = compare(admit(composite), admit(direct))
        self.assertIn('stage-layout-differs', reasons)
        self.assertIn('retired-render-recipe-differs', reasons)

    def test_retired_image_formation_curve_and_boundaries(self):
        from gfx_profile_image_formation import image_formation_identity

        self.assertIsNone(image_formation_identity(self.profile))
        self.assertIsNone(image_formation_identity({}))
        for direct in (False, True):
            profile = self.recipe_profile(direct)
            image = dict(schema='retired-image-formation-v1', exposureScale=1.0,
                         tonemapCurve=0,
                         outputDomain='direct-fragment' if direct else 'quest-lean-composite',
                         ditherCodeAmplitude=1.0 / 255.0 if direct else 0.0,
                         autoExposureEnabled=False)
            profile['identity']['imageFormation'] = image
            for curve in range(7):
                image['tonemapCurve'] = curve
                with self.subTest(direct=direct, curve=curve):
                    validate_profile(profile)
                    self.assertEqual(image_formation_identity(profile), image)
            bad_values = {
                'tonemapCurve': [-1, 7, 2**32 - 1, True, 6.0, None],
                'exposureScale': [-1, float('inf'), -float('inf'), float('nan'), True],
                'ditherCodeAmplitude': [-1, float('inf'), -float('inf'), float('nan'), True],
                'outputDomain': ['unknown', 'quest-lean-composite' if direct else 'direct-fragment'],
                'autoExposureEnabled': [True, 0],
            }
            if not direct:
                bad_values['ditherCodeAmplitude'].append(1.0 / 255.0)
            for key, values in bad_values.items():
                for value in values:
                    broken = copy.deepcopy(profile)
                    broken['identity']['imageFormation'][key] = value
                    with self.subTest(direct=direct, key=key, value=value), self.assertRaises(ValueError):
                        validate_profile(broken)
            legacy = copy.deepcopy(profile)
            del legacy['identity']['imageFormation']
            validate_profile(legacy)
            self.assertIsNone(image_formation_identity(legacy))

        full = self.recipe_profile(True)
        full['identity']['imageFormation'] = dict(
            schema='retired-image-formation-v1', exposureScale=1.0, tonemapCurve=6,
            outputDomain='direct-fragment', ditherCodeAmplitude=0.0, autoExposureEnabled=False)
        prior = copy.deepcopy(full)
        prior['identity']['imageFormation']['tonemapCurve'] = 5
        unknown = copy.deepcopy(full)
        del unknown['identity']['imageFormation']
        full_path, _ = self.fixture('curve-full', full)
        prior_path, _ = self.fixture('curve-prior', prior)
        unknown_path, _ = self.fixture('curve-unknown', unknown)
        admitted_full = admit(full_path)
        self.assertTrue(admitted_full['baselineAdmitted'])
        for other in (prior_path, unknown_path):
            self.assertIn('retired-image-formation-differs', compare(admitted_full, admit(other)))

    def test_agx_full_captured_inputs_match_retired_profile(self):
        from gfx_capture_render_inputs import validate_capture_render_inputs
        from material_texture_assignments_contract import recipe_snapshot

        profile = recipe_snapshot('agx-full-fixture', 'direct4')['profile']
        identity = profile['identity']
        identity['imageFormation']['tonemapCurve'] = 6
        captured = dict(schema='captured-render-inputs-v1', eye=0,
                        renderer=identity['renderer'], views=2,
                        sceneExtent=copy.deepcopy(identity['sceneExtent']),
                        outputExtent=dict(width=identity['width'], height=identity['height']),
                        **{key: copy.deepcopy(identity[key]) for key in
                           ('renderRecipe', 'imageFormation', 'syntheticView')})
        done = {'captureRenderInputs': captured}
        self.assertEqual(validate_capture_render_inputs(profile, done, required=True), captured)
        self.assertIsNone(validate_capture_render_inputs(profile, {}))
        captured['imageFormation']['tonemapCurve'] = 5
        with self.assertRaises(ValueError):
            validate_capture_render_inputs(profile, done, required=True)
        captured['imageFormation']['tonemapCurve'] = 7
        identity['imageFormation']['tonemapCurve'] = 7
        with self.assertRaises(ValueError):
            validate_capture_render_inputs(profile, done, required=True)

    def test_summary_retains_direct_labels_and_inactive_exposure(self):
        from run_desktop_demo_profile import summarize_profile, format_markdown_summary
        for direct in (False, True):
            profile = self.recipe_profile(direct)
            path = self.base / f'recipe-summary-{direct}.json'
            path.write_text(json.dumps(profile))
            summary = summarize_profile(path)
            self.assertEqual(summary['stageLayout'], profile['stageLayout'])
            self.assertNotIn('exposure', summary['stageSharesPercent'])
            if direct:
                self.assertNotIn('sceneAndViewPost', summary['stageSharesPercent'])
                self.assertIn('sceneAndHudResolve', summary['stageSharesPercent'])
            self.assertIn(profile['stageLayout'], format_markdown_summary([summary]))

    def test_versioned_unknown_recipe_cannot_claim_graph_stage_semantics(self):
        profile = copy.deepcopy(self.profile)
        profile.update(renderRecipeSchema='accepted-render-recipe-v1', stageLayout='legacy-coarse-v1')
        profile['identity']['renderRecipe'] = None
        validate_profile(profile)
        profile['stageLayout'] = 'direct-scene-hud-resolve-v1'
        with self.assertRaises(ValueError): validate_profile(profile)

    def test_render_coverage_contract(self):
        validate_profile(self.profile)  # Historical coverage is unknown.
        profile = copy.deepcopy(self.profile)
        profile.update(renderCoverageSchema="complete-view-family-v1", renderedSamples=1080)
        validate_profile(profile)
        for key, value in (("renderCoverageSchema", "unknown"), ("renderedSamples", 900),
                           ("renderedSamples", True), ("renderedSamples", None)):
            broken = copy.deepcopy(profile)
            broken[key] = value
            with self.assertRaises(ValueError):
                validate_profile(broken)
        for key in ("renderCoverageSchema", "renderedSamples"):
            broken = copy.deepcopy(profile)
            del broken[key]
            with self.assertRaises(ValueError):
                validate_profile(broken)
        left, _ = self.fixture("old")
        right, _ = self.fixture("covered", profile)
        self.assertIn("render-coverage-schema-differs", compare(admit(left), admit(right)))

    def test_optional_bloom_coverage(self):
        profile = copy.deepcopy(self.profile)
        profile["bloomScopeSchema"] = "per-view-bloom-v1"
        profile["bloomSamples"] = profile["available"]
        profile["metrics"]["bloomMs"] = 1.0
        validate_profile(profile)
        profile["bloomSamples"] = 0
        with self.assertRaises(ValueError):
            validate_profile(profile)
        del profile["metrics"]["bloomMs"]
        validate_profile(profile)

    def setUp(self):
        parent = ROOT / "build" / "contract-gfx-evidence"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.base = Path(self.temp.name)
        self.profile = {
            "schema": "mdojoxr.gfx-profile.v1", "protocol": "room01-gpu-180-900",
            "scope": "retired-renderer-command-interval",
            "workloadControl": "existing-session-no-scripted-route",
            "status": "complete", "reason": "window-complete", "facility": "ready",
            "histogramBucketMs": .25, "warmupTarget": 180, "warmupObserved": 180,
            "measurementTarget": 900, "measurementObserved": 900,
            "available": 900, "unavailable": 0,
            "firstMeasuredSubmission": 181, "lastObservedSubmission": 1080,
            "metrics": {"averageMs": 6, "p50Ms": 6, "p95Ms": 7, "p99Ms": 8, "maxMs": 9},
            "identity": {"deviceGeneration": 1, "renderer": 1, "presentation": 1,
                         "qualityTier": 3, "views": 2, "width": 1400, "height": 1500,
                         "sceneExtent": {"width": 1400, "height": 1500}},
            "metadata": {"platform": "test-wsi", "gpu": "fixture", "vendorId": 1,
                "deviceId": 2, "driverVersion": 3, "apiVersion": 4,
                "graphicsProfile": "mobile", "graphicsDetail": "high",
                "qualityGeneration": 1, "stylePublicationSha256": "a" * 64,
                "verifiedStyleTextureBytes": 100, "roomState": "adopted",
                "saberState": "adopted", "roomPathFingerprint": 7,
                "desktopPresentMode": None, "cpuTimingEnabled": False}}

    def tearDown(self):
        self.temp.cleanup()

    def reference(self, name, data):
        (self.base / name).write_bytes(data)
        return {"path": name, "sha256": hashlib.sha256(data).hexdigest()}

    def fixture(self, name="one", profile=None):
        profile = copy.deepcopy(profile or self.profile)
        receipt = self.reference(name + ".profile.json", json.dumps(profile).encode())
        log = self.reference(name + ".log", b"fixture adopted room")
        run = {"schema": "mdojoxr.gfx-profile-run.v1", "runId": name,
            "startedAt": "2026-10-11T10:00:00Z", "endedAt": "2026-10-11T10:01:00Z",
            "receipt": receipt, "binary": self.reference("app", b"fixture binary"),
            "launchLog": log,
            "content": [{**self.reference(role, role.encode()), "role": role}
                        for role in ("room", "shaders", "styleManifest")],
            "observed": {"identity": profile["identity"], "metadata": profile["metadata"]},
            "workload": {"deviceKey": "physical-fixture-1", "scene": "Room01",
                "activity": "quiet", "cameraRoute": "fixed", "startingState": "idle",
                "instrumentation": "GPU-only", "captureDuringWindow": False},
            "roomEvidence": {**log, "loaded": True, "description": "fixture only"}}
        path = self.base / (name + ".run.json")
        path.write_text(json.dumps(run))
        return path, run

    def save(self, path, run):
        path.write_text(json.dumps(run))

    def test_matched_high_low_and_per_run_metrics(self):
        left, _ = self.fixture()
        low = copy.deepcopy(self.profile)
        low["metadata"]["graphicsDetail"] = "low"
        low["identity"]["qualityTier"] = 1
        low["metadata"]["stylePublicationSha256"] = "b" * 64
        right, _ = self.fixture("two", low)
        a, b = admit(left), admit(right)
        self.assertTrue(a["baselineAdmitted"])
        self.assertEqual(compare(a, b), [])
        self.assertEqual(a["metrics"], self.profile["metrics"])

    def test_scene_extent_validation_and_comparison(self):
        left, _ = self.fixture()
        for scene in ({"width": 1050, "height": 1125}, None):
            other = copy.deepcopy(self.profile)
            other["identity"]["sceneExtent"] = scene
            right, _ = self.fixture("two", other)
            expected = ("scene-extent-provenance-missing" if scene is None
                        else "identity-sceneExtent-differs")
            self.assertIn(expected, compare(admit(left), admit(right)))
        legacy = copy.deepcopy(self.profile)
        del legacy["identity"]["sceneExtent"]
        right, _ = self.fixture("legacy", legacy)
        self.assertIn("scene-extent-provenance-missing", compare(admit(left), admit(right)))
        for scene in ({}, {"width": 0, "height": 100},
                      {"width": True, "height": 100}, {"width": 100},
                      {"width": 100.5, "height": 100}, "100x100"):
            bad = copy.deepcopy(self.profile)
            bad["identity"]["sceneExtent"] = scene
            with self.assertRaisesRegex(ValueError, "invalid scene extent"):
                validate_profile(bad)

    def test_every_file_binding_is_checked(self):
        for key in ("receipt", "binary", "launchLog", "roomEvidence", "content"):
            with self.subTest(key=key):
                path, run = self.fixture()
                ref = run[key][0] if key == "content" else run[key]
                target = self.base / ref["path"]
                target.write_bytes(target.read_bytes() + b"changed")
                with self.assertRaisesRegex(ValueError, "identity mismatch"):
                    admit(path)

    def test_legacy_quest_without_scale_is_not_a_baseline(self):
        legacy = copy.deepcopy(self.profile)
        legacy['metadata']['platform'] = 'quest'
        path, _ = self.fixture(profile=legacy)
        result = admit(path)
        self.assertFalse(result['baselineAdmitted'])
        self.assertIn('quest-xr-scale-provenance-missing', result['reasons'])

    def test_conflicting_observation_or_missing_evidence(self):
        path, run = self.fixture()
        run["observed"]["metadata"]["driverVersion"] = 999
        self.save(path, run)
        with self.assertRaisesRegex(ValueError, "conflicts"):
            admit(path)
        path, run = self.fixture()
        del run["roomEvidence"]
        self.save(path, run)
        with self.assertRaisesRegex(ValueError, "room"):
            admit(path)

    def test_profile_rejection_boundaries(self):
        mutations = [("schema", "wrong"), ("available", True), ("available", 899),
                     ("lastObservedSubmission", 1081), ("warmupObserved", 179)]
        for key, value in mutations:
            doc = copy.deepcopy(self.profile); doc[key] = value
            with self.subTest(key=key), self.assertRaises(ValueError):
                validate_profile(doc)

    def test_producer_bucket_edges_and_typed_failures(self):
        doc = copy.deepcopy(self.profile)
        doc["metrics"] = {"averageMs": 6, "p50Ms": 6.25, "p95Ms": 6.25,
                          "p99Ms": 6.25, "maxMs": 6}
        validate_profile(doc)
        doc["metrics"] = {"averageMs": 0, "p50Ms": .25, "p95Ms": .25,
                          "p99Ms": .25, "maxMs": 0}
        validate_profile(doc)
        for facility in ("allocation-failed", "read-failed"):
            failure = copy.deepcopy(self.profile)
            failure.update(status="unavailable", facility=facility)
            validate_profile(failure)
        for value in (-1, float("nan"), float("inf"), True):
            doc = copy.deepcopy(self.profile); doc["metrics"]["averageMs"] = value
            with self.subTest(value=value), self.assertRaises(ValueError):
                validate_profile(doc)

    def test_failure_reports_are_not_zero_cost_baselines(self):
        for status in ("invalidated", "incomplete", "unavailable"):
            doc = copy.deepcopy(self.profile)
            doc.update(status=status, available=0, unavailable=900, metrics=None)
            path, _ = self.fixture(status, doc)
            admitted = admit(path)
            self.assertFalse(admitted["baselineAdmitted"])
            self.assertIsNone(admitted["metrics"])
        doc = copy.deepcopy(self.profile)
        doc.update(status="unavailable", facility="unsupported", warmupObserved=0,
                   measurementObserved=0, available=0, unavailable=0,
                   firstMeasuredSubmission=0, lastObservedSubmission=0, identity=None, metrics=None)
        path, _ = self.fixture("unsupported", doc)
        self.assertFalse(admit(path)["baselineAdmitted"])

    def test_capture_fallback_and_launch_interval(self):
        for section, key, value in (("workload", "captureDuringWindow", True),
                                    ("roomEvidence", "loaded", False)):
            path, run = self.fixture(); run[section][key] = value; self.save(path, run)
            self.assertFalse(admit(path)["baselineAdmitted"])
        path, run = self.fixture(); run["endedAt"] = run["startedAt"]; self.save(path, run)
        with self.assertRaisesRegex(ValueError, "interval"):
            admit(path)

    def test_comparison_rejects_different_conditions(self):
        p, _ = self.fixture(); q, _ = self.fixture("two")
        a, original = admit(p), admit(q)
        changes = [("workload", "deviceKey", "different"), ("workload", "scene", "other"),
                   ("workload", "instrumentation", "other"),
                   ("identity", "views", 1), ("identity", "width", 800),
                   ("metadata", "driverVersion", 999)]
        for section, key, value in changes:
            b = copy.deepcopy(original)
            target = b["run"][section] if section == "workload" else b["profile"][section]
            target[key] = value
            self.assertTrue(compare(a, b), (section, key))
        b = copy.deepcopy(original); b["contentIdentities"]["room"] = "f" * 64
        self.assertIn("content-differs", compare(a, b))
        b = copy.deepcopy(original); b["run"]["binary"]["sha256"] = "f" * 64
        self.assertIn("binary-change-needs-explicit-variants", compare(a, b))
        a["run"]["binary"]["variant"] = {"family": "one-experiment", "name": "before"}
        b["run"]["binary"]["variant"] = {"family": "one-experiment", "name": "after"}
        self.assertEqual(compare(a, b), [])

    def test_cli_preserves_inputs_and_refuses_overwrite(self):
        path, _ = self.fixture()
        before = {p: p.read_bytes() for p in self.base.iterdir()}
        command = [sys.executable, str(ROOT / "tools/check_gfx_profile_evidence.py"), str(path)]
        output = self.base / "result.json"
        done = subprocess.run(command + ["--output", str(output)], capture_output=True, text=True)
        self.assertEqual(done.returncode, 0, done.stderr)
        self.assertTrue(load(output)["admitted"])
        for p, data in before.items():
            self.assertEqual(p.read_bytes(), data)
        done = subprocess.run(command + ["--output", str(path)], capture_output=True)
        self.assertEqual(done.returncode, 2)
        self.assertEqual(path.read_bytes(), before[path])

    def test_ambiguous_json_rejected(self):
        path = self.base / "bad.json"
        for data in ('{"a":1,"a":2}', '{"a":NaN}'):
            path.write_text(data)
            with self.assertRaises(ValueError):
                load(path)

    def test_cli_partial_evidence_and_invalid_input_exit_codes(self):
        profile = copy.deepcopy(self.profile)
        profile.update(status="incomplete", available=899, unavailable=1)
        path, _ = self.fixture(profile=profile)
        command = [sys.executable, str(ROOT / "tools/check_gfx_profile_evidence.py"), str(path)]
        done = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(done.returncode, 1, done.stderr)
        result = json.loads(done.stdout)
        self.assertFalse(result["admitted"])
        self.assertEqual(result["runs"][0]["profile"]["unavailable"], 1)
        path.write_text('{"schema": "wrong"}')
        done = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(done.returncode, 2)
        self.assertEqual(done.stdout, "")

    def test_fixed_desktop_benchmark_identity(self):
        from check_gfx_profile_evidence import validate_profile
        doc = copy.deepcopy(self.profile)
        doc["workloadControl"] = "scripted-desktop-benchmark-v1-fixed-60hz-input"
        doc["metadata"]["platform"] = "desktop-wsi"
        validate_profile(doc)
        doc["metadata"]["platform"] = "quest-openxr"
        with self.assertRaises(ValueError):
            validate_profile(doc)

    def test_stages_ms_and_desktop_demo_summary(self):
        from run_desktop_demo_profile import format_markdown_summary, summarize_profile

        doc = copy.deepcopy(self.profile)
        doc["workloadControl"] = "scripted-desktop-basic-demo-v1"
        doc["metadata"]["platform"] = "desktop-wsi"
        doc["metadata"]["graphicsProfile"] = "desktop"
        doc["stageSamples"] = 900
        doc["metrics"]["stagesMs"] = STAGES_MS.copy()
        validate_profile(doc)
        report_path = self.base / "desktop_demo.profile.json"
        report_path.write_text(json.dumps(doc))
        summary = summarize_profile(report_path)
        self.assertEqual(summary["workloadControl"], "scripted-desktop-basic-demo-v1")
        self.assertEqual(summary["stageSamples"], 900)
        self.assertEqual(summary["stageCoverage"], "complete")
        self.assertEqual(summary["stageSharesPercent"]["shadowsAndGlobal"], 20.0)
        md = format_markdown_summary([summary])
        self.assertIn("`desktop-high`", md)
        self.assertIn("`scripted-desktop-basic-demo-v1`", md)
        self.assertIn("900/900 (complete)", md)

        # Reject invalid stage keys or negative stage duration
        bad_keys = copy.deepcopy(doc)
        del bad_keys["metrics"]["stagesMs"]["exposure"]
        with self.assertRaises(ValueError):
            validate_profile(bad_keys)

        bad_val = copy.deepcopy(doc)
        bad_val["metrics"]["stagesMs"]["exposure"] = -0.1
        with self.assertRaises(ValueError):
            validate_profile(bad_val)

        # Reject desktop scripted workloadControl on Quest platform
        bad_platform = copy.deepcopy(doc)
        bad_platform["metadata"]["platform"] = "quest"
        with self.assertRaises(ValueError):
            validate_profile(bad_platform)

    def test_playable_v3_and_historical_v2_keep_distinct_desktop_identity(self):
        from desktop_demo_evidence import WORKLOAD
        self.assertEqual(WORKLOAD, 'scripted-desktop-basic-demo-v3-source-time')
        for workload in ('scripted-desktop-basic-demo-v2-source-time', WORKLOAD):
            profile = copy.deepcopy(self.profile)
            profile['workloadControl'] = workload
            profile['metadata']['platform'] = 'desktop-wsi'
            validate_profile(profile)
            profile['metadata']['platform'] = 'quest'
            with self.subTest(workload=workload), self.assertRaises(ValueError):
                validate_profile(profile)

    def test_partial_missing_and_legacy_stages_preserve_whole_frame_baselines(self):
        from run_desktop_demo_profile import format_markdown_summary, summarize_profile

        cases = ((1, True, "partial"), (0, False, "none"),
                 (None, True, "unknown"), (None, False, "unknown"))
        for index, (count, has_stages, coverage) in enumerate(cases):
            with self.subTest(count=count, has_stages=has_stages):
                doc = copy.deepcopy(self.profile)
                if count is not None:
                    doc["stageSamples"] = count
                if has_stages:
                    doc["metrics"]["stagesMs"] = STAGES_MS.copy()
                path, run = self.fixture(f"coverage-{index}", doc)
                summary = summarize_profile(self.base / run["receipt"]["path"])
                self.assertEqual(summary["stageSamples"], count)
                self.assertEqual(summary["stageCoverage"], coverage)
                self.assertIsNone(summary["stageSharesPercent"])
                self.assertEqual(summary["metrics"], doc["metrics"])
                label = "unknown" if count is None else f"{count}/900 ({coverage})"
                self.assertIn(label, format_markdown_summary([summary]))
                admitted = admit(path)
                self.assertTrue(admitted["baselineAdmitted"])
                self.assertEqual(admitted["metrics"], doc["metrics"])

    def test_stage_sample_count_rejects_invalid_or_inconsistent_coverage(self):
        for count in (-1, True, False, 901, 900.0, None, "900"):
            with self.subTest(count=count):
                doc = copy.deepcopy(self.profile)
                doc["stageSamples"] = count
                doc["metrics"]["stagesMs"] = STAGES_MS.copy()
                with self.assertRaisesRegex(ValueError, "stage sample count"):
                    validate_profile(doc)

        doc = copy.deepcopy(self.profile)
        doc["stageSamples"] = 1  # Positive coverage cannot omit the averages.
        with self.assertRaisesRegex(ValueError, "conflicts"):
            validate_profile(doc)
        doc["stageSamples"] = 0
        doc["metrics"]["stagesMs"] = STAGES_MS.copy()
        with self.assertRaisesRegex(ValueError, "conflicts"):
            validate_profile(doc)
        doc.update(stageSamples=900, available=899, unavailable=1)
        with self.assertRaisesRegex(ValueError, "stage sample count"):
            validate_profile(doc)

    def test_incomplete_and_unavailable_windows_retain_stage_coverage(self):
        from run_desktop_demo_profile import format_markdown_summary, summarize_profile

        for count in (1, 5):
            doc = copy.deepcopy(self.profile)
            doc.update(status="incomplete", measurementObserved=5, available=5,
                       lastObservedSubmission=185, stageSamples=count)
            doc["metrics"]["stagesMs"] = STAGES_MS.copy()
            path, run = self.fixture(f"incomplete-{count}", doc)
            summary = summarize_profile(self.base / run["receipt"]["path"])
            self.assertEqual(summary["stageCoverage"], "complete" if count == 5 else "partial")
            self.assertEqual(summary["stageSharesPercent"] is not None, count == 5)
            self.assertFalse(admit(path)["baselineAdmitted"])

        doc = copy.deepcopy(self.profile)
        doc.update(available=0, unavailable=900, stageSamples=0, metrics=None)
        path, run = self.fixture("unavailable-stages", doc)
        summary = summarize_profile(self.base / run["receipt"]["path"])
        self.assertEqual(summary["stageCoverage"], "none")
        self.assertIsNone(summary["metrics"])
        self.assertIsNone(summary["stageSharesPercent"])
        self.assertIn("0/0 (none)", format_markdown_summary([summary]))
        self.assertFalse(admit(path)["baselineAdmitted"])


if __name__ == "__main__":
    unittest.main()

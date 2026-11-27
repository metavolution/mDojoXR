"""CPU-only contracts: no native app, X11 input, or desktop readback."""
import contextlib
import copy
import io
import json
import os
from pathlib import Path
import struct
import sys
import tempfile
import time
import unittest
from unittest.mock import patch
import zlib
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import render_test
from material_texture_assignments_contract import recipe_snapshot
from gfx_captured_view_inputs_contract import captured_view_fixture

class RenderTestContract(unittest.TestCase):

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=ROOT / 'build')
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def test_requested_native_family_handles_aliases_and_procedural_uris(self):
        cases = (
            ('room03m', 'room03mAnimationCapture', 'room03m'),
            ('procedural2a://room03m/panel-study-v1', 'room03mAnimationCapture', 'room03m'),
            ('procedural2a://room03x2/tidal-archive-v1', 'room03x2Capture', 'room03x2'),
            ('procedural2B://room05c?version=1&seed=42&density=1&tier=high', 'room03b2Capture', 'room05c'),
            ('procedural2B://room05b?version=1&seed=42&density=1&tier=high', 'room03b2Capture', 'room05b'),
            ('room05c', None, 'room05c'),
            ('room05b', None, 'room05b'),
            ('procedural2B://room04b1?seed=42&tier=high', 'room03b2Capture', 'room04b1'),
            ('room03b-hangar', 'room03bCapture', 'room03b-hangar'),
            ('assets/gltf/room03m.glb', None, 'assets'),
            ('custom://room03m/panel-study-v1', None, 'custom:'),
        )
        for selected, family, room in cases:
            with self.subTest(selected=selected):
                self.assertEqual(render_test._expected_family(['--room=' + selected]),
                                 (family, room, selected))
        self.assertEqual(render_test._expected_family([]), (None, '', ''))
        self.assertEqual(render_test._expected_family(['--room=room03x', '--room=room03m']),
                         ('room03mAnimationCapture', 'room03m', 'room03m'))
        # A missing or foreign native stamp must fail after request resolution.
        with self.assertRaises(ValueError):
            render_test._validate_stamp({}, ['--room=procedural2a://room03m/panel-study-v1'], 1)

    def test_bridge_capture_requires_matching_flow_recipe_and_generation(self):
        uri = 'procedural2B://room05b?version=1&seed=42&density=1&tier=high'
        sample = {'schema': 'mdojoxr.room03b2.capture.v1', 'clock': 'renderer-monotonic-f64-wind-f32-v1',
                  'outputSha256': 'a' * 64, 'effectiveUri': uri, 'qualityGeneration': 7,
                  'completedStep': 3, 'presentationTimeSeconds': 1.0, 'windUniformTimeSeconds': 1.0}
        sidecar = {'qualityGeneration': 7, 'room03b2Capture': sample}
        self.assertEqual(render_test._validate_stamp(sidecar, ['--room=' + uri], 3), {'room03b2Capture': sample})
        for effective in (uri.replace('room05b', 'room05c'), uri.replace('seed=42', 'seed=43'),
                          uri.replace('density=1', 'density=0.5'), uri.replace('tier=high', 'tier=med')):
            changed = copy.deepcopy(sidecar)
            changed['room03b2Capture']['effectiveUri'] = effective
            with self.subTest(effective=effective), self.assertRaises(ValueError):
                render_test._validate_stamp(changed, ['--room=' + uri], 3)
        changed = copy.deepcopy(sidecar)
        changed['qualityGeneration'] = 8
        with self.assertRaises(ValueError): render_test._validate_stamp(changed, ['--room=' + uri], 3)

    def test_single_view_inputs_remain_optional_and_strict(self):
        profile = recipe_snapshot('fixture', 'direct4')['profile']
        inputs = {'schema': 'captured-single-view-inputs-v1', 'viewScope': 'single-view', 'renderer': 1, 'views': 1, 'sceneExtent': {'width': 1, 'height': 1}, 'outputExtent': {'width': 1, 'height': 1}, 'renderRecipe': profile['identity']['renderRecipe'], 'imageFormation': None, 'syntheticView': None}
        render_test._validate_capture_inputs(inputs, {'width': 1, 'height': 1})
        inputs['viewInputs'] = captured_view_fixture()
        render_test._validate_capture_inputs(inputs, {'width': 1, 'height': 1})
        for field, value in [('viewCount', 2), ('capturedEyeIndex', 1), ('rendererSeconds', True), ('packedFill', [0, 1.5])]:
            inputs['viewInputs'] = captured_view_fixture()
            inputs['viewInputs'][field] = value
            with self.subTest(field=field), self.assertRaises(ValueError):
                render_test._validate_capture_inputs(inputs, {'width': 1, 'height': 1})
        inputs['viewInputs'] = None
        with self.assertRaises(ValueError):
            render_test._validate_capture_inputs(inputs, {'width': 1, 'height': 1})
        inputs['viewInputs'] = captured_view_fixture()
        inputs['extra'] = True
        with self.assertRaises(ValueError):
            render_test._validate_capture_inputs(inputs, {'width': 1, 'height': 1})

    def test_inspection_matches_actual_packed_camera_and_rejects_mismatches(self):
        view = captured_view_fixture()
        view['eyePosition'] = [0.0, 1.75, 0.3]
        view['packedViewProjection'] = [1.08055246, 0.0, 0.0, 0.0, 0.0, -1.92098212, 0.0, 0.0, 0.0, 0.0, -1.001001, -1.0, 0.0, 3.36171865, 0.2002002, 0.3]
        inputs = {'schema': 'captured-single-view-inputs-v1', 'outputExtent': {'width': 2560, 'height': 1440}, 'viewInputs': view}
        result = render_test._validate_inspection_view(inputs, 'front')
        self.assertEqual(result['scope'], 'desktop-presentation-inspection')
        self.assertEqual(result['actualEyePosition'], view['eyePosition'])
        for field in ('eyePosition', 'packedViewProjection'):
            bad = copy.deepcopy(inputs)
            bad['viewInputs'][field][0] += 0.1
            with self.subTest(field=field), self.assertRaises(ValueError):
                render_test._validate_inspection_view(bad, 'front')
        for broken in ({}, inputs | {'viewInputs': None}, inputs | {'outputExtent': {'width': 0, 'height': 1440}}, inputs | {'schema': 'captured-render-inputs-v1'}):
            with self.subTest(broken=broken), self.assertRaises(ValueError):
                render_test._validate_inspection_view(broken, 'front')
        with self.assertRaises(ValueError):
            render_test._validate_inspection_view(inputs, 'oblique-left')
        wrong_slot = copy.deepcopy(inputs)
        wrong_slot['viewInputs']['resourceViewSlot'] = 1
        with self.assertRaises(ValueError):
            render_test._validate_inspection_view(wrong_slot, 'front')

    def test_inspection_matrices_cover_distinct_presets(self):
        eye, front = render_test._inspection_expected('front', 2560, 1440)
        self.assertEqual(eye, (0.0, 1.75, 0.3))
        self.assertAlmostEqual(front[0], 1.08055246, places=6)
        self.assertAlmostEqual(front[5], -1.92098212, places=6)
        self.assertAlmostEqual(front[14], 0.2002002, places=6)
        _, left = render_test._inspection_expected('oblique-left', 2560, 1440)
        _, right = render_test._inspection_expected('oblique-right', 2560, 1440)
        self.assertAlmostEqual(left[3], -0.5, places=6)
        self.assertAlmostEqual(right[3], 0.5, places=6)
        self.assertAlmostEqual(left[8], -front[0] * 0.5, places=6)
        self.assertAlmostEqual(right[8], front[0] * 0.5, places=6)
        eye, near = render_test._inspection_expected('near', 2560, 1440)
        self.assertEqual(eye, (0.0, 1.75, -7.5))
        self.assertAlmostEqual(near[14], -7.6076076, places=5)
        self.assertAlmostEqual(near[15], -7.5, places=6)

    def test_birdseye_projects_square_perimeter_and_rejects_standing_basis(self):
        for width, height in ((2560, 1440), (1440, 1440)):
            eye, matrix = render_test._inspection_expected('birdseye', width, height)
            self.assertEqual(eye, (0.0, 32.0, 0.0))
            self.assertEqual(matrix[7], -1.0)
            self.assertEqual(matrix[15], 32.0)
            self.assertAlmostEqual(matrix[9], 1.92098212697, places=6)
            for x in (-12.0, 12.0):
                for y in (-2.0, 5.0):
                    for z in (-12.0, 12.0):
                        point = (x, y, z, 1.0)
                        clip = [sum((matrix[c * 4 + r] * point[c] for c in range(4))) for r in range(4)]
                        self.assertGreater(clip[3], 0.0)
                        self.assertLess(abs(clip[0]), clip[3])
                        self.assertLess(abs(clip[1]), clip[3])
                        self.assertTrue(0.0 < clip[2] < clip[3])
            self.assertAlmostEqual(matrix[0] * width, matrix[9] * height, places=6)
        inputs = {'schema': 'captured-single-view-inputs-v1', 'outputExtent': {'width': 2560, 'height': 1440}, 'viewInputs': captured_view_fixture()}
        inputs['viewInputs']['eyePosition'] = [0.0, 32.0, 0.0]
        _, inputs['viewInputs']['packedViewProjection'] = render_test._inspection_expected('front', 2560, 1440)
        with self.assertRaises(ValueError):
            render_test._validate_inspection_view(inputs, 'birdseye')

    def test_png_preserves_every_pixel_and_rejects_bad_ppm(self):
        pixels = bytes([10, 32, 35, 0, 255, 128, 13, 10, 9, 1, 2, 3])
        ppm, png = (self.root / 'source.ppm', self.root / 'result.png')
        ppm.write_bytes(b'P6\n# fixture\n2 2\n255\n' + pixels)
        self.assertEqual(render_test.ppm_to_png(ppm, png), (2, 2))
        raw = png.read_bytes()
        self.assertTrue(raw.startswith(b'\x89PNG\r\n\x1a\n'))
        pos, compressed = (8, bytearray())
        while pos < len(raw):
            size = struct.unpack('>I', raw[pos:pos + 4])[0]
            kind, data = (raw[pos + 4:pos + 8], raw[pos + 8:pos + 8 + size])
            crc = struct.unpack('>I', raw[pos + 8 + size:pos + 12 + size])[0]
            self.assertEqual(crc, zlib.crc32(data, zlib.crc32(kind)))
            if kind == b'IDAT':
                compressed.extend(data)
            pos += size + 12
        self.assertEqual(zlib.decompress(compressed), b'\x00' + pixels[:6] + b'\x00' + pixels[6:])
        for bad in (b'P6\n2 2\n255\n' + pixels[:-1], b'P6\n2 2\n255\n' + pixels + b'x', b'P3\n2 2\n255\n' + pixels):
            ppm.write_bytes(bad)
            with self.subTest(bad=bad[:4]), self.assertRaises(ValueError):
                render_test.ppm_to_png(ppm, self.root / 'bad.png')
            self.assertFalse((self.root / 'bad.png').exists())
            self.assertFalse((self.root / 'bad.png.pending').exists())

    def test_lab_sources_resolve_before_child_changes_directory(self):
        source = self.root / 'source.json'
        source.write_text('{}')
        relative = os.path.relpath(source)
        for flag in render_test.LAB_INPUT_PATHS:
            with self.subTest(flag=flag):
                self.assertEqual(render_test.scene_arguments('lab', [flag, relative]), [flag, str(source.resolve())])
                self.assertEqual(render_test.scene_arguments('lab', [flag + '=' + relative]), [flag, str(source.resolve())])
                with self.assertRaises(ValueError):
                    render_test.scene_arguments('lab', [flag, str(ROOT.parent / 'outside.json')])

    def test_authored_surface_inputs_are_read_only_lab_controls(self):
        source = self.root / 'surface.json'
        source.write_text('{"fixture": "C++ owns the source semantics"}')
        alias = self.root / 'surface-link.json'
        alias.symlink_to(source.name)
        original = source.read_bytes()
        for flag in ('--folded-screen-recipe', '--sanctuary-panels-recipe'):
            for path in (source, alias):
                relative = os.path.relpath(path)
                for args in ([flag, relative], [flag + '=' + relative]):
                    with self.subTest(args=args):
                        self.assertEqual(render_test.scene_arguments('lab', args), [flag, str(source.resolve())])
            for app, args in (('product', [flag, str(source)]), ('lab', [flag]), ('lab', [flag, '']), ('lab', [flag + '=']), ('lab', [flag, '--test-window']), ('lab', [flag, 'bad\x00path']), ('lab', [flag + '-out', str(self.root / 'export.json')]), ('lab', [flag, str(source), '--test-window', 'visible']), ('lab', [flag, str(source), '--world-export', str(self.root / 'bundle')])):
                with self.subTest(app=app, args=args), self.assertRaises(ValueError):
                    render_test.scene_arguments(app, args)
        self.assertEqual(source.read_bytes(), original)
        self.assertEqual(set(self.root.iterdir()), {source, alias})

    def test_alcove_spacing_preserves_scalar_and_cpp_range_authority(self):
        for value in ('.02', '.08', '.2', '1', '2e-1', '.001', '2'):
            for args in (['--alcove-spacing', value], ['--alcove-spacing=' + value]):
                with self.subTest(args=args):
                    self.assertEqual(render_test.scene_arguments('lab', args), ['--alcove-spacing', value])

    def test_alcove_spacing_rejects_malformed_or_protocol_overrides(self):
        for value in ('nan', 'inf', '-.2', '0', 'garbage', '1e999', ''):
            with self.subTest(value=value), self.assertRaises(ValueError):
                render_test.scene_arguments('lab', ['--alcove-spacing=' + value])
        for app, args in (('lab', ['--alcove-spacing']), ('product', ['--alcove-spacing', '.2']), ('lab', ['--alcove-spacing', '.2', '--test-window', 'visible']), ('lab', ['--alcove-spacing', '.2', '--world-export', 'forbidden']), ('lab', ['--alcove-spacing', '.2', '--folded-screen-recipe-out', 'forbidden'])):
            with self.subTest(app=app, args=args), self.assertRaises(ValueError):
                render_test.scene_arguments(app, args)

    def test_alcove_spacing_keeps_recipe_paths_bound_and_read_only(self):
        source = self.root / 'partition.json'
        source.write_text('{"fixture":"C++ owns semantics"}')
        before = source.read_bytes()
        args = ['--asset', 'meditation-screen-alcove', '--folded-screen-recipe', os.path.relpath(source), '--alcove-spacing', '2e-1']
        self.assertEqual(render_test.scene_arguments('lab', args), ['--asset', 'meditation-screen-alcove', '--folded-screen-recipe', str(source.resolve()), '--alcove-spacing', '2e-1'])
        self.assertEqual(source.read_bytes(), before)
        self.assertEqual(set(self.root.iterdir()), {source})

    def fake_product(self):
        binary = self.root / 'fake-product'
        profile = recipe_snapshot('fixture', 'direct4')['profile']
        render = profile['identity']['renderRecipe']
        inputs = {'schema': 'captured-single-view-inputs-v1', 'viewScope': 'single-view', 'renderer': 1, 'views': 1, 'sceneExtent': {'width': 1, 'height': 1}, 'outputExtent': {'width': 1, 'height': 1}, 'renderRecipe': render, 'imageFormation': None, 'syntheticView': None}
        stamp = {'schema': 'mdojoxr.room03m.animationCapture.v1',
                 'clock': 'source-elapsed-render-f32-v1', 'completedStep': 12,
                 'presentationTimeSeconds': 1.0, 'outputSha256': 'a' * 64,
                 'animationSha256': 'b' * 64, 'codeFrameCount': 24,
                 'framesPerSecond': 12, 'frameIndex': 12}
        views = {}
        for name in render_test.INSPECTION_VIEWS:
            eye, matrix = render_test._inspection_expected(name, 1, 1)
            view = captured_view_fixture()
            view['eyePosition'], view['packedViewProjection'] = (list(eye), matrix)
            views[name] = view
        code = r'''#!/usr/bin/env python3
import json, pathlib, struct, sys, zlib
if sys.argv[1:] == ['--help']:
    print('test protocol: mdojoxr.renderTest.v1')
    print('desktop-timed-capture-v1')
    print('desktop-inspection-view-v1')
    print('inspection view preset: birdseye-v1')
    raise SystemExit(0)
args = dict(arg[2:].split('=', 1) for arg in sys.argv[1:] if arg.startswith('--') and '=' in arg)
mode = args['test-window']
timed = 'test-duration-seconds' in args
print('[mdojoxr] test window: ' + ('hidden-wsi' if mode == 'quiet' else 'visible-wsi') +
      ('; audio=muted; desktop-input=disabled' if mode == 'quiet' or timed else '; audio=enabled; desktop-input=enabled'))
image_path = pathlib.Path(args['screenshot-path'])
case = image_path.parent.name
session = pathlib.Path(args['session-dir'])
session.mkdir()
frames = int(args.get('max-frames', 24))
step = int(args.get('screenshot', 12))
header = struct.pack('<8sIIQII24s', b'MDOJOXR1', 1, 0, 123, 152, 0x01020304, bytes(24))
payload = b''.join(struct.pack('<Qdq', i, float(i), i) + bytes(128) for i in range(frames))
crc = zlib.crc32(payload)
recording = header + struct.pack('<4sIqqI12s', b'CHNK', frames, 0, frames - 1, crc, bytes(12)) + payload + struct.pack('<4sI', b'CHND', crc)
record = session / 'run.mdojoxr'
record.write_bytes(b'bad' if case == 'bad-recording' else recording)
image = b'P6\n1 1\n255\n' + bytes([1, 2, 3])
image_path.write_bytes(image)
fnv = 14695981039346656037
for byte in image:
    fnv = (fnv ^ byte) * 1099511628211 & 0xffffffffffffffff
inputs = json.loads(INPUTS)
views = json.loads(VIEW_DATA)
view = args.get('test-view')
if view:
    inputs['viewInputs'] = views[view]
    if case == 'inspection-missing': del inputs['viewInputs']
    if case == 'inspection-wrong-eye': inputs['viewInputs']['eyePosition'][0] += 1
    if case == 'inspection-wrong-matrix': inputs['viewInputs']['packedViewProjection'][0] += 1
stamp = json.loads(STAMP)
stamp['completedStep'] = step
sidecar = {'schema':'mdojoxr.presentationEvidence.v6', 'recordingSessionId':123, 'frames':frames,
           'requestedFrame':step, 'qualityGeneration':7, 'effectiveGraphicsProfile':'desktop',
           'effectiveGraphicsDetail':'high', 'imagePath':str(image_path), 'imageFormat':'ppm-p6',
           'imageBytes':len(image), 'imageWidth':1, 'imageHeight':1, 'nonBlackPixelCount':1,
           'maxChannelValue':3, 'imageFnv1a64':f'{fnv:016x}', 'captureRenderInputs':inputs,
           'room03mAnimationCapture':stamp}
outcome = {'schema':'mdojoxr.sessionOutcome.v24', 'recordingSessionId':123, 'frames':frames,
           'artifacts':{'combat':'mdojoxr.combatSummary.v9', 'movement':'mdojoxr.movementSummary.v3',
                        'achievements':'mdojoxr.achievements.v1', 'context':'mdojoxr.sessionRunContext.v28'}}
timing = {'schema':'mdojoxr.desktop-timed-capture.v1', 'clockScope':'steady-clock-since-first-confirmed-presentation',
          'recordingSessionId':123, 'frames':frames, 'requestedDurationSeconds':7,
          'requestedCaptureAfterSeconds':5, 'firstConfirmedStep':1, 'firstConfirmedAfterStartSeconds':0.0,
          'selectedStep':step, 'captureElapsedSeconds':5.0, 'endElapsedSeconds':7.0,
          'captureConfirmed':True, 'terminationReason':'wall-time-limit', 'screenshotStatus':'published'}
if case == 'wrong-session': sidecar['recordingSessionId'] = 124
if case == 'wrong-frames': sidecar['frames'] += 1
if case == 'wrong-requested': sidecar['requestedFrame'] += 1
if case == 'wrong-path': sidecar['imagePath'] += '.other'
if case == 'wrong-fnv': sidecar['imageFnv1a64'] = '0000000000000000'
if case == 'wrong-extent': sidecar['imageWidth'] = 2
if case == 'wrong-stamp': stamp['schema'] = 'invalid'
if case == 'wrong-frame-index': stamp['frameIndex'] = 13
if case == 'missing-stamp': del sidecar['room03mAnimationCapture']
if case == 'missing-inputs': del sidecar['captureRenderInputs']
if case == 'wrong-generation': sidecar['qualityGeneration'] = 0
if case == 'wrong-outcome': outcome['frames'] += 1
if case == 'bad-numeric': sidecar['qualityGeneration'] = float('nan')
if case == 'mismatched-timing': timing['selectedStep'] += 1
if case != 'missing-sidecar': pathlib.Path(str(record) + '.presentation.json').write_text(json.dumps(sidecar))
if case != 'missing-outcome': pathlib.Path(str(record) + '.outcome.json').write_text(json.dumps(outcome))
if timed and case != 'missing-timing': pathlib.Path(str(record) + '.desktop-timing.json').write_text(json.dumps(timing))
'''
        code = code.replace('INPUTS', repr(json.dumps(inputs))).replace('STAMP', repr(json.dumps(stamp))).replace('VIEW_DATA', repr(json.dumps(views)))
        binary.write_text(code)
        binary.chmod(493)
        return binary

    def test_product_rejects_missing_stale_and_mismatched_native_evidence(self):
        binary = self.fake_product()
        good = self.root / 'fixed-valid'
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(good), '--', '--room=procedural2a://room03m/panel-study-v1']), 0)
        evidence = json.loads((good / 'receipt.json').read_text())['presentationEvidence']
        self.assertEqual(evidence['familyCapture']['room03mAnimationCapture']['frameIndex'], 12)
        for case in ('missing-sidecar', 'missing-outcome', 'wrong-session', 'wrong-frames', 'wrong-requested', 'wrong-path', 'wrong-fnv', 'wrong-extent', 'wrong-stamp', 'wrong-frame-index', 'missing-stamp', 'missing-inputs', 'wrong-generation', 'wrong-outcome', 'bad-recording', 'bad-numeric'):
            output = self.root / case
            with self.subTest(case=case), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output), '--', '--room=procedural2a://room03m/panel-study-v1']), 1)
                receipt = json.loads((output / 'receipt.json').read_text())
                self.assertEqual(receipt['status'], 'failed')
                self.assertTrue(receipt.get('error'))
                self.assertFalse((output / 'capture.png').exists())

    def test_timed_basic_capture_receipt_and_failures(self):
        binary = self.fake_product()
        for mode in ('quiet', 'visible'):
            output = self.root / ('timed-' + mode)
            with self.subTest(mode=mode), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output), '--mode', mode, '--duration-seconds', '7', '--capture-after-seconds', '5', '--', '--room=procedural2a://room03m/panel-study-v1']), 0)
            receipt = json.loads((output / 'receipt.json').read_text())
            self.assertEqual(receipt['protocolMode'], 'timed-basic')
            self.assertIsNone(receipt['requestedFrames'])
            self.assertEqual(receipt['presentationEvidence']['frames'], 24)
            self.assertEqual(receipt['presentationEvidence']['desktopTiming']['selectedStep'], 12)
        for case in ('missing-timing', 'mismatched-timing', 'bad-recording'):
            with self.subTest(case=case), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(self.root / case), '--duration-seconds', '7', '--capture-after-seconds', '5', '--', '--room=procedural2a://room03m/panel-study-v1']), 1)
                self.assertFalse((self.root / case / 'capture.png').exists())

    def test_inspection_view_end_to_end_and_native_mismatch(self):
        binary = self.fake_product()
        for name in render_test.INSPECTION_VIEWS:
            output = self.root / ('inspection-' + name)
            with self.subTest(name=name), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output), '--duration-seconds', '7', '--capture-after-seconds', '5', '--inspection-view', name, '--', '--room=procedural2a://room03m/panel-study-v1']), 0)
            receipt = json.loads((output / 'receipt.json').read_text())
            self.assertEqual(receipt['requestedInspectionView'], name)
            self.assertEqual(receipt['inspectionView']['requestedView'], name)
            self.assertEqual(receipt['inspectionView']['scope'], 'desktop-presentation-inspection')
            self.assertEqual(receipt['inspectionView']['actualViewProjection'], receipt['presentationEvidence']['captureRenderInputs']['viewInputs']['packedViewProjection'])
        for view in ('oblique-left', 'birdseye'):
            for name in ('inspection-missing', 'inspection-wrong-eye', 'inspection-wrong-matrix'):
                output = self.root / ('inspection-' + view) / name
                with self.subTest(view=view, name=name), contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output), '--duration-seconds', '7', '--capture-after-seconds', '5', '--inspection-view', view, '--', '--room=procedural2a://room03m/panel-study-v1']), 1)
                self.assertFalse((output / 'capture.png').exists())
                self.assertEqual(json.loads((output / 'receipt.json').read_text())['status'], 'failed')

    def test_birdseye_requires_its_exact_capability_before_render_launch(self):
        for suffix in ('', '-future'):
            old = self.root / ('standing-only-product' + suffix)
            sentinel = self.root / ('unexpected-render' + suffix)
            old.write_text("#!/usr/bin/env python3\nimport pathlib,sys\nif sys.argv[1:] == ['--help']:\n print('test protocol: mdojoxr.renderTest.v1');print('desktop-timed-capture-v1');print('desktop-inspection-view-v1')\n print('inspection view preset: birdseye-v1" + suffix + "-unsupported')\nelse:\n pathlib.Path(" + repr(str(sentinel)) + ").write_text('bad')\n")
            old.chmod(493)
            output = self.root / ('birdseye-stale' + suffix)
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(render_test.main(['--binary', str(old), '--app', 'product', '--output-dir', str(output), '--duration-seconds', '7', '--capture-after-seconds', '5', '--inspection-view', 'birdseye']), 1)
            self.assertFalse(sentinel.exists())
            self.assertIn('birdseye inspection', json.loads((output / 'receipt.json').read_text())['error'])

    def test_inspection_view_requires_timed_product_and_capability(self):
        binary = self.fake_product()
        for view in ('near', 'birdseye'):
            for app, flags in [('product', []), ('lab', []), ('lab', ['--duration-seconds', '7', '--capture-after-seconds', '5'])]:
                with self.subTest(view=view, app=app), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                    render_test.main(['--binary', str(binary), '--app', app, '--output-dir', str(self.root / 'unused'), '--inspection-view', view, *flags])
        with self.assertRaises(ValueError):
            render_test.scene_arguments('product', ['--test-view=near'])
        old = self.root / 'no-inspection-product'
        sentinel = self.root / 'inspection-started'
        old.write_text("#!/usr/bin/env python3\nimport pathlib,sys\nif sys.argv[1:] == ['--help']:\n print('test protocol: mdojoxr.renderTest.v1');print('desktop-timed-capture-v1')\nelse:\n pathlib.Path(" + repr(str(sentinel)) + ").write_text('bad')\n")
        old.chmod(493)
        output = self.root / 'inspection-stale'
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(render_test.main(['--binary', str(old), '--app', 'product', '--output-dir', str(output), '--duration-seconds', '7', '--capture-after-seconds', '5', '--inspection-view', 'near']), 1)
        self.assertFalse(sentinel.exists())
        self.assertIn('inspection views', json.loads((output / 'receipt.json').read_text())['error'])

    def test_timed_receipt_strict_boundaries(self):
        good = {'schema': 'mdojoxr.desktop-timed-capture.v1', 'clockScope': 'steady-clock-since-first-confirmed-presentation', 'recordingSessionId': 123, 'frames': 24, 'requestedDurationSeconds': 7, 'requestedCaptureAfterSeconds': 5, 'firstConfirmedStep': 1, 'firstConfirmedAfterStartSeconds': 0.0, 'selectedStep': 12, 'captureElapsedSeconds': 5.0, 'endElapsedSeconds': 7.0, 'captureConfirmed': True, 'terminationReason': 'wall-time-limit', 'screenshotStatus': 'published'}
        render_test._validate_desktop_timing(good, 123, 24, 12, 7, 5)
        errors = [('recordingSessionId', True), ('frames', 25), ('requestedDurationSeconds', 8), ('requestedCaptureAfterSeconds', 6), ('firstConfirmedStep', 0), ('firstConfirmedStep', 13), ('selectedStep', 11), ('selectedStep', True), ('firstConfirmedAfterStartSeconds', 15.01), ('firstConfirmedAfterStartSeconds', -1), ('captureElapsedSeconds', 4.99), ('captureElapsedSeconds', 7), ('captureElapsedSeconds', float('nan')), ('captureElapsedSeconds', True), ('endElapsedSeconds', 6.99), ('endElapsedSeconds', float('inf')), ('captureConfirmed', 1), ('terminationReason', 'frame-limit'), ('screenshotStatus', 'readback-failed'), ('clockScope', 'source-time'), ('unknown', 0)]
        for field, value in errors:
            bad = dict(good)
            bad[field] = value
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                render_test._validate_desktop_timing(bad, 123, 24, 12, 7, 5)
        for field in good:
            bad = dict(good)
            del bad[field]
            with self.subTest(missing=field), self.assertRaises(ValueError):
                render_test._validate_desktop_timing(bad, 123, 24, 12, 7, 5)

    def test_timed_cli_rejects_conflicting_or_incomplete_requests(self):
        binary = self.fake_product()
        base = ['--binary', str(binary), '--app', 'product', '--output-dir', str(self.root / 'unused')]
        for flags in (['--duration-seconds', '7'], ['--capture-after-seconds', '5'], ['--duration-seconds', '5', '--capture-after-seconds', '5'], ['--duration-seconds', '61', '--capture-after-seconds', '5'], ['--duration-seconds', '7', '--capture-after-seconds', '0'], ['--duration-seconds', '7', '--capture-after-seconds', '5', '--frames', '24'], ['--duration-seconds', '7', '--capture-after-seconds', '5', '--capture-frame', '12']):
            with self.subTest(flags=flags), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                render_test.main(base + flags)
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            render_test.main(['--binary', str(binary), '--app', 'lab', '--output-dir', str(self.root / 'unused'), '--duration-seconds', '7', '--capture-after-seconds', '5'])

    def test_old_binary_is_never_launched_for_render(self):
        binary = self.root / 'old-product'
        sentinel = self.root / 'render-started'
        binary.write_text("#!/usr/bin/env python3\nimport pathlib,sys\nif sys.argv[1:] == ['--help']:\n print('legacy help')\nelse:\n pathlib.Path(" + repr(str(sentinel)) + ").write_text('bad')\n")
        binary.chmod(493)
        output = self.root / 'old-result'
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output)]), 1)
        self.assertFalse(sentinel.exists())
        self.assertFalse((output / 'application.log').exists())
        receipt = json.loads((output / 'receipt.json').read_text())
        self.assertEqual(receipt['status'], 'failed')
        self.assertIn('does not advertise', receipt['error'])
        self.assertTrue((output / 'capability.log').exists())

    def test_timed_mode_rejects_old_fixed_protocol_binary_before_launch(self):
        binary = self.root / 'fixed-only-product'
        sentinel = self.root / 'timed-render-started'
        binary.write_text("#!/usr/bin/env python3\nimport pathlib,sys\nif sys.argv[1:] == ['--help']:\n print('test protocol: mdojoxr.renderTest.v1')\nelse:\n pathlib.Path(" + repr(str(sentinel)) + ").write_text('bad')\n")
        binary.chmod(493)
        output = self.root / 'fixed-only-result'
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output), '--duration-seconds', '7', '--capture-after-seconds', '5']), 1)
        self.assertFalse(sentinel.exists())
        self.assertIn('timed desktop capture', json.loads((output / 'receipt.json').read_text())['error'])

    def test_hash_failure_writes_failure_receipt_and_deadline_is_checked(self):
        binary = self.root / 'fake'
        binary.write_text('#!/bin/sh\nexit 0\n')
        binary.chmod(493)
        output = self.root / 'hash-failure'
        with patch.object(render_test, 'sha', side_effect=OSError('unreadable binary')), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(render_test.main(['--binary', str(binary), '--app', 'product', '--output-dir', str(output)]), 1)
        receipt = json.loads((output / 'receipt.json').read_text())
        self.assertEqual(receipt['status'], 'failed')
        self.assertIn('unreadable binary', receipt['error'])
        self.assertFalse((output / 'capability.log').exists())
        with self.assertRaises(TimeoutError):
            render_test.sha(binary, time.monotonic() - 1)

    def test_timeout_terminates_and_reaps_only_owned_child(self):
        marker = self.root / 'pid'
        code = 'import os,sys,time; open(sys.argv[1],"w").write(str(os.getpid())); time.sleep(30)'
        start = time.monotonic()
        with self.assertRaises(TimeoutError):
            render_test.run_child([sys.executable, '-c', code, str(marker)], self.root, self.root / 'child.log', time.monotonic() + 5.5)
        self.assertLess(time.monotonic() - start, 4)
        pid = int(marker.read_text())
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)
if __name__ == '__main__':
    unittest.main()

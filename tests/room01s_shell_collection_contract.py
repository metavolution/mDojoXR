#!/usr/bin/env python3
"""Real cold shell collection/admission over synthetic files; no native claims."""
import hashlib
import json
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import quest_profile_collection_contract as fixtures
import check_quest_automated_test as validator
import collect_quest_profile_run as collector
from check_gfx_profile_evidence import admit, compare_room01s_geometry
from quest_matrix_rows import read_matrix_row
from room01s_visual_recipe import LEAN_REQUEST_SCHEMA, SHELL_REQUEST_SCHEMA


class ShellCollectionContract(unittest.TestCase):
    def setUp(self):
        self.fixture = fixtures.QuestProfileCollectionContract()
        self.fixture.setUp()
        self.addCleanup(self.fixture.doCleanups)
        self.enterContext(patch('subprocess.Popen',
            side_effect=AssertionError('offline shell contract attempted native execution')))

    def prepare(self, *, shell=True, **options):
        return self.fixture.prepare(selected_room='room01s', eye_resolution='panel',
            render_recipe='direct2', room01s_content='lean',
            room01s_geometry='shell-v1' if shell else 'imported', include_shell=True, **options)

    def assert_no_publication(self, root):
        self.assertFalse((root / 'benchmark').exists())
        self.assertEqual(list(root.glob('.benchmark-*')), [])

    def reseal(self, root):
        # Deliberately rebind edited fixture bytes so semantic admission, rather
        # than only the outer file digest, must reject malformed native claims.
        (root / 'bindings.json').unlink()
        (root / 'verified.json').unlink()
        validator.seal(root)
        validator.write_new(root / 'verified.json', validator.check(root))

    def test_selected_bytes_and_rows_survive_real_collection_and_readmission(self):
        admitted = []
        for shell in (False, True):
            with self.subTest(shell=shell):
                root = self.prepare(shell=shell)
                before = {p.name: p.read_bytes() for p in root.iterdir() if p.is_file()}
                receipt = collector.collect(root)
                row, run = read_matrix_row(root, 1000 / 72, geometry_comparison=True)
                admitted.append(run)
                self.assertTrue(run['baselineAdmitted'])
                self.assertTrue(run['packagedContentAdmitted'])
                self.assertTrue(row['geometryEligibility']['eligible'], row['geometryEligibility'])
                request = validator.load(root / 'request.json')
                self.assertEqual(request['schema'], SHELL_REQUEST_SCHEMA if shell else LEAN_REQUEST_SCHEMA)
                room = next(item for item in run['run']['content'] if item['role'] == 'room')
                expected = b'complete-shell-GLB-fixture' if shell else b'independent-copy-GLB-fixture'
                self.assertEqual((receipt.parent / room['path']).read_bytes(), expected)
                self.assertEqual(room['sha256'], hashlib.sha256(expected).hexdigest())
                if shell:
                    self.assertEqual(row['room01sGeometry'], 'shell-v1')
                    self.assertEqual(row['room01sGeometryRevision'], 1)
                    self.assertIsNone(row['room01sContent'])
                    self.assertNotEqual(row['preparedGeometrySha256'], room['sha256'])
                else:
                    self.assertEqual(row['room01sContent'], 'lean')
                    self.assertEqual(row['room01sContentRevision'], 8)
                self.assertEqual(before, {p.name: p.read_bytes() for p in root.iterdir() if p.is_file()})
        result = compare_room01s_geometry(*admitted)
        self.assertTrue(result['admitted'], result['reasons'])
        self.assertIsNotNone(result.get('wholeFrame'), result.get('analysisReasons'))

    def test_missing_shell_does_not_collect_imported_payload(self):
        root = self.fixture.prepare(selected_room='room01s', eye_resolution='panel',
            render_recipe='direct2', room01s_content='lean', room01s_geometry='shell-v1',
            include_shell=False)
        with self.assertRaisesRegex(ValueError, 'APK lacks room/style/runtime manifest'):
            collector.collect(root)
        self.assert_no_publication(root)

    def test_hash_consistent_copied_room_relabel_is_rejected_independently(self):
        root = self.prepare()
        receipt = collector.collect(root)
        run = validator.load(receipt)
        room = next(item for item in run['content'] if item['role'] == 'room')
        wrong = b'independent-copy-GLB-fixture'
        (receipt.parent / room['path']).write_bytes(wrong)
        room['sha256'] = hashlib.sha256(wrong).hexdigest()
        receipt.write_text(json.dumps(run))
        with self.assertRaisesRegex(ValueError, 'selected APK payload: room'):
            admit(receipt)

    def test_changed_apk_after_collection_rejects_readmission(self):
        root = self.prepare()
        receipt = collector.collect(root)
        with (root / 'candidate.apk').open('ab') as stream:
            stream.write(b'changed after collection')
        with self.assertRaises(ValueError):
            admit(receipt)

    def test_native_attribution_mutations_cannot_be_resealed(self):
        root = self.prepare()
        originals = {name: (root / name).read_bytes()
                     for name in ('request.json', 'gfx-profile.json', 'completed.json',
                                  'bindings.json', 'verified.json')}
        mutations = [
            ('request.json', ('captureRenderInputsSchema',), None),
            ('request.json', ('captureRenderInputsSchema',), 'unknown'),
            ('request.json', ('room01sGeometryRevision',), True),
            ('gfx-profile.json', ('metadata', 'room01sVisualRecipe', 'recipe', 'geometry', 'revision'), True),
            ('completed.json', ('room01sVisualRecipe', 'recipe', 'geometry', 'revision'), True),
            ('completed.json', ('room01sVisualRecipe', 'recipe', 'geometry', 'preparedGeometrySha256'), 'f' * 64),
            ('gfx-profile.json', ('identity', 'sceneExtent', 'width'), 1024),
            ('completed.json', ('captureRenderInputs',), None),
        ]
        for name, keys, value in mutations:
            with self.subTest(name=name, keys=keys, value=value):
                for filename, raw in originals.items():
                    (root / filename).write_bytes(raw)
                doc = validator.load(root / name)
                target = doc
                for key in keys[:-1]:
                    target = target[key]
                if value is None:
                    del target[keys[-1]]
                else:
                    target[keys[-1]] = value
                (root / name).write_text(json.dumps(doc))
                with self.assertRaises(ValueError):
                    self.reseal(root)
                self.assert_no_publication(root)

    def test_package_mutation_during_private_collection_rolls_back(self):
        root = self.prepare()
        original = collector.packaged_content
        def change_after_read(*args, **kwargs):
            payloads = original(*args, **kwargs)
            with (root / 'candidate.apk').open('ab') as stream:
                stream.write(b'changed during preparation')
            return payloads
        with patch.object(collector, 'packaged_content', side_effect=change_after_read):
            with self.assertRaises(ValueError):
                collector.collect(root)
        self.assert_no_publication(root)


if __name__ == '__main__':
    unittest.main()

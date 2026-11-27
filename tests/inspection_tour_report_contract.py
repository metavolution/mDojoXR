#!/usr/bin/env python3
"""Device-free inspection review contracts using independent v1/v2 wire fixtures."""
from pathlib import Path
import base64
import copy
from dataclasses import replace
import json
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import report_inspection_tour as report


# Independent fixture from the C++ writer's 2x1 RGB contract (including its
# specified FNV value); not serialized with the reader's schema or hash helper.
PREFIX = '''# proc2b.inspection-tour.v1
# contentSha256\taaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
# animate\t0
# breathing\t0
# pulse\t0
# pulsePath\tpingpong
# intensity\t0.5
# speed\t2
# windControl\t1
view\timage\trenderer\twidth\theight\tsceneWidth\tsceneHeight\tformat\tqualityTier\tviews\tpath\tsamples\tfxaa\ttaa\tautoExposure\trenderTime\twindUniformTime\teyeX\teyeY\teyeZ\ttargetX\ttargetY\ttargetZ\tbytes\tfnv1a64
'''
PIXELS = bytes((1, 2, 3, 5, 6, 7))
PPM = b'P6\n2 1\n255\n' + PIXELS
FNV = '8487318460197084212'
# Explicit v2 additions, not taken from the reader's column/metadata tables.
PREFIX_V2 = PREFIX.replace('inspection-tour.v1', 'inspection-tour.v2').replace(
    'view\timage\t', '# settleFrames\t12\nview\timage\t').replace(
    '\tfnv1a64\n', '\tfnv1a64\tdiscardedAttempts\n')


class TourReportContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / 'build/audit/inspection-tour-report-contract'
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(prefix='room <review> ', dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.bundle = self.root / 'bundle'
        self.bundle.mkdir()
        self.output = self.root / 'review.html'
        self.rows = []
        for view in ('front', 'garden', 'ceiling', 'floor'):
            self.rows.append([view, view + '.ppm', '7', '2', '1', '1600', '900', '37',
                              '3', '1', '1', '4', '0', '0', '0', '1.25', '0.5',
                              '0', '1.65', '4.5', '0', '1.35', '-5', '17', FNV])
            (self.bundle / (view + '.ppm')).write_bytes(PPM)
        self.save()

    def save(self, prefix=PREFIX, *, bundle=None, rows=None):
        target = self.bundle if bundle is None else bundle
        records = self.rows if rows is None else rows
        (target / 'tour.tsv').write_text(prefix + ''.join('\t'.join(r) + '\n' for r in records))

    def baseline(self):
        target = self.root / 'baseline <reference>'
        target.mkdir()
        for source in self.bundle.iterdir():
            (target / source.name).write_bytes(source.read_bytes())
        return target

    @staticmethod
    def bundle_bytes(bundle):
        return {p.name: p.read_bytes() for p in bundle.iterdir()}

    def comparison_page(self, baseline, *, reverse=False):
        self.output.unlink(missing_ok=True)
        candidate, reference = (baseline, self.bundle) if reverse else (self.bundle, baseline)
        report.write_report(candidate, self.output, baseline=reference)
        return self.output.read_text()

    def rejected(self):
        with self.assertRaises((ValueError, OSError)):
            report.write_report(self.bundle, self.output)
        self.assertFalse(self.output.exists())

    def test_verified_self_contained_page_preserves_source(self):
        before = {p.name: p.read_bytes() for p in self.bundle.iterdir()}
        tour = report.read_tour(self.bundle)
        self.assertEqual(tour.views[0].image.pixels, PIXELS)
        self.assertEqual(tour.views[0].fields['samples'], 4)
        report.write_report(self.bundle, self.output)
        page = self.output.read_text()
        self.assertEqual(page.count('data:image/png;base64,'), 4)
        self.assertIn('room &lt;review&gt;', page)
        self.assertNotIn('<script', page)
        self.assertNotIn('src="http', page)
        self.assertIn('Visual review is still required', page)
        self.assertIn('4 samples', page)
        self.assertIn('wind time 0.5', page)
        self.assertEqual(before, {p.name: p.read_bytes() for p in self.bundle.iterdir()})

    def test_v1_missing_capture_provenance_is_unknown(self):
        tour = report.read_tour(self.bundle)
        self.assertNotIn('settleFrames', tour.metadata)
        self.assertNotIn('discardedAttempts', tour.views[0].fields)
        report.write_report(self.bundle, self.output)
        page = self.output.read_text()
        self.assertIn('Requested consecutive settling frames: not recorded (v1)', page)
        self.assertEqual(page.count('Discarded capture attempts: not recorded (v1)'), 4)

    def test_v2_capture_provenance_is_validated_and_displayed(self):
        rows = [row + [str(count)] for row, count in zip(self.rows, (0, 1, 2, 4294967295))]
        self.save(PREFIX_V2, rows=rows)
        before = self.bundle_bytes(self.bundle)
        tour = report.read_tour(self.bundle)
        self.assertEqual(tour.metadata['settleFrames'], '12')
        self.assertEqual([v.fields['discardedAttempts'] for v in tour.views], [0, 1, 2, 4294967295])
        report.write_report(self.bundle, self.output)
        page = self.output.read_text()
        self.assertIn('Requested consecutive settling frames: 12', page)
        for value in (0, 1, 2, 4294967295):
            self.assertIn(f'Discarded capture attempts: {value}</p>', page)
        self.assertIn('does not independently verify presentation stability', page)
        self.assertEqual(before, self.bundle_bytes(self.bundle))

    def test_v2_rejects_invalid_or_incomplete_capture_provenance(self):
        rows = [row + ['0'] for row in self.rows]
        for value in ('0', '121', '-1', '1.5', 'nan', 'true'):
            with self.subTest(settleFrames=value):
                self.save(PREFIX_V2.replace('# settleFrames\t12\n', f'# settleFrames\t{value}\n'), rows=rows)
                self.rejected()
        for value in ('-1', '4294967296', '0.5', 'nan', 'true', ''):
            with self.subTest(discardedAttempts=value):
                changed = [row[:] for row in rows]
                changed[0][-1] = value
                self.save(PREFIX_V2, rows=changed)
                self.rejected()
        for prefix, records in (
                (PREFIX.replace('inspection-tour.v1', 'inspection-tour.v2'), self.rows),
                (PREFIX_V2.replace('# settleFrames\t12\n', ''), rows),
                (PREFIX_V2, self.rows),
                (PREFIX_V2.replace('fnv1a64\tdiscardedAttempts', 'fnv1a64\tunknown'), rows),
                (PREFIX_V2.replace('inspection-tour.v2', 'inspection-tour.v1'), rows),
                (PREFIX_V2.replace('inspection-tour.v2', 'inspection-tour.v3'), rows)):
            with self.subTest(prefix=prefix, records=records):
                self.save(prefix, rows=records)
                self.rejected()

    def test_mixed_version_and_different_retry_provenance_do_not_gate_pixels(self):
        baseline = self.baseline()
        self.save(PREFIX_V2, rows=[row + ['3'] for row in self.rows])
        for reverse in (False, True):
            page = self.comparison_page(baseline, reverse=reverse)
            self.assertEqual(page.count('data:image/png;base64,'), 8)
            self.assertEqual(page.count('Changed pixels: 0 / 2 (0.0000%)'), 4)
            self.assertEqual(page.count('Discarded capture attempts: not recorded (v1)'), 4)
            self.assertEqual(page.count('Discarded capture attempts: 3</p>'), 4)
            self.assertIn('Requested consecutive settling frames', page)
        self.save(PREFIX_V2.replace('# settleFrames\t12\n', '# settleFrames\t2\n'),
                  bundle=baseline, rows=[row + ['0'] for row in self.rows])
        page = self.comparison_page(baseline)
        self.assertEqual(page.count('Changed pixels: 0 / 2 (0.0000%)'), 4)
        self.assertIn('baseline: 2;', page)
        self.assertIn('candidate: 12.', page)

    def test_png_transport_preserves_pixels_and_checksums(self):
        data = report.png(report.read_tour(self.bundle).views[0].image)
        self.assertEqual(data[:8], b'\x89PNG\r\n\x1a\n')
        offset, compressed, kinds = 8, bytearray(), []
        while offset < len(data):
            size = struct.unpack_from('!I', data, offset)[0]
            kind = data[offset + 4:offset + 8]
            payload = data[offset + 8:offset + 8 + size]
            crc = struct.unpack_from('!I', data, offset + 8 + size)[0]
            self.assertEqual(crc, zlib.crc32(kind + payload))
            kinds.append(kind)
            if kind == b'IHDR':
                self.assertEqual(struct.unpack('!IIBBBBB', payload), (2, 1, 8, 2, 0, 0, 0))
            if kind == b'IDAT':
                compressed.extend(payload)
            offset += size + 12
        self.assertEqual(kinds, [b'IHDR', b'IDAT', b'IEND'])
        self.assertEqual(zlib.decompress(compressed), b'\0' + PIXELS)

    def test_binary_raster_whitespace_is_not_consumed_as_header(self):
        for byte in (9, 10, 13, 32):
            raw = PPM[:11] + bytes([byte]) + PIXELS[1:]
            (self.bundle / 'front.ppm').write_bytes(raw)
            self.rows[0][-1] = str(report.fnv1a64(raw))
            self.save()
            self.assertEqual(report.read_tour(self.bundle).views[0].image.pixels[0], byte)

    def test_tampered_or_truncated_images_are_rejected(self):
        for raw in (PPM[:-1], PPM[:-1] + b'\xff', PPM + b'\0'):
            (self.bundle / 'front.ppm').write_bytes(raw)
            self.rejected()

    def test_matching_hash_cannot_hide_invalid_ppm(self):
        raw = b'P6\n2 2\n255\n' + PIXELS
        (self.bundle / 'front.ppm').write_bytes(raw)
        self.rows[0][-2:] = [str(len(raw)), str(report.fnv1a64(raw))]
        self.save()
        self.rejected()

    def test_dimension_metadata_must_match_the_verified_pixels(self):
        self.rows[0][3] = '3'
        self.save()
        self.rejected()

    def test_incomplete_or_duplicate_view_set_is_rejected(self):
        original = [row[:] for row in self.rows]
        self.rows.pop()
        self.save()
        self.rejected()
        self.rows = original
        self.rows[1][0:2] = ['front', 'front.ppm']
        self.save()
        self.rejected()

    def test_path_escape_and_symlink_are_rejected(self):
        self.rows[0][1] = '../outside.ppm'
        self.save()
        self.rejected()
        self.rows[0][1] = 'front.ppm'
        self.save()
        target = self.root / 'elsewhere.ppm'
        target.write_bytes(PPM)
        image = self.bundle / 'front.ppm'
        image.unlink()
        image.symlink_to(target)
        self.rejected()

    def test_missing_completion_manifest_is_not_a_bundle(self):
        (self.bundle / 'tour.tsv').rename(self.bundle / 'tour.pending.tsv')
        self.rejected()

    def test_bad_metadata_and_nonfinite_values_are_rejected(self):
        for old, new in (('v1', 'v2'), ('# animate\t0', '# animate\ttrue'),
                         ('# windControl\t1', '# windControl\t2'),
                         ('# intensity\t0.5', '# intensity\tnan'),
                         ('# speed\t2', '# animate\t0')):
            self.save(PREFIX.replace(old, new))
            self.rejected()

    def test_invalid_render_facts_are_rejected(self):
        for index, value in ((2, '0'), (3, '0'), (7, '126'), (9, '3'), (10, '7'),
                             (11, '3'), (12, 'true'), (15, 'nan'), (16, '-1'),
                             (17, 'inf'), (23, '999999999'), (24, '-1')):
            with self.subTest(index=index, value=value):
                previous = self.rows[0][index]
                self.rows[0][index] = value
                self.save()
                self.rejected()
                self.rows[0][index] = previous

    def test_render_label_wire_domains_and_opaque_quality(self):
        for views in (1, 2):
            for path, samples in ((0, 1), (1, 1), (1, 2), (1, 4), (1, 8)):
                with self.subTest(views=views, path=path, samples=samples):
                    rows = [row[:] for row in self.rows]
                    for row in rows:
                        row[8:12] = ['4294967295', str(views), str(path), str(samples)]
                    self.save(rows=rows)
                    tour = report.read_tour(self.bundle)
                    self.assertEqual([(v.fields['qualityTier'], v.fields['views'], v.fields['path'],
                                       v.fields['samples']) for v in tour.views],
                                     [(4294967295, views, path, samples)] * 4)
        for index, value in ((9, '0'), (9, '3'), (9, '4294967295'),
                             (10, '2'), (10, '255'), (11, '0'), (11, '3'),
                             (11, '16'), (11, '4294967295')):
            with self.subTest(index=index, value=value):
                rows = [row[:] for row in self.rows]
                rows[0][index] = value
                self.save(rows=rows)
                self.rejected()

    def test_mixed_renderer_generations_are_rejected(self):
        self.rows[3][2] = '8'
        self.save()
        self.rejected()

    def test_total_input_budget_is_enforced(self):
        with patch.object(report, 'MAX_IMAGE_BYTES', 3 * len(PPM)):
            self.rejected()
        with patch.object(report, 'MAX_MANIFEST_BYTES', 20):
            self.rejected()

    def test_total_image_budget_exact_fit_and_one_byte_over(self):
        self.assertEqual(report.MAX_IMAGE_BYTES, 32 * 1024 * 1024)
        for version2 in (False, True):
            with self.subTest(version2=version2):
                self.save(PREFIX_V2 if version2 else PREFIX,
                          rows=[row + ['0'] for row in self.rows] if version2 else self.rows)
                before = self.bundle_bytes(self.bundle)
                with patch.object(report, 'MAX_IMAGE_BYTES', 4 * len(PPM)):
                    tour = report.read_tour(self.bundle)
                    self.assertEqual(sum(v.fields['bytes'] for v in tour.views), 68)
                with patch.object(report, 'MAX_IMAGE_BYTES', 4 * len(PPM) - 1):
                    with self.assertRaisesRegex(ValueError, 'total image byte budget exceeded'):
                        report.write_report(self.bundle, self.output)
                self.assertFalse(self.output.exists())
                self.assertEqual(before, self.bundle_bytes(self.bundle))

    def test_existing_destination_and_evidence_are_never_overwritten(self):
        self.output.write_text('previous review')
        with self.assertRaises(ValueError):
            report.write_report(self.bundle, self.output)
        self.assertEqual(self.output.read_text(), 'previous review')
        with self.assertRaises(ValueError):
            report.write_report(self.bundle, self.bundle / 'front.ppm')
        self.assertEqual((self.bundle / 'front.ppm').read_bytes(), PPM)

    def test_publication_race_preserves_winner_and_removes_temporary(self):
        def occupied(_pending, output):
            output.write_text('another review won')
            raise FileExistsError('fixture publication collision')
        with patch.object(report.os, 'link', side_effect=occupied):
            with self.assertRaises(FileExistsError):
                report.write_report(self.bundle, self.output)
        self.assertEqual(self.output.read_text(), 'another review won')
        self.assertEqual(list(self.root.glob('.inspection-*')), [])

    def test_black_capture_is_visible_diagnostic_not_visual_acceptance(self):
        raw = PPM[:11] + bytes(6)
        for row in self.rows:
            (self.bundle / row[1]).write_bytes(raw)
            row[-1] = str(report.fnv1a64(raw))
        self.save()
        report.write_report(self.bundle, self.output)
        self.assertIn('No visible RGB signal', self.output.read_text())

    def test_cli_success_and_failure_have_truthful_exit_status(self):
        args = [sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'),
                str(self.bundle), '--output', str(self.output)]
        result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.output.unlink()
        (self.bundle / 'front.ppm').write_bytes(PPM[:-1])
        result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 1)
        self.assertIn('inspection review failed', result.stderr)
        self.assertFalse(self.output.exists())

    def test_comparison_pairs_sources_and_preserves_both_bundles(self):
        baseline = self.baseline()
        self.save(PREFIX.replace('a' * 64, 'b' * 64))
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        page = self.comparison_page(baseline)
        self.assertEqual(page.count('data:image/png;base64,'), 8)
        sections = page.split('<section>')[1:]
        self.assertEqual(len(sections), 4)
        for name, section in zip(('Front', 'Garden', 'Ceiling', 'Floor'), sections):
            self.assertTrue(section.startswith(f'<h2>{name}</h2>'))
            self.assertLess(section.index('<h3>Baseline</h3>'), section.index('<h3>Candidate</h3>'))
            self.assertEqual(section.count('data:image/png;base64,'), 2)
        self.assertIn('baseline &lt;reference&gt;', page)
        self.assertIn('room &lt;review&gt;', page)
        self.assertNotIn(str(baseline), page)
        self.assertIn('a' * 64, page)
        self.assertIn('b' * 64, page)
        self.assertIn('this report establishes no acceptance', page)
        self.assertNotIn('<script', page)
        self.assertNotIn('src="http', page)
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})

    def test_comparison_pixel_arithmetic_uses_independent_rgb_oracle(self):
        baseline = self.baseline()
        page = self.comparison_page(baseline)
        self.assertEqual(page.count('Changed pixels: 0 / 2 (0.0000%)'), 4)
        self.assertEqual(page.count('Mean absolute RGB channel delta: 0.000000 / 255'), 4)
        self.assertEqual(page.count('Maximum absolute channel delta: 0 / 255'), 4)
        # Only the first red channel changes by six: 1 pixel, 6/(2*3) mean.
        # Fixed encoded bytes and FNV are independent of production serialization.
        (self.bundle / 'front.ppm').write_bytes(b'P6\n2 1\n255\n' + bytes((7, 2, 3, 5, 6, 7)))
        self.rows[0][-1] = '6053740773746438346'
        self.save()
        for reverse in (False, True):
            page = self.comparison_page(baseline, reverse=reverse)
            front = page.split('<section>')[1]
            self.assertIn('Changed pixels: 1 / 2 (50.0000%)', front)
            self.assertIn('Mean absolute RGB channel delta: 1.000000 / 255', front)
            self.assertIn('Maximum absolute channel delta: 6 / 255', front)
            self.assertEqual(page.count('Changed pixels: 0 / 2 (0.0000%)'), 3)

    def test_identical_pixel_comparison_retains_exact_results_for_distinct_snapshots(self):
        pixels = bytes(range(18))
        copied = bytes(bytearray(pixels))
        self.assertIsNot(pixels, copied)
        before = report.PpmImage(3, 2, pixels)
        after = report.PpmImage(3, 2, copied)
        self.assertEqual(report.compare_pixels(before, after), report.PixelDifference(0, 6, 0.0, 0))
        zero_map = report.PpmImage(3, 2, bytes(18))
        self.assertEqual(report.compare_pixels(before, after, include_map=True),
                         report.PixelDifference(0, 6, 0.0, 0, zero_map))
        self.assertEqual(before.pixels, bytes(range(18)))
        self.assertEqual(after.pixels, bytes(range(18)))
        # Equality cannot blur a one-byte change at either end of a snapshot.
        for offset in (0, 8, 17):
            changed = bytearray(pixels)
            changed[offset] += 1
            result = report.compare_pixels(before, report.PpmImage(3, 2, bytes(changed)), include_map=True)
            expected_map = bytearray(18)
            start = offset // 3 * 3
            expected_map[start:start + 3] = bytes((255, 0, 255))
            self.assertEqual(result, report.PixelDifference(1, 6, 1 / 18, 1,
                                                           report.PpmImage(3, 2, bytes(expected_map))))

    def test_identical_bytes_cannot_admit_incomplete_or_mismatched_rasters(self):
        for before, after in (
                (report.PpmImage(0, 1, b''), report.PpmImage(0, 1, b'')),
                (report.PpmImage(2, 1, b'abc'), report.PpmImage(2, 1, b'abc')),
                (report.PpmImage(1, 1, b'abcd'), report.PpmImage(1, 1, b'abcd')),
                (report.PpmImage(1, 2, b'abcdef'), report.PpmImage(2, 1, b'abcdef'))):
            for include_map in (False, True):
                with self.subTest(before=before, after=after, include_map=include_map), self.assertRaises(ValueError):
                    report.compare_pixels(before, after, include_map=include_map)

    def test_change_map_marks_exact_positions_for_each_rgb_channel(self):
        before = report.PpmImage(3, 2, bytes(18))
        after = report.PpmImage(3, 2, bytes((1, 0, 0, 0, 0, 0, 0, 2, 0,
                                           0, 0, 0, 0, 0, 255, 0, 0, 0)))
        expected = bytes((255, 0, 255, 0, 0, 0, 255, 0, 255,
                          0, 0, 0, 255, 0, 255, 0, 0, 0))
        for left, right in ((before, after), (after, before)):
            result = report.compare_pixels(left, right, include_map=True)
            self.assertEqual(result.changed_pixels, 3)
            self.assertEqual(result.total_pixels, 6)
            self.assertAlmostEqual(result.mean_abs_channel_delta, 258 / 18)
            self.assertEqual(result.max_abs_channel_delta, 255)
            self.assertEqual(result.change_map, report.PpmImage(3, 2, expected))
        self.assertIsNone(report.compare_pixels(before, after).change_map)
        identical = report.compare_pixels(after, after, include_map=True)
        self.assertEqual(identical.changed_pixels, 0)
        self.assertEqual(identical.change_map.pixels, bytes(18))
        self.assertEqual(before.pixels, bytes(18))
        for invalid in (report.PpmImage(2, 3, bytes(18)), report.PpmImage(3, 2, bytes(17))):
            with self.assertRaises(ValueError):
                report.compare_pixels(before, invalid, include_map=True)

    def test_embedded_change_maps_preserve_pixel_coordinates_and_png_integrity(self):
        baseline = self.baseline()
        (self.bundle / 'front.ppm').write_bytes(b'P6\n2 1\n255\n' + bytes((7, 2, 3, 5, 6, 7)))
        self.rows[0][-1] = '6053740773746438346'
        self.save()
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        report.write_report(self.bundle, self.output, baseline=baseline, change_map=True)
        page = self.output.read_text()
        self.assertEqual(page.count('data:image/png;base64,'), 12)
        maps = re.findall(r'alt="([a-z]+) changed-pixel map"\s+src="data:image/png;base64,([^"]+)"', page)
        self.assertEqual([name for name, _ in maps], ['front', 'garden', 'ceiling', 'floor'])
        for name, encoded in maps:
            data = base64.b64decode(encoded, validate=True)
            self.assertEqual(data[:8], b'\x89PNG\r\n\x1a\n')
            offset, raster, kinds = 8, bytearray(), []
            while offset < len(data):
                size = struct.unpack_from('!I', data, offset)[0]
                kind = data[offset + 4:offset + 8]
                payload = data[offset + 8:offset + 8 + size]
                checksum = struct.unpack_from('!I', data, offset + 8 + size)[0]
                self.assertEqual(checksum, zlib.crc32(kind + payload))
                kinds.append(kind)
                if kind == b'IHDR':
                    self.assertEqual(struct.unpack('!IIBBBBB', payload), (2, 1, 8, 2, 0, 0, 0))
                if kind == b'IDAT':
                    raster.extend(payload)
                offset += size + 12
            self.assertEqual(kinds, [b'IHDR', b'IDAT', b'IEND'])
            self.assertEqual(offset, len(data))
            expected = b'\0\xff\0\xff\0\0\0' if name == 'front' else bytes(7)
            self.assertEqual(zlib.decompress(raster), expected)
        self.assertIn('no threshold, alignment or resampling', page)
        self.assertIn('not visual quality', page)
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})
        default = self.comparison_page(baseline)
        self.assertEqual(default.count('data:image/png;base64,'), 8)
        self.assertNotIn('changed-pixel map', default)

    def test_change_maps_follow_existing_pair_and_global_eligibility_gates(self):
        baseline = self.baseline()
        self.rows[0][17] = '1'  # Only front's camera differs.
        self.save()
        report.write_report(self.bundle, self.output, baseline=baseline, change_map=True)
        page = self.output.read_text()
        self.assertIn('eyeX differs', page)
        self.assertNotIn('alt="front changed-pixel map"', page)
        self.assertEqual(page.count('changed-pixel map"'), 3)
        self.assertEqual(page.count('data:image/png;base64,'), 11)
        self.output.unlink()
        self.rows[0][17] = '0'
        for control in ('animate', 'taa', 'autoExposure'):
            prefix = PREFIX
            rows = [row[:] for row in self.rows]
            if control == 'animate':
                prefix = prefix.replace('# animate\t0\n', '# animate\t1\n')
            else:
                for row in rows:
                    row[13 if control == 'taa' else 14] = '1'
            self.save(prefix, rows=rows)
            with patch.object(report, 'compare_pixels', side_effect=AssertionError('gated pair compared')):
                report.write_report(self.bundle, self.output, baseline=baseline, change_map=True)
            page = self.output.read_text()
            self.assertEqual(page.count('Pixel metrics withheld:'), 4)
            self.assertEqual(page.count('data:image/png;base64,'), 8)
            self.assertNotIn('changed-pixel map', page)
            self.output.unlink()

    def test_change_map_cli_requires_baseline_and_emits_self_contained_maps(self):
        args = [sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'),
                str(self.bundle), '--change-map', '--output', str(self.output)]
        result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 1)
        self.assertIn('change maps require --baseline', result.stderr)
        self.assertFalse(self.output.exists())
        with self.assertRaisesRegex(ValueError, 'require --baseline'):
            report.write_report(self.bundle, self.output, change_map=True)
        baseline = self.baseline()
        result = subprocess.run(args + ['--baseline', str(baseline)], cwd=ROOT,
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        page = self.output.read_text()
        self.assertEqual(page.count('data:image/png;base64,'), 12)
        self.assertNotIn('<script', page)
        self.assertNotIn('src="http', page)

    def test_comparison_gates_each_recorded_render_and_camera_difference(self):
        baseline = self.baseline()
        original = [row[:] for row in self.rows]
        # Explicit field positions, not the production comparison-field table.
        cases = ((3, 'width', '3'), (4, 'height', '2'),
                 (5, 'sceneWidth', '800'), (6, 'sceneHeight', '450'),
                 (7, 'format', '44'), (8, 'qualityTier', '4'), (9, 'views', '2'),
                 (10, 'path', '0'), (11, 'samples', '2'), (12, 'fxaa', '1'),
                 (13, 'taa', '1'), (14, 'autoExposure', '1'),
                 (17, 'eyeX', '1'), (18, 'eyeY', '2'), (19, 'eyeZ', '5'),
                 (20, 'targetX', '1'), (21, 'targetY', '2'), (22, 'targetZ', '-4'))
        for index, name, value in cases:
            with self.subTest(field=name):
                self.rows = [row[:] for row in original]
                self.rows[0][index] = value
                raw, fnv = PPM, FNV
                if name == 'width':
                    raw = b'P6\n3 1\n255\n' + bytes((1, 2, 3, 5, 6, 7, 8, 9, 10))
                    fnv = '8932618228927118508'
                elif name == 'height':
                    raw = b'P6\n2 2\n255\n' + bytes((1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13))
                    fnv = '3420579979489845920'
                (self.bundle / 'front.ppm').write_bytes(raw)
                self.rows[0][-2:] = [str(len(raw)), fnv]
                self.save()
                page = self.comparison_page(baseline)
                front = page.split('<section>')[1]
                self.assertIn('Pixel metrics withheld:', front)
                self.assertIn(f'<li>{name} differs</li>', front)
                self.assertNotIn('Changed pixels:', front)
                self.assertEqual(page.count('Changed pixels: 0 / 2 (0.0000%)'), 3)
                self.assertEqual(page.count('data:image/png;base64,'), 8)

    def test_comparison_gates_global_control_differences(self):
        baseline = self.baseline()
        for name, old, new in (('animate', '0', '1'), ('breathing', '0', '1'),
                               ('pulse', '0', '1'), ('pulsePath', 'pingpong', 'loop'),
                               ('intensity', '0.5', '1'), ('speed', '2', '1'),
                               ('windControl', '1', '0')):
            with self.subTest(control=name):
                self.save(PREFIX.replace(f'# {name}\t{old}\n', f'# {name}\t{new}\n'))
                page = self.comparison_page(baseline)
                self.assertEqual(page.count(f'<li>{name} differs</li>'), 4)
                self.assertNotIn('Changed pixels:', page)
                self.assertEqual(page.count('data:image/png;base64,'), 8)

    def test_comparison_rejects_temporal_metrics_even_for_matching_settings(self):
        baseline = self.baseline()
        for name, index, reason in (
                ('animate', None, 'animation is enabled; matching animation state is not established'),
                ('taa', 13, 'TAA is enabled; matching temporal history is not established'),
                ('autoExposure', 14, 'auto exposure is enabled; matching temporal history is not established')):
            for enabled in ((baseline,), (self.bundle,), (baseline, self.bundle)):
                with self.subTest(control=name, enabled=enabled):
                    for bundle in (baseline, self.bundle):
                        rows = [row[:] for row in self.rows]
                        prefix = PREFIX
                        if bundle in enabled:
                            if index is None:
                                prefix = prefix.replace('# animate\t0\n', '# animate\t1\n')
                            else:
                                for row in rows:
                                    row[index] = '1'
                        self.save(prefix, bundle=bundle, rows=rows)
                    page = self.comparison_page(baseline)
                    self.assertEqual(page.count(f'<li>{reason}</li>'), 4)
                    self.assertNotIn('Changed pixels:', page)
                    self.assertEqual(page.count('data:image/png;base64,'), 8)

    def test_comparison_allows_content_renderer_clocks_and_equivalent_numbers(self):
        baseline = self.baseline()
        for row in self.rows:
            row[2], row[15], row[16] = '99', '100.25', '25.5'
        prefix = PREFIX.replace('a' * 64, 'b' * 64).replace('# intensity\t0.5\n', '# intensity\t0.50\n')
        self.save(prefix)
        page = self.comparison_page(baseline)
        self.assertEqual(page.count('Changed pixels: 0 / 2 (0.0000%)'), 4)
        self.assertNotIn('Pixel metrics withheld:', page)
        self.assertIn('<tr><th scope="row">intensity</th><td>0.5</td><td>0.50</td><td>Same</td></tr>', page)
        self.assertIn('<td>7</td><td>99</td><td>Different</td>', page)
        self.assertIn('<td>1.25</td><td>100.25</td><td>Different</td>', page)
        self.assertIn('a' * 64, page)
        self.assertIn('b' * 64, page)

    def test_comparison_invalid_either_side_cannot_create_report_directory(self):
        baseline = self.baseline()
        original = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        output = self.root / 'not-created' / 'review.html'
        for target in (baseline, self.bundle):
            for damage in ('corrupt', 'incomplete', 'budget'):
                with self.subTest(side=target.name, damage=damage):
                    for bundle, files in original.items():
                        for name, raw in files.items():
                            (bundle / name).write_bytes(raw)
                    if damage == 'corrupt':
                        (target / 'front.ppm').write_bytes(PPM[:-1])
                    elif damage == 'incomplete':
                        manifest = (target / 'tour.tsv').read_text()
                        (target / 'tour.tsv').write_text(manifest.rsplit('\n', 2)[0] + '\n')
                    else:
                        raw = b'P6\n3 1\n255\n' + bytes((1, 2, 3, 5, 6, 7, 8, 9, 10))
                        (target / 'front.ppm').write_bytes(raw)
                        rows = [row[:] for row in self.rows]
                        rows[0][3], rows[0][-2], rows[0][-1] = '3', '20', '8932618228927118508'
                        self.save(bundle=target, rows=rows)
                    before = {p: self.bundle_bytes(p) for p in original}
                    with patch.object(report, 'MAX_IMAGE_BYTES', 4 * len(PPM)):
                        with self.assertRaises((ValueError, OSError)):
                            report.write_report(self.bundle, output, baseline=baseline)
                    self.assertFalse(output.parent.exists())
                    self.assertEqual(before, {p: self.bundle_bytes(p) for p in original})

    def test_comparison_preserves_existing_outputs_and_both_evidence_sources(self):
        baseline = self.baseline()
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        self.output.write_text('previous comparison')
        for output in (self.output, baseline / 'front.ppm', self.bundle / 'front.ppm'):
            with self.subTest(output=output):
                with self.assertRaises(ValueError):
                    report.write_report(self.bundle, output, baseline=baseline)
        self.assertEqual(self.output.read_text(), 'previous comparison')
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})

    def test_comparison_publication_race_keeps_winner_and_cleans_temporary(self):
        baseline = self.baseline()
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}

        def occupied(_pending, output):
            output.write_text('another comparison won')
            raise FileExistsError('fixture comparison collision')

        with patch.object(report.os, 'link', side_effect=occupied):
            with self.assertRaises(FileExistsError):
                report.write_report(self.bundle, self.output, baseline=baseline)
        self.assertEqual(self.output.read_text(), 'another comparison won')
        self.assertEqual(list(self.root.glob('.inspection-*')), [])
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})

    def test_comparison_cli_success_and_either_input_failure(self):
        baseline = self.baseline()
        args = [sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'),
                str(self.bundle), '--baseline', str(baseline), '--output', str(self.output)]
        result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output.read_text().count('data:image/png;base64,'), 8)
        self.output.unlink()
        for target in (baseline, self.bundle):
            with self.subTest(side=target.name):
                (target / 'front.ppm').write_bytes(PPM[:-1])
                result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 1)
                self.assertIn('inspection review failed', result.stderr)
                self.assertFalse(self.output.exists())
                (target / 'front.ppm').write_bytes(PPM)

    def test_region_crops_preserve_source_coordinates_and_validate_bounds(self):
        image = report.PpmImage(3, 2, bytes(range(18)))
        self.assertEqual(report.crop_pixels(image, report.ReviewRegion(1, 0, 2, 2)),
                         report.PpmImage(2, 2, bytes((3, 4, 5, 6, 7, 8, 12, 13, 14, 15, 16, 17))))
        self.assertEqual(report.crop_pixels(image, report.ReviewRegion(2, 1, 1, 1)).pixels, bytes((15, 16, 17)))
        self.assertEqual(report.crop_pixels(image, report.ReviewRegion(0, 0, 3, 2)), image)
        for region in (report.ReviewRegion(-1, 0, 1, 1), report.ReviewRegion(0, -1, 1, 1),
                       report.ReviewRegion(0, 0, 0, 1), report.ReviewRegion(0, 0, 1, 0),
                       report.ReviewRegion(3, 0, 1, 1), report.ReviewRegion(0, 2, 1, 1),
                       report.ReviewRegion(2, 0, 2, 1), report.ReviewRegion(0, 1, 1, 2),
                       report.ReviewRegion(True, 0, 1, 1), report.ReviewRegion(0.5, 0, 1, 1), None):
            with self.subTest(region=region), self.assertRaises(ValueError):
                report.crop_pixels(image, region)
        with self.assertRaises(ValueError):
            report.crop_pixels(report.PpmImage(3, 2, bytes(17)), report.ReviewRegion(0, 0, 1, 1))
        self.assertEqual(image.pixels, bytes(range(18)))

    def test_region_metrics_exclude_changes_outside_the_crop(self):
        before = report.PpmImage(3, 2, bytes(18))
        after = report.PpmImage(3, 2, bytes((9, 0, 0, 0, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)))
        region = report.ReviewRegion(1, 0, 2, 2)
        for left, right in ((before, after), (after, before)):
            result = report.compare_pixels(report.crop_pixels(left, region), report.crop_pixels(right, region),
                                           include_map=True)
            self.assertEqual((result.changed_pixels, result.total_pixels), (1, 4))
            self.assertEqual(result.mean_abs_channel_delta, 0.5)
            self.assertEqual(result.max_abs_channel_delta, 6)
            self.assertEqual(result.change_map, report.PpmImage(2, 2, bytes((0, 0, 0, 255, 0, 255,
                                                                                        0, 0, 0, 0, 0, 0))))
        self.assertEqual(report.compare_pixels(before, after).changed_pixels, 2)

    def test_region_report_embeds_exact_details_without_hiding_whole_image_metrics(self):
        baseline = self.baseline()
        (self.bundle / 'front.ppm').write_bytes(b'P6\n2 1\n255\n' + bytes((7, 2, 3, 5, 6, 7)))
        self.rows[0][-1] = '6053740773746438346'
        self.save()
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        for x in (0, 1):
            regions = {'front': report.ReviewRegion(x, 0, 1, 1)}
            report.write_report(self.bundle, self.output, baseline=baseline, change_map=True, regions=regions)
            page = self.output.read_text()
            self.assertIn('Changed pixels: 1 / 2 (50.0000%)', page)
            self.assertIn('Region changed pixels: 1 / 1 (100.0000%)' if x == 0 else
                          'Region changed pixels: 0 / 1 (0.0000%)', page)
            self.assertIn(f'Inspect source region: ({x}, 0), 1 × 1 pixels', page)
            self.assertIn('not whole-image quality or acceptance', page)
            self.assertEqual(page.count('data:image/png;base64,'), 15)
            crops = re.findall(r'alt="front (baseline|candidate) region"\s+src="data:image/png;base64,([^"]+)"', page)
            self.assertEqual([label for label, _ in crops], ['baseline', 'candidate'])
            for label, encoded in crops:
                data = base64.b64decode(encoded, validate=True)
                self.assertEqual(struct.unpack_from('!II', data, 16), (1, 1))
                self.assertEqual(data[37:41], b'IDAT')
                size = struct.unpack_from('!I', data, 33)[0]
                rgb = bytes((1 if label == 'baseline' else 7, 2, 3)) if x == 0 else bytes((5, 6, 7))
                self.assertEqual(zlib.decompress(data[41:41 + size]), b'\0' + rgb)
            self.assertEqual(regions, {'front': report.ReviewRegion(x, 0, 1, 1)})
            self.output.unlink()
        with patch.object(report, 'crop_pixels', side_effect=AssertionError('default report cropped')):
            report.write_report(self.bundle, self.output, baseline=baseline)
        self.assertEqual(self.output.read_text().count('data:image/png;base64,'), 8)
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})

    def test_regions_retain_camera_and_temporal_comparison_gates(self):
        baseline = self.baseline()
        region = {'front': report.ReviewRegion(0, 0, 1, 1)}
        self.rows[0][17] = '1'
        self.save()
        report.write_report(self.bundle, self.output, baseline=baseline, change_map=True, regions=region)
        page = self.output.read_text()
        self.assertIn('Region pixel metrics withheld:', page)
        self.assertNotIn('Region changed pixels:', page)
        self.assertNotIn('front region changed-pixel map', page)
        self.assertIn('eyeX differs', page)
        self.assertEqual(page.count('class="region-crop"'), 2)
        self.output.unlink()
        self.rows[0][17] = '0'
        self.save(PREFIX.replace('# animate\t0\n', '# animate\t1\n'))
        with patch.object(report, 'compare_pixels', side_effect=AssertionError('gated pixels compared')):
            report.write_report(self.bundle, self.output, baseline=baseline, change_map=True, regions=region)
        self.assertIn('Region pixel metrics withheld:', self.output.read_text())

    def test_invalid_regions_fail_before_publication_including_baseline_bounds(self):
        baseline = self.baseline()
        output = self.root / 'not-created' / 'review.html'
        for regions in ({'orbit': report.ReviewRegion(0, 0, 1, 1)}, {'front': None},
                        {'front': report.ReviewRegion(2, 0, 1, 1)}):
            with self.subTest(regions=regions), self.assertRaises(ValueError):
                report.write_report(self.bundle, output, baseline=baseline, regions=regions)
            self.assertFalse(output.parent.exists())
        with self.assertRaisesRegex(ValueError, 'regions require --baseline'):
            report.write_report(self.bundle, output, regions={'front': report.ReviewRegion(0, 0, 1, 1)})
        # Candidate's third pixel exists, but baseline has only two pixels.
        (self.bundle / 'front.ppm').write_bytes(b'P6\n3 1\n255\n' + bytes((1, 2, 3, 5, 6, 7, 8, 9, 10)))
        self.rows[0][3], self.rows[0][-2], self.rows[0][-1] = '3', '20', '8932618228927118508'
        self.save()
        with self.assertRaisesRegex(ValueError, 'region lies outside source pixels'):
            report.write_report(self.bundle, output, baseline=baseline, regions={'front': report.ReviewRegion(2, 0, 1, 1)})
        self.assertFalse(output.parent.exists())

    def test_invalid_late_region_rejects_before_any_image_work(self):
        baseline = self.baseline()
        output = self.root / 'not-created' / 'review.html'
        # Floor is the last pair: validation must precede work on front/garden/ceiling too.
        with patch.object(report, 'compare_pixels', side_effect=AssertionError('premature comparison')), \
             patch.object(report, 'png', side_effect=AssertionError('premature encoding')), \
             patch.object(report, 'compute_metrics', side_effect=AssertionError('premature luminance scan')), \
             patch.object(report, 'crop_pixels', side_effect=AssertionError('premature crop allocation')):
            with self.assertRaisesRegex(ValueError, 'region lies outside source pixels'):
                report.write_report(self.bundle, output, baseline=baseline, change_map=True,
                                    regions={'floor': report.ReviewRegion(2, 0, 1, 1)})
        self.assertFalse(output.parent.exists())

    def test_region_cli_is_bounded_explicit_and_requires_a_baseline(self):
        baseline = self.baseline()
        args = [sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'), str(self.bundle),
                '--output', str(self.output)]
        result = subprocess.run(args + ['--baseline', str(baseline), '--change-map',
                                       '--region', 'front:0,0,1,1', '--region', 'garden:1,0,1,1'],
                                cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output.read_text().count('data:image/png;base64,'), 18)
        self.output.unlink()
        for extra in (['--region', 'front:0,0,1,1'],
                      ['--baseline', str(baseline), '--region', 'front:0,0,1,1', '--region', 'front:1,0,1,1'],
                      ['--baseline', str(baseline), '--region', 'orbit:0,0,1,1'],
                      ['--baseline', str(baseline), '--region', 'front:-1,0,1,1'],
                      ['--baseline', str(baseline), '--region', 'front:0,0,0,1'],
                      ['--baseline', str(baseline), '--region', 'front:0,0,1.5,1'],
                      ['--baseline', str(baseline), '--region', 'front:8193,0,1,1'],
                      ['--baseline', str(baseline)] + ['--region', 'front:0,0,1,1'] * 5):
            with self.subTest(extra=extra):
                result = subprocess.run(args + extra, cwd=ROOT, capture_output=True, text=True, timeout=5)
                self.assertEqual(result.returncode, 1, result.stderr)
                self.assertIn('inspection review failed:', result.stderr)
                self.assertFalse(self.output.exists())

    @staticmethod
    def profile_document(*, version=2, view='front'):
        # Independently authored wire data: do not borrow production schema,
        # camera-column tables or serialization helpers for expected values.
        entry = {'view': view, 'imageWidth': 2, 'imageHeight': 1,
                 'x': 1, 'y': 0, 'width': 1, 'height': 1}
        if version == 2:
            entry['camera'] = {'eye': [0, 1.65, 4.5], 'target': [0, 1.35, -5]}
        return {'schema': f'proc2b.inspection-regions.v{version}', 'regions': [entry]}

    def save_profile(self, document):
        path = self.root / 'selection.json'
        path.write_text(json.dumps(document))
        return path

    def downloaded_profile(self, page):
        links = re.findall(r'href="data:application/json;base64,([^"]+)"', page)
        self.assertEqual(len(links), 1)
        return base64.b64decode(links[0], validate=True)

    def test_region_profile_download_round_trip_preserves_recorded_precision(self):
        coordinates = [0.12345678901234566, 1.6500000000000001, 4.500000000000001,
                       -0.23456789012345678, 1.3500000000000003, -5.000000000000001]
        self.rows[0][17:23] = [repr(value) for value in coordinates]
        self.save()
        baseline = self.baseline()
        original = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        report.write_report(self.bundle, self.output, baseline=baseline,
                            regions={'front': report.ReviewRegion(1, 0, 1, 1)})
        raw = self.downloaded_profile(self.output.read_text())
        expected = self.profile_document()
        expected['regions'][0]['camera'] = {'eye': coordinates[:3], 'target': coordinates[3:]}
        self.assertEqual(json.loads(raw), expected)
        profile = self.root / 'downloaded.json'
        profile.write_bytes(raw)
        entry = report.read_region_profile(profile)['front']
        self.assertEqual(entry.region, report.ReviewRegion(1, 0, 1, 1))
        self.assertEqual((entry.image_width, entry.image_height), (2, 1))
        self.assertEqual(entry.camera, tuple(coordinates))
        # Exercise both the Python API and the real CLI with the downloaded bytes.
        self.output.unlink()
        report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile)
        api_page = self.output.read_text()
        self.assertIn('Loaded v2 region profile:', api_page)
        self.assertIn('Inspect source region: (1, 0), 1 × 1 pixels', api_page)
        self.assertIn('Region changed pixels: 0 / 1', api_page)
        self.output.unlink()
        result = subprocess.run([sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'),
                                 str(self.bundle), '--baseline', str(baseline), '--regions-file', str(profile),
                                 '--output', str(self.output)], cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output.read_text(), api_page)
        self.assertEqual(profile.read_bytes(), raw)
        self.assertEqual(original, {p: self.bundle_bytes(p) for p in original})

    def test_region_profile_v1_stays_dimension_only_and_exports_explicit_v2(self):
        baseline = self.baseline()
        profile = self.save_profile(self.profile_document(version=1))
        raw = profile.read_bytes()
        self.assertIsNone(report.read_region_profile(profile)['front'].camera)
        # A v1 profile cannot certify the old camera: disagreement remains an
        # ordinary comparison blocker, rather than being filled in from the pair.
        self.rows[0][17] = '1'
        self.save()
        report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile)
        page = self.output.read_text()
        self.assertIn('Loaded v1 region profile: dimension-only; camera binding is not recorded.', page)
        self.assertNotIn('Loaded v2 region profile:', page)
        self.assertIn('Region pixel metrics withheld:', page)
        self.assertIn('eyeX differs', page)
        expected = self.profile_document()
        expected['regions'][0]['camera']['eye'][0] = 1
        self.assertEqual(json.loads(self.downloaded_profile(page)), expected)
        self.assertEqual(profile.read_bytes(), raw)

    def test_region_profile_rejects_either_source_before_any_image_work(self):
        baseline = self.baseline()
        original_rows = copy.deepcopy(self.rows)
        # Floor is last: front/garden/ceiling must not do pixel work first.
        profile = self.save_profile(self.profile_document(view='floor'))
        profile_bytes = profile.read_bytes()
        cases = [('camera', (self.bundle,)), ('camera', (baseline,)),
                 ('camera', (baseline, self.bundle)), ('extent', (self.bundle,)),
                 ('extent', (baseline,)), ('extent', (baseline, self.bundle))]
        for index, (kind, changed) in enumerate(cases):
            with self.subTest(kind=kind, sources=changed):
                for bundle in (baseline, self.bundle):
                    rows = copy.deepcopy(original_rows)
                    image = PPM
                    if bundle in changed:
                        if kind == 'camera':
                            rows[3][17] = '1'
                        else:
                            image = b'P6\n3 1\n255\n' + bytes((1, 2, 3, 5, 6, 7, 8, 9, 10))
                            rows[3][3], rows[3][-2], rows[3][-1] = '3', '20', '8932618228927118508'
                    (bundle / 'floor.ppm').write_bytes(image)
                    self.save(bundle=bundle, rows=rows)
                before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
                output = self.root / f'not-created-{index}' / 'review.html'
                message = 'camera differs' if kind == 'camera' else 'output extent differs'
                with patch.object(report, 'compare_pixels', side_effect=AssertionError('premature comparison')), \
                     patch.object(report, 'png', side_effect=AssertionError('premature PNG')), \
                     patch.object(report, 'compute_metrics', side_effect=AssertionError('premature luminance')), \
                     patch.object(report, 'crop_pixels', side_effect=AssertionError('premature crop')):
                    with self.assertRaisesRegex(ValueError, message):
                        report.write_report(self.bundle, output, baseline=baseline,
                                            regions_file=profile, change_map=True)
                self.assertFalse(output.parent.exists())
                self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})
                self.assertEqual(profile.read_bytes(), profile_bytes)

    def test_region_profile_numeric_spellings_and_signed_zero_are_equivalent(self):
        baseline = self.baseline()
        document = self.profile_document()
        document['regions'][0]['camera'] = {'eye': [-0.0, 1.6500, 4.5], 'target': [0.0, 1.35, -5.0]}
        profile = self.save_profile(document)
        # Exercise noncanonical JSON decimal/exponent spellings as well.
        profile.write_text(profile.read_text().replace('1.65', '165e-2').replace('-5.0', '-5e0'))
        report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile)
        self.assertIn('Region changed pixels: 0 / 1', self.output.read_text())

    def test_region_profile_parser_rejects_malformed_versioned_input(self):
        valid = self.profile_document()
        cases = []
        for key, value in [('schema', 'proc2b.inspection-regions.v3'), ('schema', None),
                           ('regions', []), ('regions', {}), ('extra', 1)]:
            document = copy.deepcopy(valid)
            document[key] = value
            cases.append(document)
        for key, value in [('view', 'orbit'), ('imageWidth', 0), ('imageWidth', 8193),
                           ('imageWidth', True), ('imageHeight', 1.0), ('x', -1), ('x', True),
                           ('width', 0), ('width', 2), ('height', 2), ('extra', 0),
                           ('camera', None), ('camera', {'eye': [0, 1, 2]}),
                           ('camera', {'eye': [0, 1], 'target': [0, 1, 2]}),
                           ('camera', {'eye': [0, 1, 2], 'target': [0, 1, 2]}),
                           ('camera', {'eye': [0, 1, 2], 'target': [0, 1, 3], 'up': [0, 1, 0]})]:
            document = copy.deepcopy(valid)
            document['regions'][0][key] = value
            cases.append(document)
        for value in (True, None, '1', float('nan'), float('inf'), -float('inf'), 10 ** 400):
            document = copy.deepcopy(valid)
            document['regions'][0]['camera']['eye'][0] = value
            cases.append(document)
        for version, missing in ((2, 'camera'), (2, 'width'), (1, 'height')):
            document = self.profile_document(version=version)
            del document['regions'][0][missing]
            cases.append(document)
        duplicate = copy.deepcopy(valid)
        duplicate['regions'] *= 2
        cases.append(duplicate)
        too_many = copy.deepcopy(valid)
        too_many['regions'] *= 5
        cases.append(too_many)
        v1_with_camera = copy.deepcopy(valid)
        v1_with_camera['schema'] = 'proc2b.inspection-regions.v1'
        cases.append(v1_with_camera)
        for index, document in enumerate(cases):
            with self.subTest(case=index):
                profile = self.save_profile(document)
                before = profile.read_bytes()
                with self.assertRaises(ValueError):
                    report.read_region_profile(profile)
                self.assertEqual(profile.read_bytes(), before)
        raw = json.dumps(valid)
        malformed = [raw.replace('"schema":', '"schema": "duplicate", "schema":', 1),
                     raw.replace('"x": 1', '"x": 0, "x": 1'),
                     raw.replace('"eye":', '"eye": [0, 0, 0], "eye":', 1),
                     '{', '[' * 1100 + '0' + ']' * 1100, b'\xff']
        for value in malformed:
            with self.subTest(raw=repr(value)[:80]):
                profile = self.root / 'selection.json'
                profile.write_bytes(value if isinstance(value, bytes) else value.encode())
                with self.assertRaises(ValueError):
                    report.read_region_profile(profile)

    def test_region_profile_input_budget_and_regular_file_contract(self):
        profile = self.save_profile(self.profile_document())
        raw = profile.read_bytes()
        profile.write_bytes(raw + b' ' * (8192 - len(raw)))
        self.assertEqual(report.read_region_profile(profile)['front'].camera, (0, 1.65, 4.5, 0, 1.35, -5))
        profile.write_bytes(profile.read_bytes() + b' ')
        with self.assertRaisesRegex(ValueError, 'budget exceeded'):
            report.read_region_profile(profile)
        profile.write_bytes(raw)
        link = self.root / 'linked.json'
        link.symlink_to(profile)
        for invalid in (link, self.root, self.root / 'absent.json'):
            with self.subTest(path=invalid), self.assertRaises(ValueError):
                report.read_region_profile(invalid)

    def test_region_profile_cannot_bypass_pair_eligibility(self):
        baseline = self.baseline()
        original = copy.deepcopy(self.rows)
        for version in (1, 2):
            profile = self.save_profile(self.profile_document(version=version))
            for kind in ('animation', 'taa', 'autoExposure', 'samples', 'camera'):
                with self.subTest(version=version, blocker=kind):
                    rows = copy.deepcopy(original)
                    prefix = PREFIX
                    if kind == 'animation':
                        prefix = PREFIX.replace('# animate\t0\n', '# animate\t1\n')
                    else:
                        column, value = {'taa': (13, '1'), 'autoExposure': (14, '1'),
                                         'samples': (11, '2'), 'camera': (17, '1')}[kind]
                        rows[0][column] = value
                    self.save(prefix, rows=rows)
                    # Other views can remain eligible; intercept just the region
                    # comparison, whose blockers must be retained unchanged.
                    self.output.unlink(missing_ok=True)
                    if kind == 'camera' and version == 2:
                        with self.assertRaisesRegex(ValueError, 'camera differs'):
                            report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile)
                        continue
                    with patch.object(report, 'compare_pixels', wraps=report.compare_pixels) as compare:
                        report.write_report(self.bundle, self.output, baseline=baseline,
                                            regions_file=profile, change_map=True)
                    page = self.output.read_text()
                    self.assertIn('Region pixel metrics withheld:', page)
                    self.assertNotIn('Region changed pixels:', page)
                    self.assertNotIn('front region changed-pixel map', page)
                    self.assertFalse(any(call.args[0].width == 1 for call in compare.call_args_list))

    def test_region_profile_selection_and_publication_are_exclusive(self):
        baseline = self.baseline()
        profile = self.save_profile(self.profile_document())
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        raw = profile.read_bytes()
        output = self.root / 'not-created' / 'review.html'
        for kwargs in ({'regions_file': profile},
                       {'baseline': baseline, 'regions_file': profile,
                        'regions': {'front': report.ReviewRegion(0, 0, 1, 1)}}):
            with self.subTest(kwargs=kwargs), self.assertRaises(ValueError):
                report.write_report(self.bundle, output, **kwargs)
            self.assertFalse(output.parent.exists())
        def occupied(_pending, destination):
            destination.write_bytes(b'other review wins')
            raise FileExistsError('injected exclusive publication race')
        with patch.object(report.os, 'link', side_effect=occupied), self.assertRaises(FileExistsError):
            report.write_report(self.bundle, output, baseline=baseline, regions_file=profile)
        self.assertEqual(output.read_bytes(), b'other review wins')
        self.assertEqual(list(output.parent.iterdir()), [output])
        self.assertEqual(profile.read_bytes(), raw)
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})

    def test_profile_mismatch_review_keeps_rectangles_and_scopes_metric_blockers(self):
        baseline = self.baseline()
        document = self.profile_document()
        document['regions'][0]['imageWidth'] = 3
        document['regions'][0]['camera']['eye'][0] = 1
        document['regions'].append(self.profile_document(view='floor')['regions'][0])
        profile = self.save_profile(document)
        raw = profile.read_bytes()
        before = {p: self.bundle_bytes(p) for p in (baseline, self.bundle)}
        output = self.root / 'review-new-pair' / 'review.html'
        # Existing default still refuses the stale saved binding before output.
        with self.assertRaisesRegex(ValueError, 'output extent differs'):
            report.write_report(self.bundle, output, baseline=baseline, regions_file=profile)
        self.assertFalse(output.parent.exists())
        report.write_report(self.bundle, output, baseline=baseline, regions_file=profile,
                            review_profile_mismatch=True, change_map=True)
        page = output.read_text()
        self.assertIn('Profile mismatch review:', page)
        self.assertIn('no scaling or camera remapping', page)
        self.assertIn('Saved profile / baseline capture', page)
        self.assertIn('Saved profile / candidate capture', page)
        self.assertEqual(page.count('<th scope="col">Saved profile</th>'), 2)
        self.assertIn('<th scope="col">Baseline capture</th>', page)
        self.assertIn('<th scope="col">Candidate capture</th>', page)
        self.assertNotIn('coordinates match both bundles', page)
        front = page.split('<h2>Front</h2>', 1)[1].split('</section>', 1)[0]
        floor = page.split('<h2>Floor</h2>', 1)[1].split('</section>', 1)[0]
        for side in ('baseline', 'candidate'):
            self.assertIn(f'saved profile output extent differs from {side}', front)
            self.assertIn(f'saved profile camera differs from {side}', front)
        self.assertIn('Changed pixels: 0 / 2', front)  # Whole images still form an eligible pair.
        self.assertIn('Inspect source region: (1, 0), 1 × 1 pixels', front)
        self.assertIn('Region pixel metrics withheld:', front)
        self.assertNotIn('Region changed pixels:', front)
        self.assertNotIn('front region changed-pixel map', front)
        self.assertIn('Region changed pixels: 0 / 1', floor)
        self.assertNotIn('class="profile-mismatch"', floor)
        # The download is a NEW candidate-bound selection, never a rewrite of
        # the old intent; both independently specified rectangles remain fixed.
        expected = self.profile_document()
        expected['regions'].append(self.profile_document(view='floor')['regions'][0])
        self.assertEqual(json.loads(self.downloaded_profile(page)), expected)
        self.assertEqual(page.count('class="region-crop"'), 4)
        self.assertEqual(profile.read_bytes(), raw)
        self.assertEqual(before, {p: self.bundle_bytes(p) for p in before})

    def test_profile_mismatch_review_preserves_pair_and_temporal_gates(self):
        baseline = self.baseline()
        document = self.profile_document()
        document['regions'][0]['camera']['eye'][0] = 99
        profile = self.save_profile(document)
        original = copy.deepcopy(self.rows)
        for kind in ('animation', 'taa', 'autoExposure', 'samples', 'camera'):
            with self.subTest(blocker=kind):
                rows = copy.deepcopy(original)
                prefix = PREFIX
                if kind == 'animation':
                    prefix = PREFIX.replace('# animate\t0\n', '# animate\t1\n')
                else:
                    column, value = {'taa': (13, '1'), 'autoExposure': (14, '1'),
                                     'samples': (11, '2'), 'camera': (17, '1')}[kind]
                    rows[0][column] = value
                self.save(prefix, rows=rows)
                self.output.unlink(missing_ok=True)
                with patch.object(report, 'compare_pixels', wraps=report.compare_pixels) as compare:
                    report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile,
                                        review_profile_mismatch=True, change_map=True)
                front = self.output.read_text().split('<h2>Front</h2>', 1)[1].split('</section>', 1)[0]
                self.assertIn('Pixel metrics withheld:', front)
                self.assertIn('Region pixel metrics withheld:', front)
                self.assertIn('saved profile camera differs from candidate', front)
                self.assertNotIn('Region changed pixels:', front)
                self.assertFalse(any(call.args[0].width == 1 for call in compare.call_args_list))

    def test_profile_mismatch_review_still_preflights_all_region_bounds(self):
        baseline = self.baseline()
        document = self.profile_document(view='floor')
        document['regions'][0]['imageWidth'] = 3
        document['regions'][0]['x'] = 2  # Valid in the old profile, outside both current images.
        profile = self.save_profile(document)
        output = self.root / 'not-created' / 'review.html'
        with patch.object(report, 'compare_pixels', side_effect=AssertionError('premature comparison')), \
             patch.object(report, 'png', side_effect=AssertionError('premature PNG')), \
             patch.object(report, 'crop_pixels', side_effect=AssertionError('premature crop')), \
             patch.object(report, 'compute_metrics', side_effect=AssertionError('premature luminance')):
            with self.assertRaisesRegex(ValueError, 'region lies outside source pixels'):
                report.write_report(self.bundle, output, baseline=baseline, regions_file=profile,
                                    review_profile_mismatch=True)
        self.assertFalse(output.parent.exists())

    def test_profile_mismatch_review_matching_profiles_retain_existing_output(self):
        baseline = self.baseline()
        for version in (1, 2):
            with self.subTest(version=version):
                profile = self.save_profile(self.profile_document(version=version))
                self.output.unlink(missing_ok=True)
                report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile)
                strict = self.output.read_bytes()
                self.output.unlink()
                report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile,
                                    review_profile_mismatch=True)
                self.assertEqual(self.output.read_bytes(), strict)
                self.assertNotIn('Profile mismatch review:', self.output.read_text())
        # V1 cannot invent a camera binding when its saved extent is stale.
        document = self.profile_document(version=1)
        document['regions'][0]['imageWidth'] = 3
        profile = self.save_profile(document)
        self.output.unlink()
        report.write_report(self.bundle, self.output, baseline=baseline, regions_file=profile,
                            review_profile_mismatch=True)
        page = self.output.read_text()
        self.assertIn('saved profile output extent differs', page)
        self.assertNotIn('saved profile camera differs', page)
        self.assertNotIn('coordinates match both bundles', page)

    def test_profile_mismatch_review_requires_explicit_saved_profile_and_valid_cli(self):
        baseline = self.baseline()
        output = self.root / 'not-created' / 'review.html'
        for kwargs in ({}, {'baseline': baseline},
                       {'baseline': baseline, 'regions': {'front': report.ReviewRegion(0, 0, 1, 1)}}):
            with self.subTest(kwargs=kwargs), self.assertRaisesRegex(ValueError, 'requires --regions-file'):
                report.write_report(self.bundle, output, review_profile_mismatch=True, **kwargs)
            self.assertFalse(output.parent.exists())
        document = self.profile_document()
        document['regions'][0]['camera']['eye'][0] = 1
        profile = self.save_profile(document)
        args = [sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'), str(self.bundle),
                '--output', str(output), '--review-profile-mismatch']
        for extra in ([], ['--baseline', str(baseline)], ['--regions-file', str(profile)]):
            result = subprocess.run(args + extra, cwd=ROOT, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('inspection review failed:', result.stderr)
            self.assertFalse(output.parent.exists())
        result = subprocess.run(args + ['--baseline', str(baseline), '--regions-file', str(profile)],
                                cwd=ROOT, capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn('Profile mismatch review:', output.read_text())

    def test_comparison_preflights_all_pair_shapes_before_image_work(self):
        tour = report.read_tour(self.bundle)
        malformed = (tour.views[:-1], tour.views + (tour.views[-1],),
                     tour.views[:-1] + (replace(tour.views[-1], name='garden'),))
        for views in malformed:
            with self.subTest(names=[view.name for view in views]):
                with patch.object(report, 'compare_pixels', side_effect=AssertionError('premature comparison')), \
                     patch.object(report, 'png', side_effect=AssertionError('premature encoding')), \
                     patch.object(report, 'compute_metrics', side_effect=AssertionError('premature luminance')):
                    with self.assertRaises(ValueError):
                        report.render_comparison(replace(tour, views=views), self.bundle, tour, self.bundle)

    def test_image_preparation_reuses_pixels_without_pooling_capture_facts(self):
        baseline = self.baseline()
        for index, row in enumerate(self.rows):
            row[2], row[15], row[17] = '99', str(100 + index), '1'
        self.save()
        before = report.read_tour(baseline)
        after = report.read_tour(self.bundle)
        with patch.object(report, 'png', wraps=report.png) as encode, \
             patch.object(report, 'compute_metrics', wraps=report.compute_metrics) as metrics:
            page = report.render_comparison(after, self.bundle, before, baseline)
            self.assertEqual((encode.call_count, metrics.call_count), (1, 1))
            self.assertEqual(page.count('data:image/png;base64,'), 8)
            self.assertEqual(page.count('renderer 99;'), 4)
            self.assertEqual(page.count('renderer 7;'), 4)
            self.assertEqual(page.count('Eye (1.0, 1.65, 4.5)'), 4)
            self.assertEqual(page.count('Eye (0.0, 1.65, 4.5)'), 4)
            for index in range(4):
                self.assertIn(f'Living time {100 + index};', page)
            # Reuse ends with this call. A second report prepares its own image.
            self.assertEqual(report.render_comparison(after, self.bundle, before, baseline), page)
            self.assertEqual((encode.call_count, metrics.call_count), (2, 2))

    def test_image_preparation_distinguishes_changed_pixels_and_extents(self):
        baseline = self.baseline()
        (self.bundle / 'front.ppm').write_bytes(b'P6\n2 1\n255\n' + bytes((7, 2, 3, 5, 6, 7)))
        self.rows[0][-1] = '6053740773746438346'
        self.save()
        before, after = report.read_tour(baseline), report.read_tour(self.bundle)
        with patch.object(report, 'png', wraps=report.png) as encode, \
             patch.object(report, 'compute_metrics', wraps=report.compute_metrics) as metrics:
            page = report.render_comparison(after, self.bundle, before, baseline)
            self.assertEqual((encode.call_count, metrics.call_count), (2, 2))
            self.assertIn('Changed pixels: 1 / 2 (50.0000%)', page)
            self.assertEqual(page.count('data:image/png;base64,'), 8)
        # Equal bytes arranged into another shape are another image, not a hit.
        view = replace(after.views[1], image=report.PpmImage(1, 2, PIXELS))
        tour = replace(after, views=(view,) + after.views[1:])
        with patch.object(report, 'png', wraps=report.png) as encode, \
             patch.object(report, 'compute_metrics', wraps=report.compute_metrics) as metrics:
            page = report.render_report(tour, self.bundle)
            self.assertEqual((encode.call_count, metrics.call_count), (2, 2))
            dimensions = [struct.unpack_from('!II', base64.b64decode(value), 16)
                          for value in re.findall(r'src="data:image/png;base64,([^"]+)"', page)]
            self.assertEqual(dimensions, [(1, 2), (2, 1), (2, 1), (2, 1)])

    def test_region_profile_cli_rejects_invalid_or_ambiguous_selection(self):
        baseline = self.baseline()
        profile = self.save_profile(self.profile_document())
        output = self.root / 'not-created' / 'review.html'
        args = [sys.executable, '-B', str(ROOT / 'tools/report_inspection_tour.py'), str(self.bundle),
                '--regions-file', str(profile), '--output', str(output)]
        for extra in ([], ['--baseline', str(baseline), '--region', 'front:0,0,1,1']):
            result = subprocess.run(args + extra, cwd=ROOT, capture_output=True, text=True, timeout=5)
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn('inspection review failed:', result.stderr)
            self.assertFalse(output.parent.exists())
        document = self.profile_document()
        document['regions'][0]['camera']['eye'][0] = 1
        self.save_profile(document)
        result = subprocess.run(args + ['--baseline', str(baseline)], cwd=ROOT,
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn('region profile camera differs', result.stderr)
        self.assertFalse(output.parent.exists())


if __name__ == '__main__':
    unittest.main()

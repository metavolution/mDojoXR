#!/usr/bin/env python3
"""Qualify frozen water Methods captures and optionally compare PNG regions."""

import argparse
import io
import itertools
import json
import math
import os
import re
import stat
import struct
import sys
from pathlib import Path


_DIGEST = re.compile(r"fnv1a64:[0-9a-f]{16}\Z")
_MAX_FILE_BYTES = 128 * 1024 * 1024
_MAX_PIXELS = 32_000_000
_MAX_METADATA_BYTES = 4 * 1024 * 1024
_MAX_ROIS = 64


def _object(value, name):
    if not isinstance(value, dict):
        raise ValueError(f"{name} must be an object")
    return value


def _field(obj, key, name):
    if key not in obj:
        raise ValueError(f"{name}.{key} is missing")
    return obj[key]


def _positive_int(value, name):
    if type(value) is not int or value <= 0:
        raise ValueError(f"{name} must be a positive integer")
    return value


def _number(value, name, *, positive=False):
    if type(value) not in (int, float):
        raise ValueError(f"{name} must be a finite number")
    try:
        finite = math.isfinite(value)
    except OverflowError:
        finite = False
    if not finite or (value <= 0 if positive else value < 0):
        raise ValueError(f"{name} must be finite and {'positive' if positive else 'nonnegative'}")
    return value


def _finite(value, name):
    if type(value) not in (int, float):
        raise ValueError(f"{name} must be a finite number")
    try:
        finite = math.isfinite(value)
    except OverflowError:
        finite = False
    if not finite:
        raise ValueError(f"{name} must be a finite number")
    return value


def _extent(value, name):
    if not isinstance(value, list) or len(value) != 2:
        raise ValueError(f"{name} must contain two positive integers")
    return [_positive_int(v, f"{name}[{i}]") for i, v in enumerate(value)]


def _digest(value, name):
    if (not isinstance(value, str) or not _DIGEST.fullmatch(value)
            or value == 'fnv1a64:0000000000000000'):
        raise ValueError(f"{name} must be a nonzero lowercase fnv1a64 digest")
    return value


def _require(value, expected, name):
    # Equality alone accepts True as 1 in Python.
    if type(value) is not type(expected) or value != expected:
        raise ValueError(f"{name} must be {expected!r}")


def _boolean(value, name):
    if type(value) is not bool:
        raise ValueError(f'{name} must be a boolean')
    return value


def _pipeline(value, name):
    pipeline = _object(value, name)
    shaders = _object(_field(pipeline, 'shaders', name), f'{name}.shaders')
    normalized = {}
    for stage in ('vertex', 'fragment'):
        stage_name = f'{name}.shaders.{stage}'
        module = _object(_field(shaders, stage, f'{name}.shaders'), stage_name)
        count = _positive_int(_field(module, 'byteCount', stage_name), f'{stage_name}.byteCount')
        digest = _field(module, 'sha256', stage_name)
        if count % 4 or not isinstance(digest, str) or not re.fullmatch(r'[0-9a-f]{64}', digest):
            raise ValueError(f'{stage_name} must have a SPIR-V byte count and lowercase SHA-256')
        normalized[stage] = {'byteCount': count, 'sha256': digest}
    sname = f'{name}.specialization'
    spec = _object(_field(pipeline, 'specialization', name), sname)
    low = _field(spec, 'enabledEffects0To63', sname)
    high = _field(spec, 'enabledEffects64To67', sname)
    if not isinstance(low, str) or not re.fullmatch(r'[0-9a-f]{16}', low):
        raise ValueError(f'{sname}.enabledEffects0To63 must be 16 lowercase hex digits')
    if type(high) is not int or not 0 <= high <= 15:
        raise ValueError(f'{sname}.enabledEffects64To67 must be an integer from 0 to 15')
    software = _boolean(_field(spec, 'softwareSrgbEncode', sname), f'{sname}.softwareSrgbEncode')
    return {'shaders': normalized, 'specialization': {'enabledEffects0To63': low,
            'enabledEffects64To67': high, 'softwareSrgbEncode': software}}


def _output(value, name, generation, exposure):
    output = _object(value, name)
    if _positive_int(_field(output, 'targetGeneration', name), f'{name}.targetGeneration') != generation:
        raise ValueError(f'{name}.targetGeneration does not match accepted presentation')
    dname = f'{name}.displayCore'
    display = _object(_field(output, 'displayCore', name), dname)
    if _positive_int(_field(display, 'targetGeneration', dname), f'{dname}.targetGeneration') != generation:
        raise ValueError(f'{dname}.targetGeneration does not match accepted presentation')
    display_state = {}
    for key in ('manualExposure', 'bloomStrength', 'vignetteStrength', 'vignetteInner',
                'vignetteOuter', 'fxaaStrength', 'fxaaEdgeThreshold', 'fxaaEdgeThresholdMin',
                'fxaaSubpix', 'autoExposureMinLogLum', 'autoExposureMaxLogLum'):
        display_state[key] = _finite(_field(display, key, dname), f'{dname}.{key}')
    curve = _field(display, 'toneMapCurveId', dname)
    if type(curve) is not int:
        raise ValueError(f'{dname}.toneMapCurveId must be an integer')
    display_state['toneMapCurveId'] = curve
    _require(_field(display, 'autoExposureEnabled', dname), False, f'{dname}.autoExposureEnabled')
    if display_state['manualExposure'] != exposure:
        raise ValueError(f'{dname}.manualExposure must equal comparison exposure')
    native_format = _positive_int(_field(output, 'nativeColorFormat', name), f'{name}.nativeColorFormat')
    shader = _boolean(_field(output, 'shaderSrgbEncode', name), f'{name}.shaderSrgbEncode')
    _require(_field(output, 'attachmentSrgbEncodeKnown', name), True, f'{name}.attachmentSrgbEncodeKnown')
    attachment = _boolean(_field(output, 'attachmentSrgbEncode', name), f'{name}.attachmentSrgbEncode')
    if shader == attachment:
        raise ValueError(f'{name} must encode sRGB exactly once')
    if ((native_format in (43, 50, 57) and not attachment)
            or (native_format in (37, 44, 51, 58, 64) and attachment)
            or native_format not in (37, 43, 44, 50, 51, 57, 58, 64)):
        raise ValueError(f'{name}.nativeColorFormat does not match the known attachment encoding')
    composed = _boolean(_field(output, 'composedImageAa', name), f'{name}.composedImageAa')
    final = _pipeline(_field(output, 'final', name), f'{name}.final')
    if final['specialization']['softwareSrgbEncode'] != shader:
        raise ValueError(f'{name}.final specialization does not match shader encoding')
    composition = _field(output, 'composition', name)
    if composed:
        composition = _pipeline(composition, f'{name}.composition')
        if composition['specialization']['softwareSrgbEncode']:
            raise ValueError(f'{name}.composition must not encode sRGB')
    elif composition is not None:
        raise ValueError(f'{name}.composition must be null without composed image AA')
    return {'displayCore': display_state, 'nativeColorFormat': native_format,
            'shaderSrgbEncode': shader, 'attachmentSrgbEncode': attachment,
            'composedImageAa': composed, 'final': final, 'composition': composition}


def _validate(document, label):
    top = _object(document, label)
    _require(_field(top, 'schema', label), 'water-methods-capture-v1', f'{label}.schema')
    serial = _positive_int(_field(top, 'submissionSerial', label), f'{label}.submissionSerial')
    image_extent = [_positive_int(_field(top, key, label), f'{label}.{key}')
                    for key in ('imageWidth', 'imageHeight')]
    presentation = _object(_field(top, 'submissionPresentation', label), f'{label}.submissionPresentation')
    pname = f'{label}.submissionPresentation'
    generation = _positive_int(_field(presentation, 'targetGeneration', pname), f'{pname}.targetGeneration')
    scene_extent = _extent(_field(presentation, 'sceneExtent', pname), f'{pname}.sceneExtent')
    output_extent = _extent(_field(presentation, 'outputExtent', pname), f'{pname}.outputExtent')
    if output_extent != image_extent:
        raise ValueError(f'{pname}.outputExtent does not match image dimensions')
    samples = _positive_int(_field(presentation, 'sceneSamples', pname), f'{pname}.sceneSamples')
    if samples not in (1, 4):
        raise ValueError(f'{pname}.sceneSamples must be 1 or 4')
    translucent = _positive_int(_field(presentation, 'translucentSamples', pname),
                                f'{pname}.translucentSamples')
    if translucent != samples:
        raise ValueError(f'{pname}.translucentSamples must equal sceneSamples')

    name = f'{label}.comparison'
    c = _object(_field(top, 'comparison', label), name)
    _require(_field(c, 'schema', name), 'water-methods-comparison-v2', f'{name}.schema')
    if _positive_int(_field(c, 'submissionSerial', name), f'{name}.submissionSerial') != serial:
        raise ValueError(f'{name}.submissionSerial does not match accepted submission')
    if _positive_int(_field(c, 'targetGeneration', name), f'{name}.targetGeneration') != generation:
        raise ValueError(f'{name}.targetGeneration does not match accepted presentation')
    _positive_int(_field(c, 'renderSequence', name), f'{name}.renderSequence')
    for key, expected in (('paused', True), ('renderMode', 'uniform'),
                          ('transport', 'host'), ('particleMode', 'surface'),
                          ('waterLook', 'physics'), ('opticalDebug', 'off')):
        _require(_field(c, key, name), expected, f'{name}.{key}')
    exposure = _number(_field(c, 'exposure', name), f'{name}.exposure', positive=True)
    output = _output(_field(c, 'output', name), f'{name}.output', generation, exposure)
    host = _digest(_field(c, 'hostFingerprint', name), f'{name}.hostFingerprint')
    device = _digest(_field(c, 'deviceFingerprint', name), f'{name}.deviceFingerprint')
    shader = _digest(_field(c, 'shaderFingerprint', name), f'{name}.shaderFingerprint')
    camera = _object(_field(c, 'camera', name), f'{name}.camera')
    matrices = []
    for key in ('view', 'projection'):
        matrix = _field(camera, key, f'{name}.camera')
        if not isinstance(matrix, list) or len(matrix) != 16:
            raise ValueError(f'{name}.camera.{key} must contain 16 finite numbers')
        matrices.append([_finite(v, f'{name}.camera.{key}[{i}]') for i, v in enumerate(matrix)])
    tanks = _field(c, 'tanks', name)
    if not isinstance(tanks, list) or len(tanks) != 6:
        raise ValueError(f'{name}.tanks must contain six ordered tanks')
    tank_state = []
    for i, item in enumerate(tanks):
        tname = f'{name}.tanks[{i}]'
        tank = _object(item, tname)
        _require(_field(tank, 'index', tname), i, f'{tname}.index')
        _positive_int(_field(tank, 'sourceGeneration', tname), f'{tname}.sourceGeneration')
        tank_state.append((_number(_field(tank, 'observedTime', tname), f'{tname}.observedTime'),
                           _number(_field(tank, 'sceneTime', tname), f'{tname}.sceneTime'),
                           _digest(_field(tank, 'contentFingerprint', tname), f'{tname}.contentFingerprint')))
    capname = f'{name}.capture'
    cap = _object(_field(c, 'capture', name), capname)
    mode = _field(cap, 'mode', capname)
    if type(mode) is not str or mode not in ('half', 'full-reference'):
        raise ValueError(f'{capname}.mode must be half or full-reference')
    capture_extent = _extent(_field(cap, 'extent', capname), f'{capname}.extent')
    mips = _positive_int(_field(cap, 'mipLevels', capname), f'{capname}.mipLevels')
    if mips > 3:
        raise ValueError(f'{capname}.mipLevels must be between 1 and 3')
    expected_extent = ([max(1, dimension // 2) for dimension in scene_extent]
                       if mode == 'half' else scene_extent)
    if capture_extent != expected_extent:
        raise ValueError(f'{capname}.extent does not match the capture policy')
    width, height = expected_extent
    expected_mips = 1
    while expected_mips < 3 and (width > 1 or height > 1):
        width, height = max(1, width // 2), max(1, height // 2)
        expected_mips += 1
    if mips != expected_mips:
        raise ValueError(f'{capname}.mipLevels does not match the capture policy')
    _require(_field(cap, 'depthEncoding', capname),
             'scalar' if samples == 1 else 'sample-interval', f'{capname}.depthEncoding')
    return {'samples': samples, 'sceneExtent': scene_extent, 'outputExtent': output_extent,
            'exposure': exposure, 'hostFingerprint': host, 'deviceFingerprint': device,
            'shaderFingerprint': shader,
            'camera': matrices, 'tanks': tank_state, 'output': output,
            'capture': {'mode': mode, 'extent': capture_extent, 'mipLevels': mips}}


def check_pair(left, right):
    """Return a metadata match report, or raise ValueError for any rejection."""
    a, b = _validate(left, 'left'), _validate(right, 'right')
    if {a['samples'], b['samples']} != {1, 4}:
        raise ValueError('pair must contain exactly one 1x and one 4x capture')
    for key in a:
        if key != 'samples' and a[key] != b[key]:
            raise ValueError(f'pair differs in {key}')
    return {'status': 'matched', 'scope': 'metadata only; pixel correctness is not assessed',
            'samples': [a['samples'], b['samples']], 'imageExtent': a['outputExtent']}


def _roi(value):
    try:
        name, coords = value.split(':', 1)
        if len(name) > 64 or not name or not re.fullmatch(r'[A-Za-z][A-Za-z0-9_-]*', name):
            raise ValueError()
        parts = coords.split(',')
        if len(parts) != 4 or any(not re.fullmatch(r'[0-9]+', p) for p in parts):
            raise ValueError()
        x, y, width, height = map(int, parts)
        if width <= 0 or height <= 0:
            raise ValueError()
        return name, [x, y, width, height]
    except ValueError:
        raise ValueError(f'invalid ROI {value!r}; expected NAME:x,y,w,h with positive size') from None


def _validate_rois(rois, extent):
    if (not isinstance(rois, dict) or len(rois) > _MAX_ROIS
            or not {'shallow', 'particles'} <= rois.keys()):
        raise ValueError('ROIs named shallow and particles are required')
    for name, rect in rois.items():
        if (not isinstance(name, str) or len(name) > 64 or not re.fullmatch(r'[A-Za-z][A-Za-z0-9_-]*', name)
                or not isinstance(rect, (list, tuple)) or len(rect) != 4
                or any(type(v) is not int for v in rect)):
            raise ValueError(f'invalid ROI {name!r}')
        x, y, width, height = rect
        if x < 0 or y < 0 or width <= 0 or height <= 0 or x + width > extent[0] or y + height > extent[1]:
            raise ValueError(f'ROI {name!r} is outside the image or has invalid size')


def _image_bytes(document, sidecar_path, extent):
    name = 'capturedImage'
    metadata = _object(_field(document, name, 'capture'), name)
    filename = _field(metadata, 'file', name)
    if (not isinstance(filename, str) or not filename or filename in ('.', '..')
            or '/' in filename or '\\' in filename or ':' in filename or Path(filename).is_absolute()
            or not filename.endswith('.png') or '\0' in filename):
        raise ValueError('capturedImage.file must be a PNG basename')
    _require(_field(metadata, 'format', name), 'png-rgba8', f'{name}.format')
    dimensions = [_positive_int(_field(metadata, key, name), f'{name}.{key}') for key in ('width', 'height')]
    if dimensions != extent or dimensions[0] * dimensions[1] > _MAX_PIXELS:
        raise ValueError('capturedImage dimensions mismatch or exceed the pixel limit')
    count = _positive_int(_field(metadata, 'fileBytes', name), f'{name}.fileBytes')
    if count > _MAX_FILE_BYTES:
        raise ValueError('capturedImage exceeds the file size limit')
    _require(_field(metadata, 'fingerprintAlgorithm', name), 'fnv1a64-size-prefixed-v1',
             f'{name}.fingerprintAlgorithm')
    fingerprint = _field(metadata, 'contentFingerprint', name)
    if not isinstance(fingerprint, str) or not _DIGEST.fullmatch(fingerprint):
        raise ValueError('capturedImage.contentFingerprint must be a lowercase fnv1a64 digest')
    path = Path(sidecar_path).parent / filename
    if not hasattr(os, 'O_NOFOLLOW'):
        raise ValueError('image comparison requires no-follow file opening')
    flags = os.O_RDONLY | os.O_NOFOLLOW | getattr(os, 'O_NONBLOCK', 0)
    fd = os.open(path, flags)
    with os.fdopen(fd, 'rb') as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size != count:
            raise ValueError('capturedImage is not a regular file of the recorded size')
        data = stream.read(count + 1)
    if len(data) != count:
        raise ValueError('capturedImage file size changed while reading')
    h = 14695981039346656037
    for byte in itertools.chain(struct.pack('<Q', count), data):
        h = ((h ^ byte) * 1099511628211) & 0xffffffffffffffff
    if fingerprint != f'fnv1a64:{h:016x}':
        raise ValueError('capturedImage fingerprint does not match file bytes')
    if (len(data) < 33 or data[:8] != b'\x89PNG\r\n\x1a\n' or data[8:16] != b'\x00\x00\x00\rIHDR'):
        raise ValueError('capturedImage must be a PNG with an IHDR')
    width, height, depth, color = struct.unpack('>IIBB', data[16:26])
    if [width, height] != extent or depth != 8 or color != 6:
        raise ValueError('capturedImage must be an 8-bit RGBA PNG with matching dimensions')
    return data


def compare_images(leftdoc, rightdoc, leftpath, rightpath, rois):
    """Compare bounded regions of verified captures after the metadata gate passes."""
    report = check_pair(leftdoc, rightdoc)
    _validate_rois(rois, report['imageExtent'])
    left_bytes = _image_bytes(leftdoc, leftpath, report['imageExtent'])
    right_bytes = _image_bytes(rightdoc, rightpath, report['imageExtent'])
    try:
        from PIL import Image, ImageChops
    except ImportError as exc:
        raise ValueError('image comparison requires Pillow') from exc
    try:
        # Verify checks PNG chunk CRCs; decode from the same immutable bytes.
        for data in (left_bytes, right_bytes):
            with Image.open(io.BytesIO(data)) as image:
                if image.format != 'PNG' or image.mode != 'RGBA' or list(image.size) != report['imageExtent']:
                    raise ValueError('capturedImage is not a matching RGBA PNG')
                image.verify()
        with Image.open(io.BytesIO(left_bytes)) as left, Image.open(io.BytesIO(right_bytes)) as right:
            left.load()
            right.load()
            metrics = {}
            for name, (x, y, width, height) in rois.items():
                box = (x, y, x + width, y + height)
                with left.crop(box) as a, right.crop(box) as b, ImageChops.difference(a, b) as diff:
                    bands = diff.split()
                    try:
                        histograms = [band.histogram() for band in bands]
                        sums = [sum(i * count for i, count in enumerate(hist)) for hist in histograms]
                        maximum = max((i for hist in histograms[:3] for i, count in enumerate(hist) if count), default=0)
                        with ImageChops.lighter(bands[0], bands[1]) as rg:
                            with ImageChops.lighter(rg, bands[2]) as changed:
                                bbox = changed.getbbox()
                                changed_pixels = width * height - changed.histogram()[0]
                        metrics[name] = {'pixelCount': width * height,
                            'rgbMeanAbsoluteError8': sum(sums[:3]) / (3 * width * height),
                            'rgbMaxAbsoluteError8': maximum, 'changedRgbPixels': changed_pixels,
                            'alphaMeanAbsoluteError8': sums[3] / (width * height),
                            'alphaMismatchPixels': width * height - histograms[3][0],
                            'changedRgbBoundingBox': ([bbox[0] + x, bbox[1] + y, bbox[2] + x, bbox[3] + y]
                                                      if bbox else None)}
                    finally:
                        for band in bands:
                            band.close()
    except (OSError, EOFError, SyntaxError, Image.DecompressionBombError) as exc:
        raise ValueError(f'invalid capturedImage PNG: {exc}') from exc
    report['scope'] = 'encoded 8-bit RGB and alpha differences within ROIs; pixel correctness is not assessed'
    report['rois'] = rois
    report['metrics'] = metrics
    return report


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f'duplicate JSON field {key!r}')
        result[key] = value
    return result


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('left', help='first capture JSON')
    parser.add_argument('right', help='second capture JSON')
    parser.add_argument('--images', action='store_true', help='verify and compare captured PNGs')
    parser.add_argument('--roi', action='append', default=[], metavar='NAME:x,y,w,h',
                        help='image region; required for shallow and particles, repeatable')
    args = parser.parse_args(argv)
    try:
        documents = []
        for path in (args.left, args.right):
            with open(path, 'rb') as stream:
                data = stream.read(_MAX_METADATA_BYTES + 1)
            if len(data) > _MAX_METADATA_BYTES:
                raise ValueError('capture metadata exceeds the size limit')
            documents.append(json.loads(data.decode('utf-8'), object_pairs_hook=_unique_object))
        report = check_pair(*documents)
        rois = {}
        if len(args.roi) > _MAX_ROIS:
            raise ValueError('too many ROIs')
        for raw in args.roi:
            name, rect = _roi(raw)
            if name in rois:
                raise ValueError(f'duplicate ROI {name!r}')
            x, y, width, height = rect
            image_width, image_height = report['imageExtent']
            if x + width > image_width or y + height > image_height:
                raise ValueError(f'ROI {name!r} is outside the image')
            rois[name] = rect
        if not {'shallow', 'particles'} <= rois.keys():
            raise ValueError('ROIs named shallow and particles are required')
        _validate_rois(rois, report['imageExtent'])
        if args.images:
            report = compare_images(*documents, args.left, args.right, rois)
        else:
            report['rois'] = rois
        print(json.dumps(report, sort_keys=True))
        return 0
    except (ValueError, OSError, UnicodeError, RecursionError) as exc:
        print(f'rejected: {exc}', file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())

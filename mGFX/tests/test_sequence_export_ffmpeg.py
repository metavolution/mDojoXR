"""Optional tiny real-ffmpeg qualification of generated nominal gap timing."""
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

ffmpeg, ffprobe = shutil.which('ffmpeg'), shutil.which('ffprobe')
if not ffmpeg or not ffprobe:
    print('SKIP: ffmpeg and ffprobe are required')
    sys.exit(77)

def png(path, rgb):
    def chunk(kind, data):
        return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    pixels = (b'\0' + bytes(rgb) * 16) * 16
    path.write_bytes(b'\x89PNG\r\n\x1a\n' +
                     chunk(b'IHDR', struct.pack('>IIBBBBB', 16, 16, 8, 2, 0, 0, 0)) +
                     chunk(b'IDAT', zlib.compress(pixels)) + chunk(b'IEND', b''))

base = Path(sys.argv[2]).resolve()
base.mkdir(parents=True, exist_ok=True)
rates = tuple(float(value) for value in sys.argv[3:]) or (24, 29.97, 30, 59.94, 60, 120)
with tempfile.TemporaryDirectory(prefix='sequence-ffmpeg-', dir=base) as tmp:
    root = Path(tmp)
    for fps in rates:
        case = root / str(fps)
        case.mkdir()
        subprocess.run([str(Path(sys.argv[1]).resolve()), str(case), str(fps)], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        session = next(case.glob('*_gapped'))
        manifest = json.loads((session / 'sequence_manifest.json').read_text())
        png(session / 'frame_000000.png', (240, 10, 10))
        png(session / 'frame_000002.png', (10, 240, 10))
        subprocess.run(['bash', str(session / 'export_video.sh')], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        video = session / (manifest['sequence_name'] + '.mp4')
        probe = subprocess.run([ffprobe, '-v', 'error', '-count_frames', '-select_streams', 'v:0',
                                '-show_entries', 'stream=nb_read_frames,duration', '-of', 'json', str(video)],
                               check=True, capture_output=True, text=True)
        stream = json.loads(probe.stdout)['streams'][0]
        assert int(stream['nb_read_frames']) == 3, (fps, stream)
        assert math.isclose(float(stream['duration']), 3 / fps, abs_tol=0.001), (fps, stream)
        raw = subprocess.run([ffmpeg, '-v', 'error', '-i', str(video), '-f', 'rawvideo',
                              '-pix_fmt', 'rgb24', '-'], check=True, capture_output=True).stdout
        assert len(raw) == 3 * 16 * 16 * 3
        for i in (0, 1):
            r, g, _ = raw[i * 16 * 16 * 3:i * 16 * 16 * 3 + 3]
            assert r > g + 100, (fps, i, r, g)
        r, g, _ = raw[2 * 16 * 16 * 3:2 * 16 * 16 * 3 + 3]
        assert g > r + 100, (fps, r, g)
        # Failed or budget-rejected attempts at the end hold the last retained
        # image. Leading failures contribute no frames before the first image.
        for name, retained_index, expected_frames in (
                ('trailing', 0, 3), ('leading', 1, 2), ('rejected', 0, 2)):
            tail = next(case.glob('*_' + name))
            data = json.loads((tail / 'sequence_manifest.json').read_text())
            png(tail / f'frame_{retained_index:06}.png', (10, 240, 10))
            subprocess.run(['bash', str(tail / 'export_video.sh')], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
            video = tail / (data['sequence_name'] + '.mp4')
            raw = subprocess.run([ffmpeg, '-v', 'error', '-i', str(video), '-f', 'rawvideo',
                                  '-pix_fmt', 'rgb24', '-'], check=True, capture_output=True).stdout
            frame_bytes = 16 * 16 * 3
            assert len(raw) == expected_frames * frame_bytes, (fps, name, len(raw))
            assert math.isclose(data['duration_seconds'], expected_frames / fps, abs_tol=1e-7)
            for i in range(expected_frames):
                r, g, _ = raw[i * frame_bytes:i * frame_bytes + 3]
                assert g > r + 100, (fps, name, i, r, g)
        contiguous = next(case.glob('*_contiguous'))
        data = json.loads((contiguous / 'sequence_manifest.json').read_text())
        png(contiguous / 'frame_000000.png', (240, 10, 10))
        png(contiguous / 'frame_000001.png', (10, 240, 10))
        subprocess.run(['bash', str(contiguous / 'export_video.sh')], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        video = contiguous / (data['sequence_name'] + '.mp4')
        raw = subprocess.run([ffmpeg, '-v', 'error', '-i', str(video), '-f', 'rawvideo',
                              '-pix_fmt', 'rgb24', '-'], check=True, capture_output=True).stdout
        assert len(raw) == 2 * 16 * 16 * 3, (fps, len(raw))
        r, g, _ = raw[:3]
        assert r > g + 100, (fps, r, g)
        r, g, _ = raw[16 * 16 * 3:16 * 16 * 3 + 3]
        assert g > r + 100, (fps, r, g)
        longer = next(case.glob('*_long'))
        data = json.loads((longer / 'sequence_manifest.json').read_text())
        durations = [float(line.split()[1]) for line in
                     (longer / 'export_video.sh').read_text().splitlines()
                     if line.startswith('duration ')]
        assert len(durations) == 90
        assert math.isclose(sum(durations), data['duration_seconds'], abs_tol=1e-6), fps
        for i in range(90):
            png(longer / f'frame_{i:06}.png', (240, 10, 10) if i % 2 == 0 else (10, 240, 10))
        subprocess.run(['bash', str(longer / 'export_video.sh')], check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        video = longer / (data['sequence_name'] + '.mp4')
        raw = subprocess.run([ffmpeg, '-v', 'error', '-i', str(video), '-f', 'rawvideo',
                              '-pix_fmt', 'rgb24', '-'], check=True, capture_output=True).stdout
        assert len(raw) == 90 * 16 * 16 * 3, (fps, len(raw) // (16 * 16 * 3))
        for i in range(90):
            r, g, _ = raw[i * 16 * 16 * 3:i * 16 * 16 * 3 + 3]
            assert (r > g + 100 if i % 2 == 0 else g > r + 100), (fps, i, r, g)

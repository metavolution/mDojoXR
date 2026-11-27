import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile

base = Path(sys.argv[2]).resolve()
base.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="sequence-export-", dir=base) as tmp:
    root = Path(tmp)
    subprocess.run([str(Path(sys.argv[1]).resolve()), str(root)], check=True)
    sessions = {p.parent.name.rsplit('_', 1)[-1]: p.parent
                for p in root.rglob('sequence_manifest.json')}
    assert set(sessions) == {'gapped', 'contiguous', 'trailing', 'leading', 'allfailed', 'empty', 'rejected', 'stable', 'next'}
    bin_dir = root / 'bin'
    bin_dir.mkdir()
    ffmpeg = bin_dir / 'ffmpeg'
    ffmpeg.write_text('''#!/usr/bin/env python3
import json, os, pathlib, sys
args = sys.argv[1:]
pathlib.Path(os.environ['FAKE_FFMPEG_RESULT']).write_text(json.dumps({
    'args': args, 'list': pathlib.Path(args[args.index('-i') + 1]).read_text()}))
sys.exit(int(os.environ.get('FAKE_FFMPEG_EXIT', '0')))
''')
    ffmpeg.chmod(0o755)
    result = root / 'called.json'
    env = dict(os.environ, PATH=str(bin_dir) + os.pathsep + os.environ['PATH'],
               FAKE_FFMPEG_RESULT=str(result))
    def run(session, expected, extra=None):
        result.unlink(missing_ok=True)
        process = subprocess.run(['bash', str(session / 'export_video.sh')],
                                 env=dict(env, **(extra or {})), capture_output=True)
        assert process.returncode == expected, process.stderr
        assert not list(session.glob('.epic-frames-*'))
        return json.loads(result.read_text()) if result.exists() else None

    gap = sessions['gapped']
    manifest = json.loads((gap / 'sequence_manifest.json').read_text())
    assert [frame['index'] for frame in manifest['frames']] == [0, 2]
    inspector = Path(__file__).resolve().parents[2] / 'tools' / 'epic_sequence_inspect.py'
    def inspect(session):
        output = subprocess.run([sys.executable, str(inspector), str(session / 'sequence_manifest.json')],
                                capture_output=True, text=True, check=True, timeout=10)
        return json.loads(output.stdout)
    report = inspect(gap)
    assert report['recording_diagnostics']['frame_write_failure_count'] == 1
    assert report['frame_references']['regular'] == 2
    assert report['frame_references']['missing'] == 0
    assert manifest['recording_diagnostics'] == {
        'written_frame_count': 2, 'dropped_frame_count': 1,
        'metadata_budget_rejected_count': 0, 'buffer_budget_rejected_count': 0,
        'frame_write_failure_count': 1, 'index_exhaustion_rejected_count': 0,
        'frame_allocation_failure_count': 0,
        'metadata_retention_failure_count': 0,
    }
    assert math.isclose(manifest['duration_seconds'], 0.3, abs_tol=1e-12)
    call = run(gap, 0)
    lines = call['list'].splitlines()
    assert lines == ['ffconcat version 1.0', "file 'frame_000000.png'",
                     'option framerate 1000000', 'duration 0.20000000000000001', "file 'frame_000002.png'",
                     'option framerate 1000000', 'duration 0.099999999999999978',
                     "file 'frame_000002.png'", 'option framerate 1000000']
    args = call['args']
    assert math.isclose(float(args[args.index('-t') + 1]), manifest['duration_seconds'], abs_tol=1e-12)
    assert args[-1] == './' + manifest['sequence_name'] + '.mp4'
    assert not (gap / 'MARKER').exists()
    run(gap, 7, {'FAKE_FFMPEG_EXIT': '7'})
    (gap / 'frame_000002.png').unlink()
    assert inspect(gap)['frame_references']['missing'] == 1
    assert run(gap, 1) is None
    assert run(sessions['empty'], 1) is None
    contiguous = sessions['contiguous']
    data = json.loads((contiguous / 'sequence_manifest.json').read_text())
    assert data['recording_diagnostics']['dropped_frame_count'] == 0
    assert data['recording_diagnostics']['frame_write_failure_count'] == 0
    call = run(contiguous, 0)
    assert math.isclose(data['duration_seconds'], 0.2, abs_tol=1e-12)
    assert math.isclose(float(call['args'][call['args'].index('-t') + 1]), 0.2, abs_tol=1e-12)

    # A rate edit during recording is applied only to the following session.
    for name, fps, duration in (('stable', 10, 0.2), ('next', 20, 0.1)):
        session = sessions[name]
        data = json.loads((session / 'sequence_manifest.json').read_text())
        assert data['target_fps'] == fps
        assert math.isclose(data['duration_seconds'], duration, abs_tol=1e-12)
        assert math.isclose(data['frames'][1]['timestamp_sec'], 1 / fps, abs_tol=1e-6)
        call = run(session, 0)
        args = call['args']
        assert float(args[args.index('-r') + 1]) == fps
        assert math.isclose(float(args[args.index('-t') + 1]), duration, abs_tol=1e-12)

    # The final saved image is held through failed attempts at the tail.
    for name, first_index, duration in (('trailing', 0, 0.3), ('leading', 1, 0.2)):
        session = sessions[name]
        data = json.loads((session / 'sequence_manifest.json').read_text())
        assert data['attempted_frame_count'] == 3
        assert [frame['index'] for frame in data['frames']] == [first_index]
        assert math.isclose(data['duration_seconds'], duration, abs_tol=1e-12)
        call = run(session, 0)
        assert math.isclose(float(call['args'][call['args'].index('-t') + 1]), duration, abs_tol=1e-12)
        durations = [float(line.split()[1]) for line in call['list'].splitlines()
                     if line.startswith('duration ')]
        assert len(durations) == 1 and math.isclose(durations[0], duration, abs_tol=1e-12)

    allfailed = json.loads((sessions['allfailed'] / 'sequence_manifest.json').read_text())
    assert allfailed['attempted_frame_count'] == 1 and allfailed['duration_seconds'] == 0
    assert allfailed['frames'] == [] and run(sessions['allfailed'], 1) is None
    rejected = json.loads((sessions['rejected'] / 'sequence_manifest.json').read_text())
    assert rejected['attempted_frame_count'] == 2
    assert rejected['recording_diagnostics']['written_frame_count'] == 1
    assert rejected['recording_diagnostics']['dropped_frame_count'] == 1
    assert rejected['recording_diagnostics']['buffer_budget_rejected_count'] == 1
    assert rejected['recording_diagnostics']['frame_write_failure_count'] == 0
    assert math.isclose(rejected['duration_seconds'], 0.2, abs_tol=1e-12)
    call = run(sessions['rejected'], 0)
    assert math.isclose(float(call['args'][call['args'].index('-t') + 1]), 0.2, abs_tol=1e-12)

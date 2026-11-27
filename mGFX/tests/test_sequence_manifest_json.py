import json
from pathlib import Path
import subprocess
import sys
import tempfile

base = Path(sys.argv[2])
base.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="manifest-test-", dir=base) as directory:
    subprocess.run([sys.argv[1], directory], check=True)
    manifests = [p for p in Path(directory).rglob("sequence_manifest.json")
                 if not p.is_symlink() and 'manifest"\\test' in str(p)]
    assert len(manifests) == 1
    def reject_constant(value):
        raise ValueError(value)
    with manifests[0].open(encoding="utf-8") as stream:
        data = json.load(stream, parse_constant=reject_constant)
    assert data["target_fps"] == 60 and data["frame_count"] == 2
    assert data["frames"][0]["preset"] == 'quote" slash\\ newline\n'
    assert data["frames"][0]["morph"] is None
    assert data["frames"][0]["camera_eye"][1] is None
    assert data["frames"][0]["custom_tag"] == 'marker "one"\n\\'
    assert [(f["width"], f["height"], f["custom_tag"]) for f in data["frames"]] == [
        (1, 1, 'marker "one"\n\\'), (2, 1, "wide")]
    frozen = next(Path(directory).glob('directory-test*/frozen-metadata/*_request/sequence_manifest.json'))
    data = json.loads(frozen.read_text())
    assert len(data['frames']) == 4
    assert [f['metadata_origin'] for f in data['frames']] == [
        'direct_call', 'capture_request', 'unknown', 'unknown']
    frame = data['frames'][1]
    assert frame['timestamp_sec'] == 0
    assert frame['preset'] == 'before' and frame['morph'] == 0.25
    assert frame['camera_eye'][0] == 2
    interleaved = next(Path(directory).glob(
        'directory-test*/session-interleaving/*_b/sequence_manifest.json'))
    data = json.loads(interleaved.read_text())
    assert data['frame_count'] == 1 and data['attempted_frame_count'] == 1
    assert [(f['index'], f['filename'], f['preset']) for f in data['frames']] == [
        (0, 'frame_000000.png', 'current-session-b')]

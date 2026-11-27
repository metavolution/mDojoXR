"""Exercise the actual mip-upload body with native sinks; no Vulkan device required."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess

from test_material_cold_batch import extract

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build-slice-checks/image-mip-upload')
    parser.add_argument('--control', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    body = extract((ROOT / 'mGFX/src/vk/Image.cpp').read_text(), 'void Image::uploadMipChainStaged(')
    flags = ['-std=c++23', '-O0', '-g0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
             '-Wno-missing-field-initializers', '-fsanitize=undefined', '-fno-sanitize-recover=undefined']
    includes = [output, ROOT / 'mGFX/tests/buffer_fixture', ROOT / 'mGFX/include', ROOT / 'mGFX/src/vk']
    command = shlex.split(os.environ.get('CXX', 'c++')) + flags + ['-I' + str(p) for p in includes]
    env = dict(os.environ, TMPDIR=str(output))

    def execute(name, source, expected=0):
        (output / 'mip-upload-body.inc').write_text(source + '\n')
        binary = output / name
        subprocess.run(command + [str(ROOT / 'mGFX/tests/test_image_mip_upload.cpp'),
                                 str(ROOT / 'mGFX/src/vk/Common.cpp'), '-o', str(binary)],
                       cwd=ROOT, env=env, check=True, timeout=60)
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=10)
        if result.returncode != expected or (expected and 'misaligned format offset admitted' not in result.stderr):
            raise AssertionError(f'{name}: exit {result.returncode}\n{result.stdout}{result.stderr}')
        print(name + ': passed', flush=True)

    execute('production', body)
    if args.control:
        original = 'slice.byteOffset % copyOffsetAlignment != 0'
        if body.count(original) != 1:
            raise AssertionError('alignment control boundary changed')
        execute('four-byte-only-control', body.replace(
            original, '(static_cast<void>(copyOffsetAlignment), (slice.byteOffset & 3u) != 0u)'), 1)


if __name__ == '__main__':
    main()

"""Run the CPU selector and the demo's actual submit-commit callback."""
from pathlib import Path
import argparse
import subprocess

from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--output', type=Path, default=ROOT / 'build-slice-checks/mesh-lod45')
parser.add_argument('--control', choices=('radial-estimate', 'no-hysteresis',
                                          'threshold-bounds', 'threshold-rounding'))
args = parser.parse_args()
output = args.output.resolve()
output.relative_to(ROOT)
output.mkdir(parents=True, exist_ok=True)
source = (ROOT / 'mGFX/demo/procedural_tree/main.cpp').read_text()
callback = block(source, '[lodState, candidates](bool accepted) noexcept {')
(output / 'mesh_lod_commit.inc').write_text('auto commit = ' + callback + ';\n')
binary = output / 'selector'
include_args = []
if args.control:
    header = (ROOT / 'mGFX/include/mgfx/scene/MeshLodSelection.h').read_text()
    if args.control == 'radial-estimate':
        original = '''const double height = std::abs(double(p[1][1])) * radius *
                              std::hypot(vertical, std::sqrt(denominator)) / denominator *
                              double(policy.lodBias);'''
        replacement = '''const double horizontal = double(v[0][0]) * x + double(v[1][0]) * y +
                                  double(v[2][0]) * z + double(v[3][0]);
        const double height = std::abs(double(p[1][1])) * radius /
                              (std::sqrt(horizontal * horizontal + vertical * vertical + depth * depth) - radius) *
                              double(policy.lodBias);'''
        expected = 'off-axis silhouette bracket'
    elif args.control == 'no-hysteresis':
        original = 'const double hysteresis = policy.hysteresisFraction;'
        replacement = 'const double hysteresis = 0.0;'
        expected = 'screen coarsening hysteresis'
    elif args.control == 'threshold-bounds':
        original = '''        h = std::max(h, double(minHeight));
        float candidate = static_cast<float>(h);
        // A decreasing double can still round back to the preceding float.
        if (candidate >= previous) candidate = std::nextafter(previous, 0.0f);
        if (candidate < minHeight) break; // No room for another distinct level.
        heights.push_back(candidate);
        previous = candidate;'''
        replacement = '''        if (h < double(minHeight) * 0.5) break;
        heights.push_back(static_cast<float>(h));
        previous = heights.back();'''
        expected = 'generated thresholds continued below minimum'
    else:
        original = 'if (candidate >= previous) candidate = std::nextafter(previous, 0.0f);'
        replacement = '''if (candidate >= previous && h >= double(previous))
            candidate = std::nextafter(previous, 0.0f);'''
        expected = 'generated thresholds lost representable float ordering'
    # The screen selector is the last use of either expression.
    before, separator, after = header.rpartition(original)
    if not separator:
        raise RuntimeError('control mutation target not found')
    overlay = output / 'overlay/mgfx/scene/MeshLodSelection.h'
    overlay.parent.mkdir(parents=True, exist_ok=True)
    overlay.write_text(before + replacement + after)
    include_args = ['-I' + str(output / 'overlay')]
subprocess.run(['c++', '-std=c++23', '-DGLM_ENABLE_EXPERIMENTAL',
                '-DGLM_FORCE_DEPTH_ZERO_TO_ONE', '-DGLM_FORCE_RADIANS',
                '-DMGFX_LOD_TEST_ACCEPTANCE', *include_args, '-I' + str(ROOT / 'mGFX/include'),
                '-I' + str(ROOT / 'mGFX/build/_deps/glm-src'), '-I' + str(output),
                '-Wall', '-Wextra', '-Werror', '-fsanitize=undefined',
                '-fno-sanitize-recover=undefined',
                str(ROOT / 'mGFX/tests/test_mesh_lod_selection.cpp'), '-o', str(binary)],
               cwd=ROOT, check=True)
if args.control:
    result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 1 or result.stderr.strip() != expected:
        raise RuntimeError(f'{args.control}: expected assertion {expected!r}, got '
                           f'exit {result.returncode}, stdout {result.stdout!r}, stderr {result.stderr!r}')
    print(f'{args.control}: caught expected assertion: {expected}')
else:
    subprocess.run([str(binary)], cwd=ROOT, check=True)

"""Exercise production TAA history transaction methods with host Vulkan sinks."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build-slice-checks/taa-submission-history')
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--vulkan-include', default='')
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    source = (ROOT / 'mGFX/src/TAAPass.cpp').read_text()
    header = (ROOT / 'mGFX/src/TAAPass.h').read_text()
    shader = (ROOT / 'mGFX/shaders/taa.comp').read_text()
    helpers = ('void requireUniformTaaShape(', 'std::uint32_t taaResourceCount(',
               'SceneTargetShape uniformTaaShape(')
    signatures = ('void TAAPass::destroyGeneration(', 'void TAAPass::discardPreparedTargets(',
                  'void TAAPass::requireSettledTemporalWork(',
                  'bool TAAPass::prepareTargetsIfNeeded(VkExtent2D',
                  'bool TAAPass::prepareTargetsIfNeeded(const SceneTargetShape&',
                  'void TAAPass::commitPreparedTargets(',
                  'void TAAPass::prepareView(std::uint32_t frameIndex, std::uint32_t viewSlot,',
                  'TAAPass::PreparedView TAAPass::prepareView(',
                  'void TAAPass::recordDispatch(', 'void TAAPass::stageBypass(',
                  'bool TAAPass::isBypassed(',
                  'void TAAPass::settleTemporalFrame(')
    methods = '\n\n'.join(block(source, signature) for signature in helpers + signatures) + '\n'
    methods_path = output / 'taa_methods.inc'
    methods_path.write_text(methods)
    structs = ('struct Target {', 'struct TargetGeneration {', 'struct DescriptorBindingState {', 'struct PreparedView {',
               'struct AcceptedHistoryState {', 'struct PendingHistoryFrame {')
    (output / 'taa_structs.inc').write_text('\n'.join(block(header, name) + ';' for name in structs) + '\n')
    post_header = (ROOT / 'mGFX/src/PostProcessPipeline.h').read_text()
    post_source = (ROOT / 'mGFX/src/PostProcessPipeline.cpp').read_text()
    (output / 'taa_color_source_struct.inc').write_text(block(post_header, 'struct ColorSource {') + ';\n')
    (output / 'taa_color_source_method.inc').write_text(
        block(post_source, 'PostProcessPipeline::ColorSource PostProcessPipeline::resolveColorSource(') + '\n')
    assert shader.index('if (taaFrame.useHistory == 0u)') < shader.index('texture(inHistory,')
    assert shader.index('any(isnan(historyUv))') < shader.index('texture(inHistory,')
    print('source linkage: cold and invalid-coordinate shader guards checked', flush=True)
    cmd = shlex.split(args.compiler) + ['-std=c++23', '-O0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-Wno-missing-field-initializers', '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
        '-I' + str(output), '-I' + str(ROOT / 'mGFX/include')]
    cmd += [part for path in args.vulkan_include.split(';') if path for part in ('-isystem', path)]
    cmd += [str(ROOT / 'mGFX/tests/test_taa_submission_history.cpp'), '-o', str(output / 'contract')]
    built = subprocess.run(cmd, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)), capture_output=True, text=True, timeout=30)
    if built.returncode:
        raise AssertionError('host compile failed:\n' + built.stdout + built.stderr)
    result = subprocess.run([str(output / 'contract')], cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)), capture_output=True, text=True, timeout=5)
    if result.returncode:
        raise AssertionError('host check failed:\n' + result.stdout + result.stderr)
    print(result.stdout.strip())
    original = 'targetShape.storageExtent(static_cast<std::uint32_t>(i / 2u))'
    mutated = 'targetShape.storageExtent(static_cast<std::uint32_t>(i % PresentationResourceKey::kMaxViews))'
    assert methods.count(original) == 1
    try:
        methods_path.write_text(methods.replace(original, mutated))
        control = output / 'mapping-control'
        control_cmd = cmd[:-1] + [str(control)]
        built = subprocess.run(control_cmd, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)), capture_output=True, text=True, timeout=30)
        if built.returncode:
            raise AssertionError('mapping control compile failed:\n' + built.stdout + built.stderr)
        result = subprocess.run([str(control)], cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)), capture_output=True, text=True, timeout=5)
        if result.returncode == 0 or 'FAIL: mono history storage mapping' not in result.stderr:
            raise AssertionError('mapping control failed unexpectedly:\n' + result.stdout + result.stderr)
        print('mapping control: compiled and rejected by mono history storage mapping assertion')
    finally:
        methods_path.write_text(methods)


if __name__ == '__main__':
    main()

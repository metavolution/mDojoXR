"""Exercise extracted production IBL transaction methods with controlled host sinks."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def source_linkage():
    engine = (ROOT / 'mGFX/src/Engine.cpp').read_text()
    frame = block(engine, 'vk::FrameOutcome Engine::runFrameFamily(')
    callback = frame.index('m_loop->enqueueSubmitCommit(')
    settle = frame.index('m_iblPass->settleUpload(')
    prepare = frame.index('m_iblPass->prepareFrame(')
    globals_ = frame.index('m_orchestrator->recordGlobalPasses(')
    assert callback < settle < prepare < globals_
    assert 'accepted ? m_loop->lastSubmittedSerial() : 0U,\n                        m_loop->queueSubmissionAttempted()' in frame
    orchestrator = (ROOT / 'mGFX/src/FrameOrchestrator.cpp').read_text()
    global_pass = block(orchestrator, 'void FrameOrchestrator::recordGlobalPasses(')
    assert 'environmentIblPlan->tickBake' in global_pass
    assert global_pass.index('registerResources(*m_graph)') < global_pass.index('registerUploadPass(*m_graph, resources)')
    assert 'tickIBL' not in global_pass
    print('source linkage: settlement, preparation and graph registration checked', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build-slice-checks/ibl-upload-lifecycle')
    parser.add_argument('--compiler', default=os.environ.get('CXX', 'c++'))
    parser.add_argument('--vulkan-include', default='')
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    source_linkage()
    source = (ROOT / 'mGFX/src/IBLPass.cpp').read_text()
    signatures = ('void IBLPass::prepareFrame(', 'bool IBLPass::uploadReady(',
                  'IBLPass::GraphResources IBLPass::registerResources(',
                  'void IBLPass::registerUploadPass(',
                  'void IBLPass::recordPreparedUpload(', 'void IBLPass::settleUpload(')
    header = (ROOT / 'mGFX/src/IBLPass.h').read_text()
    (output / 'ibl_release.inc').write_text(block(header, 'void releaseBakeIntermediates()') + '\n')
    (output / 'ibl_methods.inc').write_text('\n\n'.join(block(source, signature) for signature in signatures) + '\n')
    cmd = shlex.split(args.compiler) + ['-std=c++23', '-O0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
        '-Wno-missing-field-initializers', '-fsanitize=undefined', '-fno-sanitize-recover=undefined', '-I' + str(output)]
    cmd += [part for path in args.vulkan_include.split(';') if path for part in ('-isystem', path)]
    cmd += [str(ROOT / 'mGFX/tests/test_ibl_upload_lifecycle.cpp'), '-o', str(output / 'contract')]
    built = subprocess.run(cmd, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)), capture_output=True, text=True, timeout=30)
    if built.returncode:
        raise AssertionError('host compile failed:\n' + built.stdout + built.stderr)
    result = subprocess.run([str(output / 'contract')], cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)), capture_output=True, text=True, timeout=5)
    if result.returncode:
        raise AssertionError('host check failed:\n' + result.stdout + result.stderr)
    print(result.stdout.strip())


if __name__ == '__main__':
    main()

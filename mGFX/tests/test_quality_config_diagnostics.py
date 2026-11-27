#!/usr/bin/env python3
"""Compile and run isolated RenderQuality diagnostics and production policy checks."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / 'mGFX/include'
SOURCE = ROOT / 'mGFX/src/RenderQuality.cpp'
TESTS = ROOT / 'mGFX/tests'
GLM = ROOT / 'build/mgfx-core-system/_deps/glm-src'
SCRATCH = ROOT / 'build-slice-checks/quality-config-diagnostics'
SCRATCH.mkdir(parents=True, exist_ok=True)

# Generate comparisons from the actual aggregate, so adding a new value member
# cannot silently weaken rollback checks. Reject unfamiliar declarations.
header = (INCLUDE / 'mgfx/RenderQuality.h').read_text()
fields = header.split('struct RenderQuality {', 1)[1].split('// Preset factories.', 1)[0]
fields = re.sub(r'//[^\n]*', '', fields)
fields = re.sub(r'/\*.*?\*/', '', fields, flags=re.S)
statements = [s.strip() for s in fields.split(';') if s.strip()]
pattern = re.compile(r'(?:bool|std::uint32_t|QualityTier|AmbientOcclusionMode|ShadowFilterMode|PresentationPath|CompositeRenderMode|DuotoneImplementation|BleachBypassImplementation|ColorVisionImplementation|ColorInvertImplementation)\s+(\w+)\s*=\s*[^;]+\Z')
names = []
for statement in statements:
    match = pattern.fullmatch(statement)
    if not match:
        raise RuntimeError(f'Unrecognized RenderQuality member declaration: {statement!r}')
    names.append(match.group(1))
if len(names) < 80 or len(names) != len(set(names)):
    raise RuntimeError('Unexpected RenderQuality member list')

with tempfile.TemporaryDirectory(prefix='run-', dir=SCRATCH) as tmp:
    tmp = Path(tmp)
    (tmp / 'quality_fields.inc').write_text(' &&\n'.join(f'(a.{name} == b.{name})' for name in names))
    cxx = shlex.split(os.environ.get('CXX', 'c++'))
    if not cxx:
        raise RuntimeError('CXX is empty')
    common = cxx + ['-std=c++23', '-Wall', '-Wextra', '-pedantic', '-I', str(INCLUDE), '-I', str(GLM), '-I', str(tmp), str(SOURCE)]
    for test in ('test_quality_config_diagnostics.cpp', 'test_quality_production_policy.cpp'):
        binary = tmp / Path(test).stem
        subprocess.run(common + [str(TESTS / test), '-o', str(binary)], check=True, timeout=120)
        subprocess.run([str(binary), str(tmp)], check=True, timeout=30)
        print(f'PASS {test}', flush=True)

    # Compile each demo's literal early-exit block without pulling in Vulkan.
    # This also checks that the block precedes native context construction.
    blocks = []
    for name in ('quality_tiers', 'procedural_grid', 'procedural_material_grid',
                 'translucent_grid', 'asset_grid', 'streaming_showcase'):
        source = (ROOT / 'mGFX/demo' / name / 'main.cpp').read_text()
        block = re.search(r'RenderQuality quality = .*?if \(!qualityParse\.success\) \{.*?\n    \}', source, re.S)
        if not block or block.end() >= source.index('vk::Context ctx'):
            raise RuntimeError(f'{name}: quality error handling missing or after context construction')
        if 'qualityParse.diagnostic.message.c_str()' not in block.group() or 'return 2;' not in block.group():
            raise RuntimeError(f'{name}: quality diagnostic or exit status missing')
        blocks.append(block.group())
    fixture = '#include "mgfx/RenderQuality.h"\n#include <cstdio>\nusing namespace mgfx;\n'
    for i, block in enumerate(blocks):
        fixture += f'int demo{i}(int argc, const char** argv) {{\n{block}\nreturn 0;\n}}\n'
    fixture += 'int main(int argc, const char** argv) {\nint first = demo0(argc, argv);\n'
    fixture += ''.join(f'if (demo{i}(argc, argv) != first) return 3;\n' for i in range(1, len(blocks)))
    fixture += 'return first;\n}\n'
    fixture_path = tmp / 'demo_quality_blocks.cpp'
    fixture_path.write_text(fixture)
    binary = tmp / 'demo_quality_blocks'
    subprocess.run(common + [str(fixture_path), '-o', str(binary)], check=True, timeout=120)
    for args, expected in ((['--shadow-map-size=4junk'], 2),
                           (['--config=' + str(tmp / 'missing.conf')], 2),
                           (['--bloom', '--unknown-app-flag'], 0)):
        run = subprocess.run([str(binary)] + args, capture_output=True, text=True, timeout=30)
        if run.returncode != expected or (expected and run.stderr.count('Render quality:') != len(blocks)):
            raise RuntimeError(f'demo block {args}: exit={run.returncode}, stderr={run.stderr}')
    print('PASS six demo diagnostic blocks', flush=True)

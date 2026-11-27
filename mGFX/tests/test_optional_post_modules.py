#!/usr/bin/env python3
"""Exercise optional post metadata, recipes, real policy, and fault controls.

No Vulkan device, shader compiler, project configuration, or network is used.
The GLM checkout is the same project-local dependency used by the quality tests.
"""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = ROOT / 'mGFX/include'
TESTS = ROOT / 'mGFX/tests'
GLM = ROOT / 'build/mgfx-core-system/_deps/glm-src'
SCRATCH = ROOT / 'build-slice-checks/optional-post-modules'
MACROS = ('COLOR_VISION', 'COLOR_INVERT', 'DUOTONE', 'BLEACH_BYPASS')
CXX = shlex.split(os.environ.get('CXX', 'c++'))
if not CXX:
    raise RuntimeError('CXX is empty')
if not (GLM / 'glm/glm.hpp').is_file():
    raise RuntimeError(f'Project-local GLM checkout missing: {GLM}')
SCRATCH.mkdir(parents=True, exist_ok=True)


def defines(mask):
    return [f'-DMGFX_ENABLE_{name}_POST={(mask >> i) & 1}' for i, name in enumerate(MACROS)]


def run(command, **kwargs):
    return subprocess.run(command, check=True, timeout=120, **kwargs)


start = time.monotonic()
with tempfile.TemporaryDirectory(prefix='run-', dir=SCRATCH) as name:
    tmp = Path(name)
    base = CXX + ['-std=c++23', '-Wall', '-Wextra', '-pedantic', '-I', str(INCLUDE), '-I', str(GLM)]
    fixture = TESTS / 'test_optional_post_modules.cpp'

    # The native owner must use the same immutable recipe and packed view fact
    # before touching composition state; this does not replace a native run.
    native = (ROOT / 'mGFX/src/PostProcessPass.cpp').read_text()
    validation = native.split('void PostProcessPass::validateViewInputs(', 1)[1].split(
        'void PostProcessPass::beginFrame(', 1)[0]
    if ('postProcessWeatherAdmitted(m_usesLeanShader, view.postTime)' not in validation or
        'm_usesLeanShader(postProcessUsesLeanShader(m_quality, kAndroidBuild))' not in native):
        raise RuntimeError('native view validation does not enforce lean weather admission')
    print('PASS native view-validation source integration', flush=True)

    def header_mask(mask):
        binary = tmp / f'header-{mask}'
        run(base + defines(mask) + [str(fixture), '-o', str(binary)])
        run([str(binary)])

    # Independent processes allow the compact header-only checks to run quickly.
    with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as pool:
        list(pool.map(header_mask, range(16)))
    print('PASS header oracle: 16 build masks x 16 selections x 67 descriptors', flush=True)

    # Reuse one real policy object per build for the new and existing binaries.
    header = (INCLUDE / 'mgfx/RenderQuality.h').read_text()
    fields = header.split('struct RenderQuality {', 1)[1].split('// Preset factories.', 1)[0]
    fields = re.sub(r'//[^\n]*|/\*.*?\*/', '', fields, flags=re.S)
    pattern = re.compile(r'(?:bool|std::uint32_t|QualityTier|AmbientOcclusionMode|ShadowFilterMode|PresentationPath|CompositeRenderMode|DuotoneImplementation|BleachBypassImplementation|ColorVisionImplementation|ColorInvertImplementation)\s+(\w+)\s*=\s*[^;]+\Z')
    names = []
    for declaration in (item.strip() for item in fields.split(';') if item.strip()):
        match = pattern.fullmatch(declaration)
        if not match:
            raise RuntimeError(f'Unrecognized RenderQuality declaration: {declaration!r}')
        names.append(match.group(1))
    if len(names) < 80 or len(names) != len(set(names)):
        raise RuntimeError('Unexpected RenderQuality field list')
    (tmp / 'quality_fields.inc').write_text(' &&\n'.join(f'(a.{field} == b.{field})' for field in names))

    def real_policy(mask):
        directory = tmp / f'policy-{mask}'
        directory.mkdir()
        common = base + defines(mask) + ['-I', str(tmp)]
        obj = directory / 'RenderQuality.o'
        run(common + ['-c', str(ROOT / 'mGFX/src/RenderQuality.cpp'), '-o', str(obj)])
        for test in ('test_optional_post_modules.cpp', 'test_quality_production_policy.cpp',
                     'test_quality_config_diagnostics.cpp'):
            binary = directory / Path(test).stem
            options = ['-DTEST_REAL_POLICY'] if test == 'test_optional_post_modules.cpp' else []
            run(common + options + [str(TESTS / test), str(obj), '-o', str(binary)])
            run([str(binary), str(directory)])
        print(f'PASS real policy, production policy, diagnostics: build mask {mask:04b}', flush=True)

    with ThreadPoolExecutor(max_workers=3) as pool:
        list(pool.map(real_policy, (0, 2, 15)))

    # Mutations live only in temporary copied headers. Every control must compile
    # successfully and fail at its named runtime assertion, proving test sensitivity.
    catalog = (INCLUDE / 'mgfx/PostEffectCatalog.h').read_text()
    recipe = (INCLUDE / 'mgfx/PostProcessShaderRecipe.h').read_text()
    controls = (
        ('missing-row', catalog, '{47U, MGFX_ENABLE_COLOR_INVERT_POST != 0},\n', '',
         recipe, None, None, 'registry_metadata_size'),
        ('count-built-only', catalog,
         'if (isPostEffectEnabled(quality, *findPostEffectById(module.specializationId))) ++count;',
         'if (module.built && isPostEffectEnabled(quality, *findPostEffectById(module.specializationId))) ++count;',
         recipe, None, None, 'requested_count_including_unbuilt'),
        ('ignore-composed-for-android', catalog, None, None, recipe,
         'quality.composedImageFXAA ||', 'false ||', 'android_lean_empty'),
        ('admit-unknown-weather', catalog, None, None, recipe,
         '(weather.known && !weather.animated)', '(!weather.animated)', 'lean_unknown_refused'),
    )
    for control, source, old, new, recipe_source, recipe_old, recipe_new, expected in controls:
        if old is not None:
            if source.count(old) != 1:
                raise RuntimeError(f'{control}: mutation target changed')
            source = source.replace(old, new)
        if recipe_old is not None:
            if recipe_source.count(recipe_old) != 1:
                raise RuntimeError(f'{control}: recipe mutation target changed')
            recipe_source = recipe_source.replace(recipe_old, recipe_new)
        overlay = tmp / control / 'mgfx'
        overlay.mkdir(parents=True)
        (overlay / 'PostEffectCatalog.h').write_text(source)
        (overlay / 'PostProcessShaderRecipe.h').write_text(recipe_source)
        binary = overlay.parent / 'fixture'
        run(CXX + ['-std=c++23', '-I', str(overlay.parent), '-I', str(INCLUDE), '-I', str(GLM)] +
            defines(0) + [str(fixture), '-o', str(binary)])
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=30)
        if result.returncode == 0 or f'FAIL {expected}' not in result.stderr:
            raise RuntimeError(f'{control}: expected {expected}; exit={result.returncode}, stderr={result.stderr}')
        print(f'PASS fault control {control}: {expected}', flush=True)
print(f'PASS optional post module checks ({time.monotonic() - start:.1f}s)', flush=True)

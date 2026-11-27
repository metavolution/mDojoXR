#!/usr/bin/env python3
"""Configure-only checks for the minimal demo delivery slice.

Run from any directory: python3 mGFX/tests/test_minimal_demo_delivery.py
The extracted production CMake executes in script mode with target commands
stubbed. This checks registration arguments and gates, not a generated target
graph, dependency availability, compilation, shaders, or runtime behavior.
"""

import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX"
SCRATCH = ROOT / "build-slice-checks" / "minimal-demo-delivery"


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def unique(text, marker):
    require(text.count(marker) == 1, f"expected one extraction marker: {marker!r}")
    return text.index(marker)


def command(args, *, success=True, contains=None):
    result = subprocess.run(args, cwd=SOURCE, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, check=False, timeout=30)
    require((result.returncode == 0) == success,
            f"unexpected exit {result.returncode}: {args}\n{result.stdout}")
    if contains:
        require(contains in result.stdout,
                f"missing {contains!r}: {args}\n{result.stdout}")
    return result.stdout


def run():
    cmake_text = (SOURCE / "CMakeLists.txt").read_text()
    options_start = unique(cmake_text, 'option(MGFX_BUILD_TESTS ')
    dependency_start = unique(cmake_text, 'include(cmake/MgfxDependencies.cmake)')
    minimal_marker = 'if(MGFX_BUILD_DEMO OR MGFX_BUILD_ENGINE_MINIMAL)'
    minimal_start = unique(cmake_text, minimal_marker)
    broad_marker = 'if(MGFX_BUILD_DEMO)\n    add_executable(mgfx_demo_dielectric_manifold '
    broad_start = unique(cmake_text, broad_marker)
    broad_end = unique(cmake_text, '# Tests\n')
    require(options_start < dependency_start < minimal_start < broad_start < broad_end,
            'CMake extraction markers are out of order')
    options = cmake_text[options_start:dependency_start]
    registration = cmake_text[minimal_start:broad_end]
    minimal_guard = ('if(MGFX_BUILD_ENGINE_MINIMAL AND NOT MGFX_BUILD_BACKEND)\n'
                     '    message(FATAL_ERROR "MGFX_BUILD_ENGINE_MINIMAL requires MGFX_BUILD_BACKEND=ON")\n'
                     'endif()')
    unique(options, minimal_guard)
    require(len(re.findall(r'^option\(MGFX_BUILD_ENGINE_MINIMAL\b[^\n]*\bOFF\)', options, re.M)) == 1,
            'minimal option must be declared exactly once with default OFF')

    SCRATCH.mkdir(parents=True, exist_ok=True)
    prelude = r'''cmake_minimum_required(VERSION 3.24)
macro(enable_testing)
endmacro()
macro(add_executable name)
    set_property(GLOBAL APPEND PROPERTY recorded_targets "${name}")
    set_property(GLOBAL PROPERTY "sources_${name}" "${ARGN}")
endmacro()
macro(add_library)
endmacro()
macro(target_link_libraries name)
    set_property(GLOBAL PROPERTY "links_${name}" "${ARGN}")
endmacro()
macro(target_compile_definitions name)
    set_property(GLOBAL PROPERTY "definitions_${name}" "${ARGN}")
endmacro()
macro(add_dependencies name)
    set_property(GLOBAL PROPERTY "dependencies_${name}" "${ARGN}")
endmacro()
macro(set_target_properties)
endmacro()
'''
    assertions = r'''
get_property(targets GLOBAL PROPERTY recorded_targets)
set(minimal_count 0)
foreach(target IN LISTS targets)
    if(target STREQUAL "mgfx_demo_engine_minimal")
        math(EXPR minimal_count "${minimal_count} + 1")
    endif()
    if(NOT EXPECT_BROAD AND NOT target STREQUAL "mgfx_demo_engine_minimal")
        message(FATAL_ERROR "ASSERT_BROAD_CATALOG: unexpected ${target}")
    endif()
endforeach()
if(NOT minimal_count EQUAL EXPECT_MINIMAL)
    message(FATAL_ERROR "ASSERT_MINIMAL_COUNT: got ${minimal_count}, expected ${EXPECT_MINIMAL}")
endif()
foreach(known mgfx_demo_dielectric_manifold mgfx_demo_cube mgfx_demo_streaming_showcase)
    if(EXPECT_BROAD)
        if(NOT known IN_LIST targets)
            message(FATAL_ERROR "ASSERT_BROAD_CATALOG: missing ${known}")
        endif()
    elseif(known IN_LIST targets)
        message(FATAL_ERROR "ASSERT_BROAD_CATALOG: unexpected ${known}")
    endif()
endforeach()
if(EXPECT_MINIMAL)
    get_property(sources GLOBAL PROPERTY sources_mgfx_demo_engine_minimal)
    get_property(links GLOBAL PROPERTY links_mgfx_demo_engine_minimal)
    get_property(definitions GLOBAL PROPERTY definitions_mgfx_demo_engine_minimal)
    get_property(dependencies GLOBAL PROPERTY dependencies_mgfx_demo_engine_minimal)
    if(NOT sources STREQUAL "demo/engine_minimal/main.cpp")
        message(FATAL_ERROR "ASSERT_MINIMAL_SOURCE: ${sources}")
    endif()
    if(NOT links STREQUAL "PRIVATE;mGFX::vk")
        message(FATAL_ERROR "ASSERT_MINIMAL_LINK: ${links}")
    endif()
    set(source_definition "MGFX_DEMO_SHADER_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/shaders\"")
    set(binary_definition "MGFX_DEMO_SHADER_BIN_DIR=\"${MGFX_SHADER_BIN_DIR}\"")
    if(NOT source_definition IN_LIST definitions)
        message(FATAL_ERROR "ASSERT_MINIMAL_SOURCE_DEFINITION: ${definitions}")
    endif()
    if(NOT binary_definition IN_LIST definitions)
        message(FATAL_ERROR "ASSERT_MINIMAL_BINARY_DEFINITION: ${definitions}")
    endif()
    list(LENGTH definitions definition_count)
    if(NOT definition_count EQUAL 3 OR NOT "PRIVATE" IN_LIST definitions)
        message(FATAL_ERROR "ASSERT_MINIMAL_DEFINITION_COUNT: ${definitions}")
    endif()
    if(NOT dependencies STREQUAL "mgfx_shaders")
        message(FATAL_ERROR "ASSERT_MINIMAL_SHADER_DEPENDENCY: ${dependencies}")
    endif()
endif()
'''
    # The marker represents where production would enter dependency resolution.
    # An invalid configuration reaching it fails with a distinct assertion.
    boundary = r'''
if(EXPECT_GUARD)
    message(FATAL_ERROR "ASSERT_BACKEND_GUARD_BEFORE_DEPENDENCIES")
endif()
'''
    harness = SCRATCH / 'registration.cmake'
    harness.write_text(prelude + options + boundary + registration + assertions)
    removed_guard = SCRATCH / 'removed-guard.cmake'
    removed_guard.write_text(prelude + options.replace(minimal_guard, '', 1) + boundary + registration + assertions)
    wrong_gate = SCRATCH / 'wrong-gate.cmake'
    wrong_gate.write_text(prelude + options + boundary + registration.replace(minimal_marker, 'if(MGFX_BUILD_DEMO)', 1) + assertions)

    def script(path, flags, success=True, contains=None):
        command(['cmake', *[f'-D{k}={v}' for k, v in flags.items()], '-P', str(path)],
                success=success, contains=contains)

    base = {'MGFX_BUILD_TESTS': 'OFF', 'MGFX_BUILD_BACKEND': 'ON',
            'MGFX_SHADER_BIN_DIR': str(SCRATCH / 'compiled shaders'),
            'MGFX_BUILD_SCENE': 'ON', 'EXPECT_GUARD': 'OFF'}
    for demo, minimal, expected_minimal, broad in [
        ('OFF', 'OFF', 0, 'OFF'), ('OFF', 'ON', 1, 'OFF'),
        ('ON', 'OFF', 1, 'ON'), ('ON', 'ON', 1, 'ON'),
    ]:
        flags = dict(base, MGFX_BUILD_DEMO=demo, MGFX_BUILD_ENGINE_MINIMAL=minimal,
                     EXPECT_MINIMAL=expected_minimal, EXPECT_BROAD=broad)
        script(harness, flags)
    # Leave the minimal flag unset to exercise its real option default.
    script(harness, dict(base, MGFX_BUILD_DEMO='OFF', EXPECT_MINIMAL=0, EXPECT_BROAD='OFF'))
    guard_flags = dict(base, MGFX_BUILD_BACKEND='OFF', MGFX_BUILD_DEMO='OFF',
                       MGFX_BUILD_ENGINE_MINIMAL='ON', EXPECT_GUARD='ON')
    script(harness, guard_flags, success=False,
           contains='MGFX_BUILD_ENGINE_MINIMAL requires MGFX_BUILD_BACKEND=ON')
    script(removed_guard, guard_flags, success=False,
           contains='ASSERT_BACKEND_GUARD_BEFORE_DEPENDENCIES')
    script(wrong_gate, dict(base, MGFX_BUILD_DEMO='OFF', MGFX_BUILD_ENGINE_MINIMAL='ON',
                            EXPECT_MINIMAL=1, EXPECT_BROAD='OFF'), success=False,
           contains='ASSERT_MINIMAL_COUNT')
    binary_definition = '        MGFX_DEMO_SHADER_BIN_DIR="${MGFX_SHADER_BIN_DIR}"\n'
    unique(cmake_text[minimal_start:broad_start], binary_definition)
    # Reuse the control file after the gate check, retaining source and shader dependency.
    wrong_gate.write_text(prelude + options + boundary +
                          registration.replace(binary_definition, '', 1) + assertions)
    script(wrong_gate, dict(base, MGFX_BUILD_DEMO='OFF', MGFX_BUILD_ENGINE_MINIMAL='ON',
                            EXPECT_MINIMAL=1, EXPECT_BROAD='OFF'), success=False,
           contains='ASSERT_MINIMAL_BINARY_DEFINITION')

    preset_data = json.loads((SOURCE / 'CMakePresets.json').read_text())
    builds = [p for p in preset_data['buildPresets'] if p['name'] == 'desktop-minimal-system']
    require(len(builds) == 1, 'expected one desktop-minimal-system build preset')
    require(builds[0].get('configurePreset') == 'desktop-minimal-system', 'wrong configure preset')
    require(builds[0].get('targets') in ('mgfx_demo_engine_minimal', ['mgfx_demo_engine_minimal']),
            'build preset must target only mgfx_demo_engine_minimal')

    # CMake itself resolves inheritance and typed cache values in the real JSON.
    preset_source = SCRATCH / 'preset-source'
    preset_source.mkdir(exist_ok=True)
    (preset_source / 'CMakePresets.json').write_text(json.dumps(preset_data))
    (preset_source / 'CMakeLists.txt').write_text(r'''cmake_minimum_required(VERSION 3.24)
project(PresetProbe LANGUAGES NONE)
get_cmake_property(all_cache CACHE_VARIABLES)
file(WRITE "${CMAKE_BINARY_DIR}/resolved.txt" "")
foreach(name IN LISTS all_cache)
    if(name MATCHES "^MGFX_")
        file(APPEND "${CMAKE_BINARY_DIR}/resolved.txt" "${name}=${${name}}\n")
    endif()
endforeach()
''')
    preset_build = SCRATCH / 'preset-build'
    # Reuse the scratch tree but clear CMake's cache so removed settings cannot
    # persist between runs. No build, compiler, or real dependencies are invoked.
    cache = preset_build / 'CMakeCache.txt'
    cache.unlink(missing_ok=True)
    command(['cmake', '--preset', 'desktop-minimal-system', '-S', str(preset_source), '-B', str(preset_build)])
    resolved = dict(line.split('=', 1) for line in (preset_build / 'resolved.txt').read_text().splitlines())
    require(resolved.get('MGFX_DEPENDENCY_PROVIDER') == 'SYSTEM', 'preset provider must be SYSTEM')
    defaults = dict(re.findall(r'^option\((MGFX_(?:BUILD|ENABLE|USE)_[A-Z0-9_]+)\s+"[^"\n]*"\s+(ON|OFF)\)', options, re.M))
    require('MGFX_BUILD_ENGINE_MINIMAL' in defaults, 'missing minimal option in option scan')
    enabled = {'MGFX_BUILD_BACKEND', 'MGFX_BUILD_SCENE', 'MGFX_BUILD_ENGINE_MINIMAL'}
    for name, default in defaults.items():
        value = resolved.get(name, default).upper()
        require(value in ('ON', 'OFF', 'TRUE', 'FALSE', '1', '0'), f'{name} has invalid boolean {value!r}')
        is_on = value in ('ON', 'TRUE', '1')
        require(is_on == (name in enabled), f'preset resolves {name}={value}, expected {"ON" if name in enabled else "OFF"}')
    print('PASS: production options, guards, registration, negative controls, and resolved preset')
    print('Scope: target commands are stubbed; no dependency resolution, generated target graph, build, or runtime checked.')


if __name__ == '__main__':
    try:
        run()
    except (AssertionError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f'FAIL: {exc}', file=sys.stderr)
        sys.exit(1)

#!/usr/bin/env python3
"""No-compiler checks of the sculpture-domain preset and registration.

Target commands are stubbed: this does not verify a real target graph,
dependencies, compilation, linking, generated output, or runtime behavior.
Run: python3 mGFX/tests/test_sculpture_domain_delivery.py
"""

import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'mGFX'
PRESET = 'sculpture-domain-system'
INSPECTOR = 'mgfx_epi_sculpt_preset_inspect'


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def command(args, cwd, *, failure=None):
    result = subprocess.run(args, cwd=cwd, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, check=False, timeout=30)
    if failure is None:
        require(result.returncode == 0, f'command failed: {args}\n{result.stdout}')
    else:
        require(result.returncode != 0 and failure in result.stdout,
                f'expected {failure}: {args}\n{result.stdout}')
    return result.stdout


def one(items, name):
    matches = [item for item in items if item['name'] == name]
    require(len(matches) == 1, f'expected exactly one {name} preset')
    return matches[0]


def run():
    text = (SOURCE / 'CMakeLists.txt').read_text()
    start = 'set(EPI_SCULPT_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../epiC/src")'
    end = '\nif(MGFX_BUILD_EPI_INTEGRATION)\n    add_compile_definitions'
    require(text.count(start) == text.count(end) == 1, 'ASSERT_REGISTRATION_MARKERS')
    registration = text[text.index(start):text.index(end)]
    for module in ('MgfxEpiGeneratedMath.cmake', 'MgfxEpiDomain.cmake'):
        old = f'include(cmake/{module})'
        require(registration.count(old) == 1, f'ASSERT_INCLUDE: {module}')
        registration = registration.replace(old, f'include("{SOURCE / "cmake" / module}")')
    link = '    target_link_libraries(mgfx_epi_sculpt_preset_inspect PRIVATE epiC::sculpt_composition)\n'
    require(registration.count(link) == 1, 'ASSERT_INSPECTOR_LINK_MARKER')

    # Only real option declarations are used; their default values take effect
    # when the resolved preset does not set an option.
    boundary = 'include(cmake/MgfxDependencies.cmake)'
    require(text.count(boundary) == 1, 'ASSERT_OPTIONS_BOUNDARY')
    options = re.findall(r'^option\(MGFX_[A-Z0-9_]+\s+"[^"\n]*"\s+(?:ON|OFF)\)',
                         text[:text.index(boundary)], re.M)
    require(any(line.startswith('option(MGFX_BUILD_SCULPTURE_DOMAIN ') for line in options),
            'ASSERT_OPTION_SCAN')
    data = json.loads((SOURCE / 'CMakePresets.json').read_text())
    config = one(data['configurePresets'], PRESET)
    require(config.get('inherits') == 'core-system', 'ASSERT_INHERITS')
    require(config.get('binaryDir') == '${sourceDir}/../build/mgfx-sculpture-domain-system',
            'ASSERT_BINARY_DIR')
    build = one(data['buildPresets'], PRESET)
    require(build.get('configurePreset') == PRESET, 'ASSERT_BUILD_PRESET_CONFIGURE')
    require(build.get('targets') in (INSPECTOR, [INSPECTOR]), 'ASSERT_BUILD_PRESET_TARGET')
    require(not any(p['name'] == PRESET for p in data.get('testPresets', [])), 'ASSERT_TEST_PRESET')

    with tempfile.TemporaryDirectory(prefix='sculpture delivery ', dir=ROOT) as tmp:
        scratch = Path(tmp)
        preset_source = scratch / 'preset source with spaces'
        preset_source.mkdir()
        (preset_source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(PresetProbe LANGUAGES NONE)
''' + '\n'.join(options) + '''
get_cmake_property(cache_names CACHE_VARIABLES)
file(WRITE "${CMAKE_BINARY_DIR}/resolved.txt" "")
foreach(name IN LISTS cache_names)
    if(name MATCHES "^MGFX_")
        file(APPEND "${CMAKE_BINARY_DIR}/resolved.txt" "${name}=${${name}}\\n")
    endif()
endforeach()
''')

        def resolve(preset_data, name, build_name):
            (preset_source / 'CMakePresets.json').write_text(json.dumps(preset_data))
            build_dir = scratch / build_name
            command(['cmake', '--preset', name, '-S', str(preset_source), '-B', str(build_dir)], preset_source)
            return dict(line.split('=', 1) for line in (build_dir / 'resolved.txt').read_text().splitlines())

        def verify_domain(values):
            require(values.get('MGFX_DEPENDENCY_PROVIDER') == 'SYSTEM', 'ASSERT_PROVIDER')
            for option in options:
                name = option.split('(', 1)[1].split()[0]
                value = values.get(name, '').upper()
                require(value in ('ON', 'OFF', 'TRUE', 'FALSE', '1', '0'), f'ASSERT_BOOLEAN: {name}={value}')
                enabled = value in ('ON', 'TRUE', '1')
                require(enabled == (name == 'MGFX_BUILD_SCULPTURE_DOMAIN'),
                        f'ASSERT_DOMAIN_SELECTION: {name}={value}')

        verify_domain(resolve(data, PRESET, 'domain build'))
        for name, expected in (
            ('core-system', {'MGFX_BUILD_TESTS': 'ON', 'MGFX_BUILD_BACKEND': 'OFF',
                             'MGFX_BUILD_SCENE': 'OFF', 'MGFX_BUILD_ENGINE_MINIMAL': 'OFF',
                             'MGFX_BUILD_SCULPTURE_DOMAIN': 'OFF'}),
            ('desktop-minimal-system', {'MGFX_BUILD_TESTS': 'OFF', 'MGFX_BUILD_BACKEND': 'ON',
                                        'MGFX_BUILD_SCENE': 'ON', 'MGFX_BUILD_ENGINE_MINIMAL': 'ON',
                                        'MGFX_BUILD_DEMO': 'OFF', 'MGFX_BUILD_SCULPTURE_DOMAIN': 'OFF'}),
        ):
            values = resolve(data, name, name + ' build')
            for key, value in expected.items():
                require(values.get(key) == value, f'ASSERT_EXISTING_{name}: {key}={values.get(key)}')
            require(values.get('MGFX_DEPENDENCY_PROVIDER') == 'SYSTEM', f'ASSERT_EXISTING_PROVIDER: {name}')

        for case, key, value in (('domain removed', 'MGFX_BUILD_SCULPTURE_DOMAIN', None),
                                 ('legacy enabled', 'MGFX_BUILD_EPI_INTEGRATION', 'ON'),
                                 ('backend enabled', 'MGFX_BUILD_BACKEND', 'ON')):
            mutated = json.loads(json.dumps(data))
            variables = one(mutated['configurePresets'], PRESET)['cacheVariables']
            if value is None:
                variables.pop(key)
            else:
                variables[key] = value
            values = resolve(mutated, PRESET, case + ' build')
            try:
                verify_domain(values)
            except AssertionError as exc:
                require(f'ASSERT_DOMAIN_SELECTION: {key}=' in str(exc), f'wrong {case} failure: {exc}')
            else:
                raise AssertionError(f'ASSERT_NEGATIVE_CONTROL: {case} unexpectedly passed')

        probe = scratch / 'registration source with spaces'
        probe.mkdir()
        prelude = r'''cmake_minimum_required(VERSION 3.24)
project(RegistrationProbe LANGUAGES NONE)
# Create placeholder targets solely so production TARGET checks can execute.
macro(add_library name)
    if("${ARGV1}" STREQUAL "ALIAS")
        _add_library(${name} ALIAS ${ARGV2})
    else()
        _add_library(${name} INTERFACE)
    endif()
endmacro()
macro(add_executable name)
    _add_library(${name} INTERFACE)
    set_property(GLOBAL PROPERTY "sources_${name}" "${ARGN}")
endmacro()
macro(add_custom_target name)
    _add_library(${name} INTERFACE)
    set_property(GLOBAL PROPERTY "custom_${name}" "${ARGN}")
endmacro()
macro(add_custom_command)
    set_property(GLOBAL PROPERTY generated_command "${ARGN}")
endmacro()
macro(target_link_libraries name)
    set_property(GLOBAL PROPERTY "links_${name}" "${ARGN}")
endmacro()
macro(add_dependencies name)
    set_property(GLOBAL PROPERTY "deps_${name}" "${ARGN}")
endmacro()
macro(target_compile_definitions name)
    set_property(GLOBAL PROPERTY "defs_${name}" "${ARGN}")
endmacro()
macro(target_include_directories)
endmacro()
macro(target_compile_features)
endmacro()
_add_library(sculpt_resources INTERFACE)
_add_library(epiC::sculpt_resources ALIAS sculpt_resources)
set(MGFX_BUILD_SCULPTURE_DOMAIN ON)
set(MGFX_BUILD_EPI_INTEGRATION OFF)
'''
        assertions = r'''
get_property(sources GLOBAL PROPERTY sources_mgfx_epi_sculpt_preset_inspect)
if(NOT sources STREQUAL "../3dEpiSculpTMorph/SculpturePresetLibraryInspector.cpp")
    message(FATAL_ERROR "ASSERT_INSPECTOR_SOURCE: ${sources}")
endif()
get_property(links GLOBAL PROPERTY links_mgfx_epi_sculpt_preset_inspect)
if(NOT links STREQUAL "PRIVATE;epiC::sculpt_composition")
    message(FATAL_ERROR "ASSERT_INSPECTOR_LINK: ${links}")
endif()
get_property(defs GLOBAL PROPERTY defs_mgfx_epi_sculpt_preset_inspect)
set(expected "MGFX_EPI_SCULPT_PRESET_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../3dEpiSculpTMorph/presets\"")
if(NOT defs STREQUAL "PRIVATE;${expected}")
    message(FATAL_ERROR "ASSERT_PRESET_ROOT: ${defs}")
endif()
foreach(target epi_sculpt_math_catalog epi_sculpt_schema epi_sculpt_authoring epi_sculpt_composition epi_sculpt_control)
    get_property(deps GLOBAL PROPERTY "deps_${target}")
    if(NOT deps STREQUAL "mgfx_epi_generate_math")
        message(FATAL_ERROR "ASSERT_MATH_DEPENDENCY: ${target}: ${deps}")
    endif()
endforeach()
get_property(composition GLOBAL PROPERTY links_epi_sculpt_composition)
if(NOT composition STREQUAL "PUBLIC;epiC::sculpt_authoring")
    message(FATAL_ERROR "ASSERT_COMPOSITION_LINK: ${composition}")
endif()
get_property(authoring GLOBAL PROPERTY links_epi_sculpt_authoring)
if(NOT authoring STREQUAL "PUBLIC;epiC::sculpt_schema;epiC::sculpt_resources")
    message(FATAL_ERROR "ASSERT_AUTHORING_LINK: ${authoring}")
endif()
get_property(schema GLOBAL PROPERTY links_epi_sculpt_schema)
if(NOT schema STREQUAL "PUBLIC;epiC::sculpt_math_catalog")
    message(FATAL_ERROR "ASSERT_SCHEMA_LINK: ${schema}")
endif()
get_property(generated GLOBAL PROPERTY generated_command)
get_property(custom GLOBAL PROPERTY custom_mgfx_epi_generate_math)
set(generated_dir "${CMAKE_CURRENT_BINARY_DIR}/generated/epi")
set(epi_root "${CMAKE_CURRENT_SOURCE_DIR}/../epiC")
set(outputs "${generated_dir}/epi/transform/generated_inner_math.hpp"
    "${generated_dir}/generated_inner_math.cl" "${generated_dir}/generated_color_math.cl"
    "${generated_dir}/generated_seed_math.cl")
set(expected_custom DEPENDS ${outputs})
set(expected_command OUTPUT ${outputs}
    COMMAND "$<TARGET_FILE:mgfx_epi_codegen_inner_math>" "${epi_root}" "${generated_dir}"
    DEPENDS mgfx_epi_codegen_inner_math "${epi_root}/src/epi/transform/inner_descriptor.hpp"
    COMMENT "Generating epiC CPU and OpenCL math" VERBATIM)
get_property(generator_sources GLOBAL PROPERTY sources_mgfx_epi_codegen_inner_math)
if(NOT custom STREQUAL expected_custom OR NOT generated STREQUAL expected_command OR
   NOT generator_sources STREQUAL "EXCLUDE_FROM_ALL;${epi_root}/tools/codegen_runtime.cpp")
    message(FATAL_ERROR "ASSERT_GENERATOR_CHAIN: ${generated}; ${custom}; ${generator_sources}")
endif()
'''
        (probe / 'CMakeLists.txt').write_text(prelude + registration + assertions)
        command(['cmake', '-S', str(probe), '-B', str(scratch / 'registration build')], probe)
        (probe / 'CMakeLists.txt').write_text(prelude + registration.replace(link, '', 1) + assertions)
        command(['cmake', '-S', str(probe), '-B', str(scratch / 'broken link build')], probe,
                failure='ASSERT_INSPECTOR_LINK')

    print('PASS: resolved presets, production registration, generated-math chain, and named negative controls')
    print('Scope: placeholder targets and command stubs do not establish a real target graph, dependencies, build, link, or runtime.')


if __name__ == '__main__':
    try:
        run()
    except (AssertionError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f'FAIL: {exc}', file=sys.stderr)
        sys.exit(1)

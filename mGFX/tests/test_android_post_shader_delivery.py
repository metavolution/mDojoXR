#!/usr/bin/env python3
"""Exercise production shader registration and guards without compiling shaders.

Run from the checkout root. CMake executes the production options, shader loop,
variant parsing and shader helper in a LANGUAGES NONE scratch project. Its
add_custom_command is replaced by a recorder; no dependencies or GPU are used.
"""
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path.cwd()
SOURCE = ROOT / 'mGFX'
sys.dont_write_bytecode = True


def require(ok, message):
    if not ok:
        raise AssertionError(message)


def run_cmake(source, build, flags=(), expected=None):
    command = ['cmake', '-S', str(source), '-B', str(build), *flags]
    result = subprocess.run(command, cwd=ROOT, text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, timeout=30, check=False)
    if expected is None:
        require(result.returncode == 0, f'configure failed: {result.stdout}')
    else:
        require(result.returncode != 0 and expected in result.stdout,
                f'expected failure {expected!r}: {result.stdout}')
    return result


def section(text, start, end):
    require(text.count(start) == 1 and text.count(end) == 1,
            f'expected unique extraction markers: {start!r}, {end!r}')
    a, b = text.index(start), text.index(end)
    require(a < b, 'extraction markers out of order')
    return text[a:b]


def main():
    cmake = (SOURCE / 'CMakeLists.txt').read_text()
    options = section(cmake, 'option(MGFX_BUILD_TESTS ', 'include(cmake/MgfxDependencies.cmake)')
    shaders = section(cmake, 'if(MGFX_BUILD_BACKEND)\n    if(NOT Vulkan_GLSLC_EXECUTABLE)',
                      '    if(_mgfx_nature_material)') + '\nendif()\n'
    schema = section(cmake, '    add_executable(mgfx_test_schema tests/test_schema.cpp)',
                     '    add_executable(mgfx_test_math tests/test_math.cpp)')
    require('option(MGFX_BUILD_ANDROID_POST_SHADERS ' in options, 'missing production option')
    android_guard = '''if(MGFX_BUILD_BACKEND AND ANDROID AND NOT MGFX_BUILD_ANDROID_POST_SHADERS)
    message(FATAL_ERROR "Android backend requires MGFX_BUILD_ANDROID_POST_SHADERS=ON for its post and bloom shaders")
endif()'''
    require(options.count(android_guard) == 1, 'missing or moved Android pre-dependency guard')

    # Recorder consumes the real mgfx_compile_shader custom-command arguments.
    prelude = r'''cmake_minimum_required(VERSION 3.24)
project(shader_probe LANGUAGES NONE)
macro(add_executable target)
    add_library(${target} INTERFACE)
endmacro()
macro(target_link_libraries)
endmacro()
macro(target_compile_definitions target scope)
    if(NOT "${target}" STREQUAL "mgfx_test_schema" OR NOT "${scope}" STREQUAL "PRIVATE")
        message(FATAL_ERROR "schema definitions must be target-private")
    endif()
    _target_compile_definitions(${target} INTERFACE ${ARGN})
endmacro()
macro(add_test)
endmacro()
macro(set_tests_properties)
endmacro()
macro(add_custom_command)
    cmake_parse_arguments(record "VERBATIM" "OUTPUT;DEPENDS;DEPFILE;WORKING_DIRECTORY;COMMENT" "COMMAND" ${ARGN})
    if(record_UNPARSED_ARGUMENTS OR NOT record_OUTPUT OR NOT record_DEPENDS OR NOT record_DEPFILE)
        message(FATAL_ERROR "unexpected shader custom command: ${ARGN}")
    endif()
    string(JOIN "^" command ${record_COMMAND})
    set_property(GLOBAL APPEND PROPERTY shader_records "${record_OUTPUT}|${record_DEPENDS}|${record_DEPFILE}|${command}")
endmacro()
set(Vulkan_GLSLC_EXECUTABLE fixture-glslc)
'''
    boundary = '''\nif(EXPECT_GUARD)
    message(FATAL_ERROR "ASSERT_GUARD_BYPASSED")
endif()
'''
    tail = '''\nget_property(records GLOBAL PROPERTY shader_records)
string(JOIN "\\n" lines ${records})
file(WRITE "${CMAKE_BINARY_DIR}/records.txt" "${lines}\\n")
'''
    schema_tail = '''\nif(MGFX_BUILD_TESTS)
''' + schema + '''
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/schema-definitions.txt"
    CONTENT "$<TARGET_GENEX_EVAL:mgfx_test_schema,$<TARGET_PROPERTY:mgfx_test_schema,INTERFACE_COMPILE_DEFINITIONS>>")
file(GENERATE OUTPUT "${CMAKE_BINARY_DIR}/schema-dependencies.txt"
    CONTENT "$<TARGET_PROPERTY:mgfx_test_schema,MANUALLY_ADDED_DEPENDENCIES>")
endif()
'''
    append_marker = '    list(APPEND MGFX_SHADER_SRCS ${MGFX_MOBILE_SHADER_SRCS})'
    require(shaders.count(append_marker) == 1, 'mobile append marker missing')
    sky_removed = shaders.replace(append_marker, append_marker + '''
    list(REMOVE_ITEM MGFX_SHADER_SRCS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/mobile/sky_quest.frag")''', 1)

    with tempfile.TemporaryDirectory(prefix='.shader-delivery-', dir=ROOT) as scratch_name:
        scratch = Path(scratch_name)
        source = scratch / 'source'
        source.mkdir()
        for name in ('shaders', 'include', 'cmake'):
            (source / name).symlink_to(SOURCE / name, target_is_directory=True)
        project = source / 'CMakeLists.txt'

        def configure(label, option_text=options, shader_text=shaders, flags=(), expected=None):
            project.write_text(prelude + option_text + boundary + shader_text + tail + schema_tail)
            build = scratch / label
            run_cmake(source, build, flags, expected)
            if expected:
                return {}
            settings = dict(flag[2:].split('=', 1) for flag in flags if flag.startswith('-D') and '=' in flag)
            definitions = build / 'schema-definitions.txt'
            if settings.get('MGFX_BUILD_TESTS', 'ON') == 'ON':
                expected_definitions = {
                    'MGFX_TEST_ANDROID_POST_SHADERS=' + ('1' if settings.get('MGFX_BUILD_ANDROID_POST_SHADERS', 'ON') == 'ON' else '0'),
                    'MGFX_TEST_IMPLICIT_GBUFFER=' + ('1' if settings.get('MGFX_ENABLE_IMPLICIT_GBUFFER', 'OFF') == 'ON' else '0'),
                }
                require(definitions.exists() and set(definitions.read_text().split(';')) == expected_definitions,
                        'schema target compile definitions do not match artifact options')
                dependencies = (build / 'schema-dependencies.txt').read_text()
                expected_dependencies = 'mgfx_shaders' if settings.get('MGFX_BUILD_BACKEND', 'ON') == 'ON' else ''
                require(dependencies == expected_dependencies,
                        f'wrong schema shader dependency: {dependencies!r}')
            else:
                require(not definitions.exists(), 'schema test target appeared with tests disabled')
            records = {}
            for line in (build / 'records.txt').read_text().splitlines():
                if not line:
                    continue
                parts = line.split('|')
                require(len(parts) == 4, f'malformed custom command: {line}')
                output, dep, depfile, command = parts
                relative = str(Path(output).relative_to(build))
                require(relative not in records, f'duplicate output {relative}')
                require(depfile == output + '.d', f'wrong depfile for {relative}')
                require('-MD' in command and '-MF' in command and '-MT' in command,
                        f'missing compiler depfile arguments for {relative}')
                require(depfile in command and output in command, f'wrong compiler outputs for {relative}')
                normalized = [part.replace(str(build), '<build>').replace(str(source), '<source>')
                              for part in (dep, depfile, command)]
                records[relative] = normalized
            return records

        base = ['-DMGFX_BUILD_BACKEND=ON', '-DMGFX_BUILD_SCENE=ON',
                '-DMGFX_BUILD_TESTS=OFF', '-DMGFX_BUILD_DEMO=OFF',
                '-DMGFX_BUILD_ENGINE_MINIMAL=OFF', '-DMGFX_ENABLE_PROC2B=OFF']
        on = configure('on', flags=base + ['-DMGFX_BUILD_ANDROID_POST_SHADERS=ON'])
        default = configure('default', flags=base)
        off = configure('off', flags=base + ['-DMGFX_BUILD_ANDROID_POST_SHADERS=OFF'])
        removed = {'shaders/mobile/post_quest.frag.spv', 'shaders/mobile/bloom_quest.frag.spv'}
        sky = {'shaders/mobile/sky_quest.frag.spv',
               'shaders/mobile/sky_quest.frag.MGFX_SKY_DIRECT_OUTPUT_1.spv',
               'shaders/mobile/sky_quest.vert.spv'}

        def compare(on_records, off_records):
            require(on_records.keys() - off_records.keys() == removed and
                    not off_records.keys() - on_records.keys(), 'OFF must omit exactly the two Android post outputs')
            require(sky <= off_records.keys(), 'all three sky outputs must remain')
            require(all(on_records[key] == off_records[key] for key in off_records),
                    'retained shader source, depfile, or compiler arguments changed')
            require('-DMGFX_SKY_DIRECT_OUTPUT=1' in off_records[
                'shaders/mobile/sky_quest.frag.MGFX_SKY_DIRECT_OUTPUT_1.spv'][2],
                'sky direct variant missing its define')
        require(default == on, 'unset option must default ON')
        require({key for key in on if key.startswith('shaders/mobile/')} == sky | removed,
                'default mobile catalog must retain its five current outputs')
        compare(on, off)
        require(configure('android-on', flags=base + ['-DANDROID=ON']) == on,
                'Android must retain its default shader catalog')
        require(configure('backend-tests-on', flags=base + ['-DMGFX_BUILD_TESTS=ON']) == on,
                'backend tests must retain their default shader catalog')
        mutated = configure('sky-negative', shader_text=sky_removed,
                            flags=base + ['-DMGFX_BUILD_ANDROID_POST_SHADERS=OFF'])
        try:
            compare(on, mutated)
        except AssertionError as exc:
            require('exactly the two' in str(exc), f'unexpected sky negative result: {exc}')
        else:
            raise AssertionError('sky omission negative control was not detected')

        bad_android = base + ['-DANDROID=ON', '-DMGFX_BUILD_ANDROID_POST_SHADERS=OFF', '-DEXPECT_GUARD=ON']
        configure('android-guard', flags=bad_android,
                  expected='Android backend requires MGFX_BUILD_ANDROID_POST_SHADERS=ON')
        configure('android-removed', option_text=options.replace(android_guard, '', 1),
                  flags=bad_android, expected='ASSERT_GUARD_BYPASSED')
        test_base = [f for f in base if f != '-DMGFX_BUILD_TESTS=OFF'] + ['-DMGFX_BUILD_TESTS=ON']
        for implicit in ('OFF', 'ON'):
            with_post = configure('tests-post-on-' + implicit, flags=test_base + [
                '-DMGFX_BUILD_ANDROID_POST_SHADERS=ON', '-DMGFX_ENABLE_IMPLICIT_GBUFFER=' + implicit])
            without_post = configure('tests-post-off-' + implicit, flags=test_base + [
                '-DMGFX_BUILD_ANDROID_POST_SHADERS=OFF', '-DMGFX_ENABLE_IMPLICIT_GBUFFER=' + implicit])
            compare(with_post, without_post)
            require(without_post == off if implicit == 'OFF' else 'shaders/implicit_gbuffer.frag.spv' in without_post,
                    'backend tests changed the requested shader catalog')
        cpu = configure('cpu-tests', flags=['-DMGFX_BUILD_BACKEND=OFF', '-DMGFX_BUILD_SCENE=OFF',
                  '-DMGFX_BUILD_DEMO=OFF', '-DMGFX_ENABLE_PROC2B=OFF', '-DMGFX_BUILD_TESTS=ON',
                  '-DMGFX_BUILD_ANDROID_POST_SHADERS=OFF'])
        require(not cpu, 'backend-OFF CPU tests must register no shader outputs')

        # Let CMake resolve the real preset inheritance in a compiler-free project.
        preset_source = scratch / 'preset-source'
        preset_source.mkdir()
        shutil.copyfile(SOURCE / 'CMakePresets.json', preset_source / 'CMakePresets.json')
        (preset_source / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.24)
project(preset_probe LANGUAGES NONE)
file(WRITE "${CMAKE_BINARY_DIR}/resolved.json" "{\\"post\\":\\"${MGFX_BUILD_ANDROID_POST_SHADERS}\\",\\"tests\\":\\"${MGFX_BUILD_TESTS}\\",\\"backend\\":\\"${MGFX_BUILD_BACKEND}\\"}")
''')
        preset_build = scratch / 'preset-build'
        run_cmake(preset_source, preset_build, ['--preset', 'desktop-minimal-system'])
        resolved = json.loads((preset_build / 'resolved.json').read_text())
        require(resolved == {'post': 'OFF', 'tests': 'OFF', 'backend': 'ON'},
                f'wrong desktop preset resolution: {resolved}')
    print('PASS: real shader loop/helper, variants, depfiles, default/preset, guards and negative controls')
    print('Scope: CMake recorder only; no dependencies, compilation, shader execution or GPU.')


if __name__ == '__main__':
    try:
        main()
    except (AssertionError, OSError, ValueError, subprocess.SubprocessError) as exc:
        print(f'FAIL: {exc}', file=sys.stderr)
        sys.exit(1)

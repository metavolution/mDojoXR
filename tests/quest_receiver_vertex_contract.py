#!/usr/bin/env python3
"""Verify Direct mesh vertices omit unused water work, while Stage 3 keeps it."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / 'toolchain/android-sdk/ndk/30.0.16248370/shader-tools/linux-x86_64'


def run(*args):
    return subprocess.run([str(a) for a in args], cwd=ROOT, check=True,
                          capture_output=True, text=True).stdout


def binding_present(disassembly, binding):
    for variable in re.findall(r'OpDecorate (%\S+) Binding ' + str(binding) + r'\b', disassembly):
        if re.search(r'OpDecorate ' + re.escape(variable) + r' DescriptorSet 0\b', disassembly):
            return True
    return False


def main():
    scratch_root = ROOT / 'build/quest-receiver-vertex-contract'
    scratch_root.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch_root) as directory:
        directory = Path(directory)
        for shader in ('mesh.vert', 'mesh_compact.vert'):
            source = ROOT / 'mGFX/shaders' / shader
            directive = '//!variant MGFX_MESH_STABLE_BASE=1 MGFX_MESH_WRITE_VELOCITY=0 MGFX_MESH_RECEIVER_LIGHTING=0'
            assert directive in source.read_text(), f'{shader}: missing cooked variant directive'
            for receiver in (0, 1):
                output = directory / f'{shader}.{receiver}.spv'
                defines = ['MGFX_MESH_STABLE_BASE=1', 'MGFX_MESH_WRITE_VELOCITY=0']
                if receiver == 0:
                    defines.append('MGFX_MESH_RECEIVER_LIGHTING=0')
                run(TOOLS / 'glslc', '-O', '--target-env=vulkan1.3',
                    '-I', ROOT / 'mGFX/shaders', '-I', ROOT / 'mGFX/include',
                    *['-D' + d for d in defines], source, '-o', output)
                run(TOOLS / 'spirv-val', '--target-env', 'vulkan1.3', output)
                asm = run(TOOLS / 'spirv-dis', output)
                for binding in (17, 18):
                    assert binding_present(asm, binding) == bool(receiver), (
                        f'{shader}: binding {binding}, receiver={receiver}')
        # Compile and run the actual header-owned selector; no duplicated Python
        # implementation of CMake's naming or recipe logic participates.
        source = directory / 'recipe.cpp'
        source.write_text(r'''
#include "mgfx/MeshShaderRecipe.h"
#include <cassert>
#include <string>
int main() {
    using namespace mgfx;
    MeshShaderRecipe recipe;
    recipe.directOutput = true;
    for (bool compact : {false, true}) {
        recipe.compact = compact;
        const auto direct = meshShaderModules(recipe).vertex;
        const std::string expected = std::string("shaders/") +
            (compact ? "mesh_compact.vert" : "mesh.vert") +
            ".MGFX_MESH_RECEIVER_LIGHTING_0.MGFX_MESH_STABLE_BASE_1.MGFX_MESH_WRITE_VELOCITY_0.spv";
        assert(direct == expected);
        recipe.directOutput = false;
        recipe.fullDirectLighting = true;
        assert(meshShaderModules(recipe).vertex.find("MGFX_MESH_RECEIVER_LIGHTING") == std::string::npos);
        recipe.fullDirectLighting = false;
        recipe.directOutput = true;
    }
    recipe.compact = false;
    recipe.waterVertex = true;
    const auto water = meshShaderModules(recipe).vertex;
    assert(water.find("MGFX_MESH_RECEIVER_LIGHTING") == std::string::npos);
    assert(water.find("MGFX_WATER_COMPACT_1") != std::string::npos);
}
''')
        binary = directory / 'recipe'
        run('c++', '-std=c++23', '-I', ROOT / 'mGFX/include', source, '-o', binary)
        run(binary)
    print('PASS: Direct full/compact receiver-free SPIR-V and ordinary receiver descriptors; recipe selection')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Compile actual mesh variants and verify mobile raster-depth ownership."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import re

ROOT = Path(__file__).resolve().parents[1]


@unittest.skipUnless(all(shutil.which(tool) for tool in ('glslc', 'spirv-dis', 'spirv-val')),
                     'requires project shader compiler and SPIR-V tools')
class QuestMeshShaderContract(unittest.TestCase):
    def test_room01s3_analytic_guide_shader_interfaces(self):
        # Inspect optimized modules actually consumed by the Vulkan pipeline;
        # the room's flat COLOR_0 parameter block must survive both stages.
        audit = ROOT / 'build/audit'
        audit.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='guide-shader-contract-', dir=audit) as temporary:
            modules = {}
            for stage in ('vert', 'frag'):
                output = Path(temporary) / f'guide.{stage}.spv'
                subprocess.run(['glslc', '-O', '--target-env=vulkan1.3',
                    '-I', str(ROOT / 'mGFX/shaders'),
                    '-I', str(ROOT / 'mGFX/include'),
                    str(ROOT / f'mGFX/shaders/mesh_opaque_unlit_guide.{stage}'),
                    '-o', str(output)], check=True, capture_output=True, text=True)
                subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(output)],
                               check=True, capture_output=True, text=True)
                modules[stage] = subprocess.check_output(['spirv-dis', str(output)], text=True)

        def interface(asm, storage):
            locations = {variable: int(location) for variable, location in re.findall(
                r'OpDecorate (%\S+) Location (\d+)', asm)}
            variables = dict(re.findall(
                rf'(%\S+) = OpVariable (%\S+) {storage}\b', asm))
            pointers = dict(re.findall(
                rf'(%\S+) = OpTypePointer {storage} (%\S+)', asm))
            vectors = {name: (scalar, int(width)) for name, scalar, width in re.findall(
                r'(%\S+) = OpTypeVector (%\S+) (\d+)', asm)}
            float_types = set(re.findall(r'(%\S+) = OpTypeFloat 32\b', asm))
            result = {}
            for variable, pointer in variables.items():
                if variable not in locations:
                    continue  # Built-in variables have no user location.
                scalar, width = vectors[pointers[pointer]]
                self.assertIn(scalar, float_types)
                location = locations[variable]
                self.assertNotIn(location, result)
                flat = re.search(rf'OpDecorate {re.escape(variable)} Flat\b', asm) is not None
                result[location] = (width, flat)
            return result

        expected_varyings = {0: (2, False), 1: (4, True), 2: (4, False)}
        self.assertEqual(interface(modules['vert'], 'Output'), expected_varyings)
        self.assertEqual(interface(modules['frag'], 'Input'), expected_varyings)
        self.assertEqual(interface(modules['vert'], 'Input'),
                         {0: (3, False), 3: (4, False), 5: (4, False),
                          6: (4, False), 7: (4, False), 8: (4, False),
                          9: (4, False), 10: (4, False)})
        self.assertEqual(interface(modules['frag'], 'Output'), {0: (4, False)})

        def block_offsets(asm, storage, variable):
            pointer = re.search(
                rf'{re.escape(variable)} = OpVariable (%\S+) {storage}\b', asm).group(1)
            block = re.search(
                rf'{re.escape(pointer)} = OpTypePointer {storage} (%\S+)', asm).group(1)
            return [(int(i), int(offset)) for i, offset in re.findall(
                rf'OpMemberDecorate {re.escape(block)} (\d+) Offset (\d+)', asm)]

        for stage, asm in modules.items():
            with self.subTest(stage=stage):
                push = re.search(r'(%\S+) = OpVariable %\S+ PushConstant\b', asm).group(1)
                self.assertEqual(sorted(block_offsets(asm, 'PushConstant', push)),
                                 list(enumerate([0, 64, 80, 84, 88, 92, 96])))
                binding = re.search(r'OpDecorate (%\S+) Binding 2\b', asm).group(1)
                self.assertRegex(asm, rf'OpDecorate {re.escape(binding)} DescriptorSet 0\b')
                expected_view = (
                    [0, 64, 256, 512, 528, 544, 560, 624,
                     640, 656, 672, 688, 704, 720, 784, 800,
                     816, 832, 848, 864, 880, 896, 912, 928]
                    if stage == 'vert' else
                    [0, 64, 256, 512, 528, 544, 560, 624,
                     640, 656, 672, 688, 704, 720, 784, 800])
                self.assertEqual(sorted(block_offsets(asm, 'Uniform', binding)),
                                 list(enumerate(expected_view)))
        self.assertRegex(modules['frag'], r'OpDecorate %\S+ SpecId 1\b')
        self.assertNotIn('DepthReplacing', modules['frag'])
        self.assertNotIn('BuiltIn FragDepth', modules['frag'])

    def test_geometric_normals_retain_specular_aa_without_texture(self):
        source = (ROOT / 'mGFX/shaders/mesh.frag').read_text()
        # No material-map predicate may suppress derivatives of interpolated
        # geometric normals. Check both lobes and their use in roughness.
        self.assertRegex(source, r'float\s+normalAaVariance\s*=\s*normalDerivativeVariance\(N\)\s*;')
        self.assertRegex(source, r'float\s+clearcoatNormalAaVariance\s*=\s*normalDerivativeVariance\(Ncc\)\s*;')
        self.assertRegex(source, r'roughness\s*=\s*roughnessWithNormalAA\(roughness,\s*normalAaVariance\)')
        self.assertRegex(source, r'ccRoughness\s*=\s*roughnessWithNormalAA\(ccRoughness,\s*clearcoatNormalAaVariance\)')

    def test_direct_mesh_and_sky_share_complete_view_abi(self):
        audit = ROOT / 'build/audit'
        audit.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='direct-shader-contract-', dir=audit) as temporary:
            for name, defines in (
                ('mobile/sky_quest.frag', ['MGFX_SKY_DIRECT_OUTPUT=1']),
                ('mesh.frag', ['MGFX_MESH_STABLE_BASE=1', 'MGFX_MESH_LIGHTING_STAGE=1',
                               'MGFX_MESH_WRITE_NORMAL_GBUFFER=0', 'MGFX_MESH_DIRECT_OUTPUT=1']),
                ('mesh.frag', ['MGFX_MESH_STABLE_BASE=1', 'MGFX_MESH_LIGHTING_STAGE=1',
                               'MGFX_MESH_WRITE_NORMAL_GBUFFER=0', 'MGFX_MESH_DIRECT_OUTPUT=1',
                               'MGFX_MESH_CORE_MATERIAL=1']),
            ):
                with self.subTest(shader=name, defines=defines):
                    output = Path(temporary) / 'direct.spv'
                    subprocess.run(['glslc', '-O', '--target-env=vulkan1.3',
                        '-I', str(ROOT / 'mGFX/shaders'),
                        '-I', str(ROOT / 'mGFX/include'),
                        *['-D' + d for d in defines],
                        str(ROOT / 'mGFX/shaders' / name), '-o', str(output)],
                        check=True, capture_output=True, text=True)
                    subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(output)],
                                   check=True, capture_output=True, text=True)
                    asm = subprocess.check_output(['spirv-dis', str(output)], text=True)
                    # Resolve binding2 -> variable -> pointer -> struct from the
                    # shipping optimized module; debug names are unnecessary.
                    binding = re.search(r'OpDecorate (%\S+) Binding 2\b', asm).group(1)
                    self.assertIsNotNone(re.search(rf'OpDecorate {re.escape(binding)} DescriptorSet 0\b', asm))
                    pointer = re.search(rf'{re.escape(binding)} = OpVariable (%\S+) Uniform', asm).group(1)
                    block = re.search(rf'{re.escape(pointer)} = OpTypePointer Uniform (%\S+)', asm).group(1)
                    offsets = [(int(i), int(offset)) for i, offset in re.findall(
                        rf'OpMemberDecorate {re.escape(block)} (\d+) Offset (\d+)', asm)]
                    expected = [0, 64, 256, 512, 528, 544, 560, 624,
                                640, 656, 672, 688, 704, 720, 784, 800,
                                816, 832, 848, 864, 880, 896, 912, 928,
                                992, 1056]
                    self.assertEqual(sorted(offsets), list(enumerate(expected)))
                    for member in (0, 1, 2, 6, 13, 23, 24):
                        self.assertIsNotNone(re.search(
                            rf'OpMemberDecorate {re.escape(block)} {member} MatrixStride 16\b', asm),
                            f'matrix stride mismatch at view member {member}')
                    self.assertNotIn('DepthReplacing', asm)
                    self.assertNotIn('BuiltIn FragDepth', asm)

    def test_mobile_uses_raster_depth_and_injection_variants_retain_depth_writes(self):
        audit = ROOT / 'build/audit'
        audit.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(prefix='quest-mesh-contract-', dir=audit) as temporary:
            for stage in (1, 2, 3):
                for core in (0, 1):
                    for gbuffer in (0, 1):
                        for alpha_mask in (0, 1):
                            with self.subTest(stage=stage, core=core, gbuffer=gbuffer, alpha_mask=alpha_mask):
                                output = Path(temporary) / f'{stage}-{core}-{gbuffer}-{alpha_mask}.spv'
                                subprocess.run(['glslc', '-O', '--target-env=vulkan1.3',
                                    '-I', str(ROOT / 'mGFX/shaders'),
                                    '-I', str(ROOT / 'mGFX/include'),
                                    '-DMGFX_MESH_STABLE_BASE=1', f'-DMGFX_MESH_LIGHTING_STAGE={stage}',
                                    f'-DMGFX_MESH_CORE_MATERIAL={core}',
                                    f'-DMGFX_MESH_WRITE_NORMAL_GBUFFER={gbuffer}',
                                    f'-DMGFX_MESH_ALPHA_MASK={alpha_mask}',
                                    str(ROOT / 'mGFX/shaders/mesh.frag'), '-o', str(output)],
                                    check=True, capture_output=True, text=True)
                                subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(output)],
                                               check=True, capture_output=True, text=True)
                                assembly = subprocess.check_output(['spirv-dis', str(output)], text=True)
                                # Raster depth is never overwritten inside `mesh.frag` (enabling hardware LRZ / EZ):
                                self.assertNotIn('DepthReplacing', assembly)
                                self.assertNotIn('BuiltIn FragDepth', assembly)
                                # Solid opaque variants force EarlyFragmentTests for Adreno LRZ/EZ;
                                # alpha-mask cutout variants omit EarlyFragmentTests so discard controls depth writes.
                                self.assertEqual('EarlyFragmentTests' in assembly, alpha_mask == 0)

            # Implicit G-buffer depth-injection owns DepthReplacing + BuiltIn FragDepth in its dedicated shader:
            inj_out = Path(temporary) / 'implicit_gbuffer.spv'
            subprocess.run(['glslc', '-O', '--target-env=vulkan1.3',
                '-I', str(ROOT / 'mGFX/shaders'),
                '-I', str(ROOT / 'mGFX/include'),
                str(ROOT / 'mGFX/shaders/implicit_gbuffer.frag'), '-o', str(inj_out)],
                check=True, capture_output=True, text=True)
            subprocess.run(['spirv-val', '--target-env', 'vulkan1.3', str(inj_out)],
                           check=True, capture_output=True, text=True)
            inj_asm = subprocess.check_output(['spirv-dis', str(inj_out)], text=True)
            self.assertIn('DepthReplacing', inj_asm)
            self.assertIn('BuiltIn FragDepth', inj_asm)
            self.assertNotIn('EarlyFragmentTests', inj_asm)


if __name__ == '__main__':
    unittest.main()

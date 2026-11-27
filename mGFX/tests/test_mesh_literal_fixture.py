"""Exercise real pre-native shader admission using the configured shader build."""
from pathlib import Path
import struct
import subprocess
import sys

binary, shaders, work = map(Path, sys.argv[1:])
work.mkdir(parents=True, exist_ok=True)
fragment = shaders / "mesh.frag.MGFX_MESH_LIGHTING_STAGE_3.MGFX_MESH_STABLE_BASE_1.MGFX_MESH_WRITE_NORMAL_GBUFFER_0.spv"
alpha = shaders / "mesh.frag.MGFX_MESH_ALPHA_MASK_1.MGFX_MESH_LIGHTING_STAGE_3.MGFX_MESH_STABLE_BASE_1.MGFX_MESH_WRITE_NORMAL_GBUFFER_0.spv"
vertex = shaders / "mesh.vert.MGFX_MESH_STABLE_BASE_1.MGFX_MESH_WRITE_VELOCITY_0.spv"
data = fragment.read_bytes()
words = list(struct.unpack(f"<{len(data)//4}I", data))
float_types = set()
changed = False
index = 5
old = struct.unpack("<I", struct.pack("<f", 0.04))[0]
new = struct.unpack("<I", struct.pack("<f", 0.041))[0]
while index < len(words):
    size, opcode = words[index] >> 16, words[index] & 0xffff
    if size == 0 or index + size > len(words):
        raise RuntimeError("malformed configured fragment")
    if opcode == 22 and size == 3 and words[index+2] == 32:
        float_types.add(words[index+1])
    if opcode == 43 and size == 4 and words[index+1] in float_types and words[index+3] == old:
        words[index+3] = new
        changed = True
        break
    index += size
if not changed:
    raise RuntimeError("material coefficient fixture changed; update the meaningful edit")
edited = work / "literal-edit.spv"
edited.write_bytes(struct.pack(f"<{len(words)}I", *words))
subprocess.run([str(binary.resolve()), str(work / "native"), str(vertex),
                str(fragment), str(edited), str(alpha)], check=True)

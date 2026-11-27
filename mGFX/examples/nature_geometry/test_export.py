"""Exercise the real executable and validate its OBJ, without native graphics."""
import math
import pathlib
import subprocess
import sys
import tempfile


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def parse_obj(path, seed, variant):
    vertices, normals, uvs, faces = [], [], [], []
    lines = path.read_text().splitlines()
    require(bool(lines) and lines[0] ==
            f"# epi_nature_geometry boulder seed={seed} variant={variant}",
            f"{path.name}: wrong recipe header")
    for line in lines:
        fields = line.split()
        if not fields:
            continue
        kind = fields[0]
        if kind in ("v", "vn", "vt"):
            expected = {"v": 7, "vn": 4, "vt": 3}[kind]
            require(len(fields) == expected, f"{path.name}: malformed {kind}")
            values = tuple(map(float, fields[1:]))
            {"v": vertices, "vn": normals, "vt": uvs}[kind].append(values)
        elif kind == "f":
            require(len(fields) == 4, f"{path.name}: face is not a triangle")
            indices = [tuple(map(int, item.split("/"))) for item in fields[1:]]
            require(all(len(index) == 3 for index in indices),
                    f"{path.name}: malformed face reference")
            faces.append(indices)

    require(len(vertices) == len(normals) == len(uvs) == 2562,
            f"{path.name}: unexpected vertex, normal or UV count")
    require(len(faces) == 5120, f"{path.name}: unexpected triangle count")
    require(all(math.isfinite(value) for row in vertices + normals + uvs for value in row),
            f"{path.name}: nonfinite vertex attribute")
    require(all(abs(sum(value * value for value in normal) - 1.0) < 1e-4
                for normal in normals), f"{path.name}: non-unit normal")
    require(all(a == b == c and 1 <= a <= len(vertices)
                for face in faces for a, b, c in face),
            f"{path.name}: invalid position/UV/normal reference")
    return vertices, normals, [tuple(ref[0] - 1 for ref in face) for face in faces]


def main():
    require(len(sys.argv) == 3, "usage: test_export.py EXPORTER WORK_DIRECTORY")
    exe = pathlib.Path(sys.argv[1]).resolve()
    work = pathlib.Path(sys.argv[2]).resolve()
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="nature-export-", dir=work) as temp:
        root = pathlib.Path(temp)

        def export(name, *arguments):
            path = root / name
            result = subprocess.run([str(exe), str(path), *arguments], capture_output=True, text=True)
            require(result.returncode == 0 and path.is_file(),
                    f"{name}: export failed ({result.returncode}): {result.stderr}")
            return path

        baseline = export("baseline.obj", "42", "0")
        repeat = export("repeat.obj", "42", "0")
        default = export("default.obj")
        other_seed = export("other-seed.obj", "43", "0")
        variants = [baseline, export("variant-1.obj", "42", "1"),
                    export("variant-2.obj", "42", "2")]
        require(baseline.read_bytes() == repeat.read_bytes(), "same recipe was not deterministic")
        require(baseline.read_bytes() == default.read_bytes(), "default differs from explicit 42/0")

        meshes = [parse_obj(path, 42, variant) for variant, path in enumerate(variants)]
        other_vertices, _, _ = parse_obj(other_seed, 43, 0)
        # Ignore the header and vertex colors: the seed must change geometry itself.
        require([vertex[:3] for vertex in meshes[0][0]] !=
                [vertex[:3] for vertex in other_vertices],
                "different seeds produced identical vertex positions")
        positions = [[vertex[:3] for vertex in mesh[0]] for mesh in meshes]
        require(all(positions[a] != positions[b] for a in range(3) for b in range(a)),
                "different variants produced identical vertex positions")

        vertices, normals, faces = meshes[0]
        opposed = 0
        for a, b, c in faces:
            pa, pb, pc = vertices[a][:3], vertices[b][:3], vertices[c][:3]
            ab = [pb[i] - pa[i] for i in range(3)]
            ac = [pc[i] - pa[i] for i in range(3)]
            cross = (ab[1]*ac[2]-ab[2]*ac[1], ab[2]*ac[0]-ab[0]*ac[2],
                     ab[0]*ac[1]-ab[1]*ac[0])
            average_normal = [normals[a][i] + normals[b][i] + normals[c][i] for i in range(3)]
            opposed += sum(cross[i] * average_normal[i] for i in range(3)) <= 0
        # Preserve source topology even where displacement locally inverts a face.
        require(opposed < len(faces) // 100, "too many baseline faces oppose their normals")

        for index, arguments in enumerate((
                ("42",), ("42", "0", "extra"),
                ("bad", "0"), ("42x", "0"), ("-1", "0"), ("4294967296", "0"),
                ("42", "bad"), ("42", "1x"), ("42", "-1"),
                ("42", "3"), ("42", "2147483648"))):
            path = root / f"invalid-{index}.obj"
            result = subprocess.run([str(exe), str(path), *arguments], capture_output=True, text=True)
            require(result.returncode != 0 and not path.exists() and "wrote " not in result.stdout,
                    f"invalid arguments {arguments!r} accepted or produced output")
        no_arguments = subprocess.run([str(exe)], capture_output=True, text=True)
        require(no_arguments.returncode != 0 and "wrote " not in no_arguments.stdout,
                "missing output argument was accepted")
        result = subprocess.run([str(exe), str(root), "42", "0"], capture_output=True, text=True)
        require(result.returncode != 0 and "wrote " not in result.stdout,
                "directory destination was reported as successful")
    print("OBJ identity, geometry, attributes, topology, and failure paths verified; "
          f"{opposed} baseline triangles oppose their averaged normals")


if __name__ == "__main__":
    main()

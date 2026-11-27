"""Exercise the selected-level helper and acceptance methods with host sinks."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/MeshLodGroup.cpp"
FIXTURE = ROOT / "mGFX/tests/test_mesh_lod_submission.cpp"


def block(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError("unclosed production method: " + signature)


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=90)
    if expected is not None:
        if result.returncode != 1 or result.stdout.strip() or result.stderr.strip() != expected:
            raise AssertionError(f"{label} missed intended assertion: {result.stdout}{result.stderr}")
        print(f"{label}: expected assertion observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed: {result.stdout}{result.stderr}")
    elif result.stdout.strip():
        print(result.stdout.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=("early-proposal", "wrong-level", "invalid-level",
                                                   "missing-transaction-guard", "missing-rollback"),
                        action="append", default=[])
    args = parser.parse_args()
    source = SOURCE.read_text()
    signatures = ("MeshLodAcceptance::MeshLodAcceptance(",
                  "std::optional<std::size_t> MeshLodAcceptance::accepted(",
                  "void MeshLodAcceptance::propose(",
                  "bool MeshLodAcceptance::commitOnSubmit(",
                  "std::optional<std::size_t> drawMeshLodLevel(")
    methods = "\n\n".join(block(source, signature) for signature in signatures)
    controls = {
        "missing-transaction-guard": (
            "    if (draw.drawTransactionActive()) return std::nullopt;\n", "",
            "transaction admitted or retained geometry"),
        "missing-rollback": (
            "        else std::copy(state->accepted.begin(), state->accepted.end(), state->proposed.begin());",
            "        else (void)state;",
            "rejected submission left stale proposal"),
        "early-proposal": (
            "    if (!draw.tryDrawMesh(group.levels()[level].mesh, material, model, tint)) return std::nullopt;\n"
            "    acceptance.propose(placement, level);",
            "    acceptance.propose(placement, level);\n"
            "    if (!draw.tryDrawMesh(group.levels()[level].mesh, material, model, tint)) return std::nullopt;",
            "rejected draw changed proposal"),
        "wrong-level": ("group.levels()[level].mesh", "group.levels()[0].mesh",
                        "selected draw did not preserve level and arguments"),
        "invalid-level": ("if (level >= group.levelCount()) return std::nullopt;",
                          "if (level >= group.levelCount()) return 0;",
                          "empty level was admitted"),
    }
    output = ROOT / "build-slice-checks/mesh-lod-submission"
    output.mkdir(parents=True, exist_ok=True)
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined"]
    compiler = shlex.split(args.compiler)
    with tempfile.TemporaryDirectory(prefix="submission-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)

        def execute(name, content, expected=None):
            (work / "mesh_lod_submission_methods.inc").write_text(content + "\n")
            binary = work / name
            run(compiler + flags + ["-I" + str(work), str(FIXTURE), "-o", str(binary)],
                "compile " + name)
            run([str(binary)], name, expected)

        execute("production", methods)
        for control in dict.fromkeys(args.control):
            old, replacement, expected = controls[control]
            if methods.count(old) != 1:
                raise AssertionError("mutation boundary changed: " + control)
            execute(control, methods.replace(old, replacement, 1), expected)


if __name__ == "__main__":
    main()

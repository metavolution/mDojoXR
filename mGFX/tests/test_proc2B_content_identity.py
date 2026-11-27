"""Exercise the public CPU identity contract and optional focused controls."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
PROC = ROOT / "mGFX/procedural2B"
SOURCE = PROC / "src/ContentIdentity.cpp"
HEADER = PROC / "include/mgfx/procedural2B/core/ContentIdentity.h"
FIXTURE = PROC / "tests/test_proc2B_content_identity.cpp"
FLAG = "    e.flag(o.preserveIndividualReplay);\n"


def run(command, label, environment, expected=()):
    result = subprocess.run(command, cwd=ROOT, env=environment, capture_output=True,
                            text=True, timeout=90)
    output = result.stdout + result.stderr
    if expected:
        if result.returncode == 0 or any(message not in output for message in expected):
            raise AssertionError(f"{label} missed the expected failure ({result.returncode}):\n{output}")
        print(f"{label}: expected replay-flag failures observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    return result.stdout.strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", action="store_true", help="run schema and flag controls")
    args = parser.parse_args()
    glm = Path(os.environ.get("MGFX_TEST_GLM_INCLUDE", ROOT / "build/mgfx-core-system/_deps/glm-src"))
    glm = glm.resolve()
    glm.relative_to(ROOT)
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("project-local GLM unavailable; set MGFX_TEST_GLM_INCLUDE")

    compiler = shlex.split(args.compiler)
    flags = ["-std=c++23", "-O0", "-g0", "-pipe", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(PROC / "include"), "-I" + str(ROOT / "mGFX/include"),
             "-isystem", str(glm)]
    with tempfile.TemporaryDirectory(prefix=".content-identity-", dir=ROOT) as temporary:
        work = Path(temporary)
        binary = work / "identity-contract"
        environment = dict(os.environ, TMPDIR=str(work))

        def compile_fixture(source, extra=()):
            run(compiler + list(extra) + flags + [str(FIXTURE), str(source), "-o", str(binary)],
                "compile and link identity fixture", environment)

        compile_fixture(SOURCE)
        print(run([str(binary)], "production", environment), flush=True)
        if not args.control:
            return
        schema4 = run([str(binary), "--digest-only"], "schema 4 digest", environment)

        original = SOURCE.read_text()
        if original.count(FLAG) != 1:
            raise AssertionError("replay-flag mutation boundary changed")
        mutated = work / "ContentIdentity.cpp"
        mutated.write_text(original.replace(FLAG, "", 1))
        compile_fixture(mutated)
        run([str(binary)], "flag omission control", environment,
            ("legacy replay flag must change digest", "rich replay flag must change digest"))

        overlay = work / "include/mgfx/procedural2B/core/ContentIdentity.h"
        overlay.parent.mkdir(parents=True)
        header = HEADER.read_text()
        old = "kContentIdentitySchema = 4;"
        if header.count(old) != 1:
            raise AssertionError("schema mutation boundary changed")
        overlay.write_text(header.replace(old, "kContentIdentitySchema = 3;", 1))
        # Hold the complete encoder fixed so only the schema number differs.
        compile_fixture(SOURCE, ["-I" + str(work / "include"), "-DEXPECTED_SCHEMA=3"])
        schema3 = run([str(binary), "--digest-only"], "schema 3 digest", environment)
        if len(schema3) != 64 or schema3 == schema4:
            raise AssertionError("schema 3 and schema 4 digest controls must differ")
        print("schema 3 versus schema 4: different same-toolchain digests", flush=True)


if __name__ == "__main__":
    main()

"""Run actual baker request/completion methods with controlled native endpoints."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/nature/ProceduralMaterialBake.cpp"
SIGNATURES = (
    "void check(VkResult result, const char* operation)",
    "std::uint64_t MaterialBaker::request(",
    "std::uint64_t MaterialBaker::requestIfChanged(",
    "std::optional<MaterialBaker::Generation> MaterialBaker::poll(SubmissionPolicy policy)",
    "void MaterialBaker::drain()",
    "MaterialBaker::Status MaterialBaker::status() const noexcept",
)


def method(text, signature):
    start = text.index(signature)
    opening = text.index("{", start)
    depth = 0
    for index in range(opening, len(text)):
        if text[index] == "{":
            depth += 1
        elif text[index] == "}":
            depth -= 1
            if not depth:
                return text[start:index + 1]
    raise AssertionError("unbalanced production method: " + signature)


def run(command, label, environment, expected=None):
    result = subprocess.run(command, cwd=ROOT, env=environment,
                            capture_output=True, text=True, timeout=60)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode == 0 or expected not in output:
            raise AssertionError(f"{label} missed the intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--controls", action="store_true")
    parser.add_argument("--control", action="append", choices=["defer-submission"], default=[])
    parser.add_argument("--syntax", action="store_true",
                        help="also syntax-check the real baker and demo translation units")
    args = parser.parse_args()
    compiler = shlex.split(args.compiler)
    glm_paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not glm_paths:
        glm_paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((path / "glm/glm.hpp").is_file() for path in glm_paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize-recover=undefined"]
    for path in glm_paths:
        flags += ["-isystem", str(path)]
    output = ROOT / "build-slice-checks/material-baker-requests"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="requests-", dir=output) as temporary:
        work = Path(temporary)
        environment = dict(os.environ, TMPDIR=str(work))
        local = ["-I" + str(work), "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
                 "-I" + str(ROOT / "mGFX/include")]
        recipe = work / "recipe.o"
        run(compiler + flags + local + ["-c", str(ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"),
                                       "-o", str(recipe)], "compile recipe", environment)
        text = SOURCE.read_text()
        methods = "\n\n".join(method(text, signature) for signature in SIGNATURES)

        def execute(name, body, expected=None):
            (work / "material_baker_requests.inc").write_text(
                "namespace mgfx::nature {\n" + body + "\n}\n")
            binary = work / (name + "-contract")
            run(compiler + flags + local +
                [str(ROOT / "mGFX/tests/test_material_baker_requests.cpp"), str(recipe),
                 "-o", str(binary)], "compile " + name, environment)
            run([str(binary)], name, environment, expected)

        execute("production", methods)
        if "defer-submission" in args.control:
            guard = "policy == SubmissionPolicy::Allow && !m->inFlight && m->pending"
            if methods.count(guard) != 1:
                raise AssertionError("submission policy control boundary changed")
            execute("defer-submission", methods.replace(
                guard, "(static_cast<void>(policy), !m->inFlight) && m->pending", 1),
                "defer submitted pending request")
        if args.controls:
            fast = "if (m->lastRequestedRecipe && *m->lastRequestedRecipe == recipe)"
            if methods.count(fast) != 1:
                raise AssertionError("deduplication control boundary changed")
            execute("missing-deduplication", methods.replace(fast, "if (false)", 1),
                    "identical pending recipe created work")
            guard = ('    if (m->status.requestedRevision == std::numeric_limits<std::uint64_t>::max())\n'
                     '        throw std::overflow_error("material bake revision exhausted");\n')
            if methods.count(guard) != 1:
                raise AssertionError("revision control boundary changed")
            execute("missing-revision-guard", methods.replace(guard, "", 1),
                    "revision exhaustion was admitted")
            retain = "            m->ready = std::move(completed);\n"
            if methods.count(retain) != 1:
                raise AssertionError("completion control boundary changed")
            execute("lost-completion", methods.replace(retain, "", 1),
                    "failed next submit did not retain completion and desire")
        if args.syntax:
            # Real headers and complete changed TUs, without linking the renderer
            # or invoking its build system. No native endpoint is executed.
            for source in (SOURCE, ROOT / "mGFX/demo/nature_material/main.cpp"):
                run(compiler + flags + ["-I" + str(ROOT / "mGFX/include"),
                                       "-fsyntax-only", str(source)],
                    "syntax " + str(source.relative_to(ROOT)), environment)
            print("baker and nature material demo syntax checks passed", flush=True)


if __name__ == "__main__":
    main()

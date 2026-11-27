"""Qualify actual material baker pool ownership with native-free image objects."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "mGFX/src/nature/ProceduralMaterialBake.cpp"
FIXTURE = ROOT / "mGFX/tests/test_material_baker_pool.cpp"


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
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=180)
    output = result.stdout + result.stderr
    if expected is not None:
        if result.returncode != 1 or result.stdout != "" or result.stderr != expected + "\n":
            raise AssertionError(f"{label} did not detect intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=["missing-child-guard", "sampler-mismatch", "missing-reinsert", "missing-reserve",
                                 "replace-represented", "refuse-absent", "ignore-blocked"],
                        action="append", default=[])
    args = parser.parse_args()
    paths = [Path(p) for p in os.environ.get("MGFX_TEST_GLM_INCLUDE", "").split(";") if p]
    if not paths:
        paths = [ROOT / "build/mgfx-core-system/_deps/glm-src"]
    if not any((p / "glm/glm.hpp").is_file() for p in paths):
        raise SystemExit("GLM headers unavailable; set MGFX_TEST_GLM_INCLUDE")
    flags = ["-std=c++23", "-O0", "-g0", "-UNDEBUG", "-DGLM_ENABLE_EXPERIMENTAL",
             "-Wall", "-Wextra", "-Werror", "-Wno-missing-field-initializers",
             "-fsanitize=undefined", "-fno-sanitize=vptr", "-fno-sanitize-recover=undefined",
             "-ffunction-sections", "-fdata-sections", "-pthread",
             "-I" + str(ROOT / "mGFX/tests/buffer_fixture"),
             "-I" + str(ROOT / "mGFX/include"), "-I" + str(ROOT / "mGFX/src/nature")]
    for path in paths:
        flags += ["-isystem", str(path)]
    compiler = shlex.split(args.compiler)
    output = ROOT / "build-slice-checks/material-baker-pool"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="pool-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        flags += ["-I" + str(work)]
        source = SOURCE.read_text()
        factory = "\n\n".join(block(source, sig) for sig in
                              ("void check(VkResult result, const char* operation)", "bool isFoliage(", "std::shared_ptr<SurfaceMaterialImages> createBakeImages("))
        methods = "\n\n".join(block(source, sig) for sig in
                              ("static bool isExclusiveTriplet(",
                               "std::shared_ptr<SurfaceMaterialImages> acquireBakeImages(",
                               "void submit(const Desire& desire)"))
        public = "\n\n".join(block(source, sig) for sig in
                             ("std::uint64_t MaterialBaker::request(",
                              "std::optional<MaterialBaker::Generation> MaterialBaker::poll(",
                              "MaterialBaker::Status MaterialBaker::status() const noexcept",
                              "void MaterialBaker::recycle(",
                              "std::array<mgfx::MaterialImageBinding,3> materialBindings("))
        (work / "material_pool_factory.inc").write_text(factory)
        constructor = block(source, "MaterialBaker::MaterialBaker(vk::Context& context, const Config& config)")
        reserves = [line.strip() for line in constructor.splitlines()
                    if line.strip().startswith("m->retiredPool.reserve(")]
        if len(reserves) != 1:
            raise AssertionError("production cold reserve boundary changed")
        cold_reserve = reserves[0]

        def execute(name, pool_methods, argument=None, expected=None, reserve=cold_reserve, public_methods=public):
            (work / "material_pool_methods.inc").write_text(pool_methods)
            (work / "material_pool_public.inc").write_text(public_methods)
            (work / "material_pool_reserve.inc").write_text(reserve + "\n")
            binary = work / name
            run(compiler + flags + [str(FIXTURE), str(ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"), "-Wl,--gc-sections", "-o", str(binary)],
                "compile " + name)
            run([str(binary)] + ([argument] if argument else []), name, expected)

        execute("production", methods)
        if "missing-reinsert" in args.control:
            statement = "retiredPool.push_back(PooledTriplet{std::move(images), isFoliage(desire.recipe)});"
            if methods.count(statement) != 1:
                raise AssertionError("production rollback boundary changed")
            execute("missing-reinsert", methods.replace(statement, "(void)images;", 1),
                    "rollback", "rejected pooled candidate was not retained")
        if "missing-reserve" in args.control:
            execute("missing-reserve", methods, "capacity", "cold reservation missing configured capacity", reserve="")
        if "missing-child-guard" in args.control:
            old = ("t->albedo.use_count() == 1 && t->normalMean.use_count() == 1 && "
                   "t->mrao.use_count() == 1")
            if methods.count(old) != 1:
                raise AssertionError("child owner control boundary changed")
            execute("missing-child-guard", methods.replace(old, "true", 1), "child",
                    "pooled image reused while material binding retained child")
        if "sampler-mismatch" in args.control:
            old = "retiredPool[i].clampToEdge == clamp"
            if methods.count(old) != 1:
                raise AssertionError("sampler compatibility control boundary changed")
            execute("sampler-mismatch", methods.replace(old, "(static_cast<void>(clamp), true)", 1),
                    "sampler", "foliage request reused repeat images")

        if "replace-represented" in args.control:
            old = "if (sameClass != m->retiredPool.end()) return;"
            if public.count(old) != 1:
                raise AssertionError("represented class return boundary changed")
            execute("replace-represented", methods, "represented",
                    "represented class replaced ready pool entry",
                    public_methods=public.replace(old, "(void)sameClass;", 1))
        if "refuse-absent" in args.control:
            old = "m->retiredPool.erase(m->retiredPool.begin());"
            if public.count(old) != 1:
                raise AssertionError("absent class replacement boundary changed")
            execute("refuse-absent", methods, "absent",
                    "absent class did not replace oldest pool entry",
                    public_methods=public.replace(old, "return;", 1))
        if "ignore-blocked" in args.control:
            old = "return !Impl::isExclusiveTriplet(p.images);"
            if public.count(old) != 1:
                raise AssertionError("blocked victim search boundary changed")
            execute("ignore-blocked", methods, "blocked-newer",
                    "blocked newer entry was not preferred eviction victim",
                    public_methods=public.replace(old, "(void)p; return false;", 1))


if __name__ == "__main__":
    main()

"""Compile and exercise the real TextPass owner with device-free resource sinks."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[2]


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise RuntimeError(f"mutation anchor must occur once: {old!r}")
    return source.replace(old, new, 1)


def main():
    start = time.monotonic()
    glm = ROOT / "build/mgfx-core-system/_deps/glm-src"
    if not (glm / "glm/glm.hpp").is_file():
        raise SystemExit("fixture requires the repository build's GLM headers")
    with tempfile.TemporaryDirectory(prefix="text-owner-", dir=ROOT / "mGFX/tests") as directory:
        scratch = Path(directory)
        env = dict(os.environ, TMPDIR=str(scratch))
        overlay = scratch / "include/mgfx/vk"
        overlay.mkdir(parents=True)
        context = (ROOT / "mGFX/tests/buffer_fixture/mgfx/vk/Context.h").read_text()
        context = replace_once(context, "    VkDevice logical() const", "    VkResult waitIdleChecked() const { return VK_SUCCESS; }\n    VkDevice logical() const")
        (overlay / "Context.h").write_text(context)
        flags = ["-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
                 "-Wno-missing-field-initializers", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
                 "-ffunction-sections", "-fdata-sections", "-I", str(scratch / "include"),
                 "-I", str(ROOT / "mGFX/include"), "-I", str(ROOT / "mGFX/src"), "-isystem", str(glm)]
        cxx = shlex.split(os.environ.get("CXX", "c++"))
        source = (ROOT / "mGFX/src/TextPass.cpp").read_text()
        local = scratch / "TextPass.cpp"
        shutil.copy2(ROOT / "mGFX/src/TextPass.h", scratch / "TextPass.h")
        fixture, owner, binary = scratch / "fixture.o", scratch / "owner.o", scratch / "test"

        def compile_object(src, out):
            subprocess.run(cxx + flags + ["-c", str(src), "-o", str(out)], cwd=ROOT, env=env, timeout=90, check=True)

        def run_owner(src, varied=False):
            local.write_text(src)
            compile_object(local, owner)
            subprocess.run(cxx + flags + [str(fixture), str(owner), "-Wl,--gc-sections", "-lvulkan", "-o", str(binary)],
                           cwd=ROOT, env=env, timeout=90, check=True)
            return subprocess.run([str(binary)] + (["varied"] if varied else []), cwd=ROOT, env=env, timeout=20, capture_output=True, text=True)

        compile_object(ROOT / "mGFX/tests/test_text_owner_lifecycle.cpp", fixture)
        result = run_owner(source)
        if result.returncode:
            raise RuntimeError(f"baseline failed: {result.stdout}\n{result.stderr}")
        print(result.stdout.strip(), flush=True)
        # Vary the paths reaching the native constructor, including a different
        # staged-format recipe, so hard-coded or rebuilt reports cannot pass.
        varied = replace_once(source, '    pci.vertexShaderPath   = "shaders/text.vert.spv";',
            '    pci.vertexShaderPath = colorFormat == VK_FORMAT_B8G8R8A8_UNORM ? '
            '"shaders/candidate.vert.spv" : "shaders/alternate.vert.spv";')
        varied = replace_once(varied, '    pci.fragmentShaderPath = "shaders/text.frag.spv";',
                              '    pci.fragmentShaderPath = "shaders/alternate.frag.spv";')
        result = run_owner(varied, varied=True)
        if result.returncode:
            raise RuntimeError(f"varied native create-info failed: {result.stdout}\n{result.stderr}")
        print("varied native create-info and staged format: passed", flush=True)
        font_block = ('    if (m_cfg.fontPath) {\n'
                      '        setFontFromFile(m_cfg.fontPath, m_cfg.fontPixelHeight, m_cfg.fontAtlasSize);\n'
                      '    }\n'
                      '    m_shaderArtifacts = std::move(artifacts);')
        mutations = [
            ("omitted descriptor release", replace_once(source, "    m_textSets.clear();", "    // Mutant: omit release."), "descriptor release before resource teardown"),
            ("duplicate descriptor release", replace_once(source, "    m_textSets.clear();", "    for (const auto& set : m_textSets) if (set) m_descAlloc->free(set.get());\n    m_textSets.clear();"), "descriptor duplicate or unrelated release"),
            ("bypassed prepare guard", replace_once(source, "    if (m_preparationAttempted) {", "    if (false && m_preparationAttempted) {"), "duplicate prepare refuses before native work"),
            ("premature artifact publication", replace_once(source, font_block,
                '    m_shaderArtifacts = std::move(artifacts);\n'
                '    if (m_cfg.fontPath) {\n'
                '        setFontFromFile(m_cfg.fontPath, m_cfg.fontPixelHeight, m_cfg.fontAtlasSize);\n'
                '    }'), "artifacts remain uncommitted"),
            ("hard-coded artifact paths", replace_once(varied,
                '        artifacts->paths = {pci.vertexShaderPath, pci.fragmentShaderPath};',
                '        artifacts->paths = {"shaders/text.vert.spv", "shaders/text.frag.spv"};'),
                "report paths match successful pipeline create-info"),
            ("frame-count artifact slots", replace_once(source, '        artifacts->pipelineCount = 1;',
                '        artifacts->pipelineCount = m_cfg.framesInFlight;'), "one committed native pipeline slot"),
        ]
        for name, mutant, diagnostic in mutations:
            result = run_owner(mutant, varied=(name == "hard-coded artifact paths"))
            if result.returncode == 0 or diagnostic not in result.stderr:
                raise RuntimeError(f"{name}: expected runtime failure {diagnostic!r}; exit={result.returncode}, stdout={result.stdout!r}, stderr={result.stderr!r}")
            print(f"{name}: expected runtime failure: {result.stderr.strip()}", flush=True)
    print(f"isolated runner duration: {time.monotonic() - start:.2f}s", flush=True)


if __name__ == "__main__":
    main()

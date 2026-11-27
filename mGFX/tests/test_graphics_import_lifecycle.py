"""Run the production graphics import ledger with controlled host sinks under UBSan."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def once(text, token):
    if text.count(token) != 1:
        raise AssertionError(f"expected one source occurrence: {token}")
    return text.index(token)


def source_linkage():
    engine = (ROOT / "mGFX/src/Engine.cpp").read_text()
    panel = (ROOT / "mGFX/src/DigitalPanel.cpp").read_text()
    frame = block(engine, "vk::FrameOutcome Engine::runFrameFamily(")
    callback = once(frame, "m_loop->enqueueSubmitCommit(")
    settlement = once(frame, "m_graphicsImports->settle(")
    acquire = once(frame, "m_graphicsImports->registerAcquirePass(*m_renderGraph);")
    global_pass = once(frame, "m_orchestrator->recordGlobalPasses(")
    deferred = once(frame, "for (auto& declaration : m_deferredGraphPasses)")
    views = once(frame, "m_orchestrator->recordShadowPasses(")
    assert callback < settlement < acquire < global_pass < deferred < views
    assert "accepted ? m_loop->lastSubmittedSerial() : 0U,\n                        m_loop->queueSubmissionAttempted()" in frame
    creation = block(engine, "std::shared_ptr<DigitalPanel> Engine::createDigitalPanel(")
    construct = once(creation, "new DigitalPanel(")
    route = once(creation, "enqueueGraphicsImports(imports, {})")
    expose = once(creation, "*available=panel;")
    assert construct < route < expose
    assert "queueFamilies().transfer != m_ctx->device().queueFamilies().graphics" in creation
    assert ".owner = panel->m_atlas" in creation
    assert "panel->m_atlas->mipLevels(), 0, 1" in creation
    assert panel.count("uploader.uploadImageRegions(*m_atlas") == 1
    assert panel.count("uploader.flushAndWait()") == 1
    assert "enqueueGraphicsImports" not in panel
    print("source linkage: Engine ordering and panel route checked", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/graphics-import-lifecycle")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--vulkan-include", default="")
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    source_linkage()
    imports = (ROOT / "mGFX/include/mgfx/GraphicsImport.h").read_text()
    queue = (ROOT / "mGFX/src/GraphicsImportQueue.h").read_text()
    fragments = [block(imports, "struct " + name + " {") + ";"
                 for name in ("GraphicsImageImport", "GraphicsBufferImport")]
    fragments.append(block(queue, "class GraphicsImportQueue {") + ";")
    (output / "graphics_imports.inc").write_text("\n".join(fragments) + "\n")
    command = shlex.split(args.compiler) + [
        "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
        "-Wno-missing-field-initializers", "-fsanitize=undefined",
        "-fno-sanitize-recover=undefined", "-I" + str(output)]
    command += [part for path in args.vulkan_include.split(";") if path for part in ("-isystem", path)]
    command += [str(ROOT / "mGFX/tests/test_graphics_import_lifecycle.cpp"), "-o", str(output / "contract")]
    built = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)),
                           capture_output=True, text=True, timeout=30)
    if built.returncode:
        if "vulkan/vulkan_core.h: No such file or directory" in built.stderr:
            raise SystemExit("Vulkan headers unavailable; host check stopped without installing dependencies")
        raise AssertionError("host compile failed:\n" + built.stdout + built.stderr)
    result = subprocess.run([str(output / "contract")], cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)),
                            capture_output=True, text=True, timeout=5)
    if result.returncode:
        raise AssertionError("host check failed:\n" + result.stdout + result.stderr)
    print(result.stdout.strip())


if __name__ == "__main__":
    main()

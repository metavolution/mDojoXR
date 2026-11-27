"""Exercise actual Engine cleanup/import methods at the current frame boundary."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def production_fragments():
    source = (ROOT / "mGFX/src/Engine.cpp").read_text()
    header = (ROOT / "mGFX/include/mgfx/Engine.h").read_text()
    records = "\n".join(block(header, "    struct " + name + " {") + ";"
                        for name in ("FrameImageLeases", "FramePayloadLeases"))
    collectors = "\n".join(block(source, prefix + " Engine::" + name + "(")
        for prefix, name in (("void", "collectCompletedFrameLeases"),
                             ("void", "collectCompletedFrameResources"),
                             ("void", "collectRetiredSceneResources"), ("void", "waitIdle"),
                             ("bool", "enqueueGraphicsImports")))
    frame = block(source, "vk::FrameOutcome Engine::runFrameFamily(")
    slot_wait = "// This slot's fence wait may have advanced completion since preflight."
    collect = "collectCompletedFrameResources(m_loop->completedSubmissionSerial());"
    begin = "m_materialLibrary->beginFrame(fc.frameIndex, m_loop->completedSubmissionSerial());"
    if any(frame.count(part) != 1 for part in (slot_wait, collect, begin)) or not (
            frame.index(slot_wait) < frame.index(collect) < frame.index(begin)):
        raise AssertionError("post-fence frame cleanup boundary changed")
    imports = (ROOT / "mGFX/include/mgfx/GraphicsImport.h").read_text()
    ledger = (ROOT / "mGFX/src/GraphicsImportQueue.h").read_text()
    return {"lease_records.inc": records, "completed_collectors.inc": collectors,
            "image_context.inc": block((ROOT / "mGFX/include/mgfx/vk/Image.h").read_text(),
                                        "    [[nodiscard]] bool belongsTo("),
            "buffer_context.inc": block((ROOT / "mGFX/include/mgfx/vk/Buffer.h").read_text(),
                                         "    [[nodiscard]] bool belongsTo("),
            "graphics_imports.inc": "\n".join(block(imports, "struct " + name + " {") + ";"
                for name in ("GraphicsImageImport", "GraphicsBufferImport")) + "\n" +
                block(ledger, "class GraphicsImportQueue {") + ";"}


def replace_once(fragments, filename, old, new):
    changed = dict(fragments)
    if changed[filename].count(old) != 1:
        raise AssertionError("defect boundary changed: " + old)
    changed[filename] = changed[filename].replace(old, new, 1)
    return changed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path,
                        default=ROOT / "build-slice-checks/completed-frame-resources")
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--vulkan-include", default="")
    parser.add_argument("--negative-controls", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    production = production_fragments()

    def write(fragments):
        for filename, text in fragments.items():
            (output / filename).write_text(text + "\n")

    def run(name, fragments, expected=None):
        write(fragments)
        binary = output / ("control" if expected else "contract")
        built = subprocess.run(shlex.split(args.compiler) + [
            "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
            # The unchanged ledger uses conventional sType-first Vulkan aggregates.
            "-Wno-missing-field-initializers",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
            "-I" + str(ROOT / "mGFX/include"), "-I" + str(output)] +
            [part for path in args.vulkan_include.split(";") if path
             for part in ("-isystem", path)] + [
            str(ROOT / "mGFX/tests/test_completed_frame_resources.cpp"), "-o", str(binary)],
            cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)),
            capture_output=True, text=True, timeout=30)
        if built.returncode:
            raise AssertionError(name + " compile failed:\n" + built.stdout + built.stderr)
        result = subprocess.run([str(binary)], cwd=ROOT, capture_output=True, text=True, timeout=5)
        if expected:
            if result.returncode == 0 or "FAIL: " + expected not in result.stderr:
                raise AssertionError(name + " missed intended defect:\n" + result.stdout + result.stderr)
            print(name + ": targeted defect rejected", flush=True)
        elif result.returncode:
            raise AssertionError(result.stdout + result.stderr)
        else:
            print(result.stdout.strip(), flush=True)

    try:
        run("production", production)
        if args.negative_controls:
            controls = [
                ("unsafe-import-admission", "completed_collectors.inc",
                 "if (completion != Completion::Complete && completion != Completion::Pending) return false;",
                 "(void)completion; (void)sizeof(Completion);",
                 "unsafe admission collected prior owner"),
                ("foreign-image-context", "completed_collectors.inc",
                 "image.owner && !image.owner->belongsTo(*m_ctx)", "image.owner && false",
                 "foreign image admitted"),
                ("foreign-buffer-context", "completed_collectors.inc",
                 "buffer.owner && !buffer.owner->belongsTo(*m_ctx)", "buffer.owner && false",
                 "foreign buffer admitted"),
                ("collection-before-context-admission", "completed_collectors.inc",
                 "    for (const auto& image : images) {",
                 "    m_graphicsImports->collectCompleted(m_loop->completedSubmissionSerial());\n"
                 "    for (const auto& image : images) {", "foreign rejection collected existing owners"),
                ("missing-literal-cleanup", "completed_collectors.inc",
                 "    m_retiredMeshLiteralFamilies.collectCompleted(completedSubmission);", "",
                 "completed literal or scene owner retained"),
                ("stale-idle-watermark", "completed_collectors.inc",
                 "const auto completed = m_loop->lastSubmittedSerial();",
                 "const auto completed = m_loop->completedSubmissionSerial();",
                 "checked idle used stale completion evidence"),
                ("failed-idle-admitted", "completed_collectors.inc",
                 "if (m_loop->waitIdleChecked() != VK_SUCCESS)", "if (false)",
                 "failed/active idle released unproven owners"),
                ("pending-import-reclaimed", "graphics_imports.inc",
                 "e.state == State::Submitted && e.serial <= completedSerial",
                 "e.serial <= completedSerial", "pending import reclaimed"),
                ("material-before-owner-release", "completed_collectors.inc",
                 "    collectCompletedFrameLeases(completedSubmission);",
                 "    collectRetiredSceneResources(completedSubmission);\n"
                 "    collectCompletedFrameLeases(completedSubmission);", "dependency order changed"),
                ("missing-trailing-material-cleanup", "completed_collectors.inc",
                 "    m_retiredScenes.collectCompleted(completedSubmission);\n"
                 "    if (m_materialLibrary) m_materialLibrary->collectCompleted(completedSubmission);",
                 "    m_retiredScenes.collectCompleted(completedSubmission);",
                 "dependency order changed"),
            ]
            for name, filename, old, new, expected in controls:
                run(name, replace_once(production, filename, old, new), expected)
    finally:
        write(production)


if __name__ == "__main__":
    main()

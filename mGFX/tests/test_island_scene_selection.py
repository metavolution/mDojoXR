"""Exercise actual scene selection recording and settlement with controlled native effects."""
from pathlib import Path
import argparse
import os
import shlex

from test_island_water_switch_admission import block, run

ROOT = Path(__file__).resolve().parents[2]
SCENE = ROOT / "3dEpiSculpTMorph/island01"


def extract():
    scene = (SCENE / "IslandSceneStage.cpp").read_text()
    header = (SCENE / "IslandSceneStage.h").read_text()
    drawable_source = (ROOT / "mGFX/src/Drawable.cpp").read_text()
    draw = block(scene, "bool IslandSceneStage::drawImpl(")
    ticket = block(header, "    struct SelectionSubmission {") + ";\n"
    def unique_scoped(prefix, marker, sentinel):
        if draw.count(prefix) != 1:
            raise AssertionError("scene branch boundary is not unique: " + prefix)
        # Mark the outer brace, not the nested callback or the following else.
        tagged = draw.replace(prefix, prefix.replace(marker, sentinel, 1), 1)
        return block(tagged, sentinel).replace(sentinel, marker, 1)
    registration = unique_scoped(
        "            if (ready) {\n                candidateSubmission=std::make_shared<SelectionSubmission>();",
        "            if (ready) {", "            if (ready) /*registration*/ {")
    install = unique_scoped(
        "        if (ready) {\n            pendingSelection_=std::move(candidate); pendingSelectionSubmission_=candidateSubmission;",
        "        if (ready) {", "        if (ready) /*installation*/ {")
    append = block(draw, "    const auto append=[&](const Prepared& chosen) {") + ";\n"
    fallback = block(draw, "    if (!append(prepared)) {")
    eligibility = "    if (pendingSelectionSubmission_) pendingSelectionSubmission_->eligible=true;"
    if draw.count(eligibility) != 1:
        raise AssertionError("eligibility boundary changed")
    pending = block(draw, "    if (pendingSelectionSubmission_) {")
    order = [pending, registration, install, append, fallback, eligibility]
    positions = [draw.index(fragment.removesuffix(";\n")) for fragment in order]
    if positions != sorted(positions) or len(set(positions)) != len(positions):
        raise AssertionError("scene ticket lifecycle order changed")
    drawable = "\n".join(block(drawable_source, marker).replace("Drawable::", "Draw::", 1)
        for marker in ("bool Drawable::tryAtomicOwnedDraws(", "bool Drawable::tryOwnedAlternatives(",
                       "DrawSelection Drawable::drawSelection("))
    return {"ticket": ticket, "registration": registration, "install": install, "append": append, "fallback": fallback,
            "eligibility": eligibility, "pending": pending, "drawable": drawable}


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError("mutation boundary changed: " + old)
    return source.replace(old, new, 1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / "build-slice-checks/scene-selection-contract")
    parser.add_argument("--negative-controls", action="store_true")
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    production = extract()
    compiler = shlex.split(os.environ.get("CXX", "c++"))

    def variant(name, fragments, expected=None):
        for key, source in fragments.items():
            (output / ("scene_" + key + ".inc")).write_text(source)
        binary = output / ("negative-control" if expected else "contract")
        run(compiler + ["-std=c++20", "-O0", "-DNDEBUG", "-Wall", "-Wextra",
             f"-I{ROOT / 'mGFX/include'}", f"-I{output}",
             str(ROOT / "mGFX/tests/test_island_scene_selection.cpp"), "-o", str(binary)])
        result = run([str(binary)], expected_success=expected is None)
        if expected and expected not in result.stderr:
            raise AssertionError(name + " failed outside expected assertion: " + result.stderr)
        print(name + ": " + ("expected rejection" if expected else result.stdout.strip()), flush=True)

    variant("scene-selection", production)
    if args.negative_controls:
        mutations = [
            ("missing-selection-guard", "registration", "accepted && ticket->eligible && ticket->recordingSelection.selected()",
             "accepted && ticket->eligible", "outer rollback promoted discarded selection"),
            ("missing-submission-guard", "registration", "accepted && ticket->eligible && ticket->recordingSelection.selected()",
             "ticket->eligible && ticket->recordingSelection.selected()", "failed submission promoted candidate"),
            ("missing-eligibility-guard", "registration", "accepted && ticket->eligible && ticket->recordingSelection.selected()",
             "accepted && ticket->recordingSelection.selected()", "failed append promoted candidate"),
            ("missing-recording-capture", "append", "pendingSelectionSubmission_->recordingSelection=drawable.drawSelection();",
             "(void)drawable;", "outer rollback promoted discarded selection"),
            ("missing-eligible-mark", "eligibility", "if (pendingSelectionSubmission_) pendingSelectionSubmission_->eligible=true;",
             "(void)drawable;", "successful submission rejected candidate"),
            ("missing-ticket-install", "install", "pendingSelection_=std::move(candidate); pendingSelectionSubmission_=candidateSubmission;",
             "(void)candidate;", "unresolved ticket allowed reuse"),
            ("missing-alternative-invalidation", "drawable", "fallbackSelection.reject();\n        m_dq->eraseItems",
             "/* defect: fallback remains selected */\n        m_dq->eraseItems", "replaced scene selection promoted"),
        ]
        for name, key, old, new, expected in mutations:
            fragments = production.copy()
            fragments[key] = replace_once(fragments[key], old, new)
            variant(name, fragments, expected)
        # Leave project-local generated includes corresponding to production.
        for key, source in production.items():
            (output / ("scene_" + key + ".inc")).write_text(source)


if __name__ == "__main__":
    main()

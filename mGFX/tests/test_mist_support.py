"""Compile and run the focused mist support/deposition CPU fixture."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def block(text, marker):
    start = text.index(marker)
    left = text.index("{", start)
    depth = 1
    cursor = left + 1
    while depth:
        depth += (text[cursor] == "{") - (text[cursor] == "}")
        cursor += 1
    return text[start:cursor]


def production_bridge_fragments():
    bridge = (ROOT / "3dEpiSculpTMorph/ExperimentMistVolumeRenderBridge.cpp").read_text()
    resources = (ROOT / "3dEpiSculpTMorph/ExperimentVolumeFrameResources.h").read_text()
    key = block(resources, "struct ExperimentVolumePublicationKey {") + ";"
    key += "\n" + block(resources, "inline ExperimentVolumePublicationKey volumePublicationKey(")
    methods = ["bool ExperimentMistVolumeRenderBridge::setOptics(",
               "bool ExperimentMistVolumeRenderBridge::matchesImagePublication(",
               "bool ExperimentMistVolumeRenderBridge::bind(",
               "void ExperimentMistVolumeRenderBridge::clear(",
               "bool ExperimentMistVolumeRenderBridge::valid("]
    return key, "\n".join(block(bridge, method) for method in methods)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "c++"))
    args = parser.parse_args()
    work = ROOT / ".work"
    work.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="mist-support-", dir=work) as tmp:
        key, methods = production_bridge_fragments()
        (Path(tmp) / "mist_publication_key.inc").write_text(key)
        (Path(tmp) / "mist_publication_production.inc").write_text(methods)
        source = ROOT / "3dEpiSculpTMorph"
        executable = Path(tmp) / "fixture"
        command = [args.cxx, "-std=c++20", "-I", str(source), "-I", tmp,
                   str(ROOT / "mGFX/tests/test_mist_support.cpp")]
        command += [str(source / name) for name in (
            "ExperimentMistDeposition.cpp",
            "ExperimentMistFieldAbi.cpp", "ExperimentParticleAbi.cpp",
            "ExperimentMistVolumeGpuAbi.cpp")]
        command += ["-o", str(executable)]
        subprocess.run(command, cwd=ROOT, check=True)
        subprocess.run([str(executable)], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()

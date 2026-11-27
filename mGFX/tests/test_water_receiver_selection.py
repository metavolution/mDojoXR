"""Test receiver facts after actual draw transaction and host refusal branches."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
from test_island_water_switch_admission import block

ROOT=Path(__file__).resolve().parents[2]


def extracted(source):
    drawable=(ROOT/"mGFX/src/Drawable.cpp").read_text()
    transaction=block(drawable,"bool Drawable::tryOwnedAlternatives(").replace(
        "Drawable::tryOwnedAlternatives","FixtureDrawable::tryOwnedAlternatives",1)
    family_anchor="const bool admitted=draw.tryOwnedAlternatives(recordAcceptedFallback,recordCandidate,selected);"
    family_end="} else familyDrawn=recordCandidate();"
    if source.count(family_anchor)!=1 or source.count(family_end)!=1:
        raise AssertionError("family transaction boundary changed")
    family_segment=source.split(family_anchor,1)[1].split(family_end,1)[0]
    family_cleanup=block(family_segment,"if(!admitted) {")
    single=block(source,"                if(switchPrepared[i] && pendingSwitch[i] && !firstFamily")
    single_cleanup=block(single,"else if(!admitted){").replace("else if(!admitted){","if(!admitted){",1)
    return transaction+r'''
bool Fixture::family(bool fallback,bool candidate) {
    bool selected=false;
    const auto recordAcceptedFallback=[&] {stageLake();return fallback;};
    const auto recordCandidate=[&] {queue.m_items.push_back(100);return candidate;};
    const bool admitted=draw.tryOwnedAlternatives(recordAcceptedFallback,recordCandidate,selected);
    familyDrawn=admitted && selected;
''' + family_cleanup + r'''
    return admitted;
}
bool Fixture::single(bool fallback,bool candidate,unsigned i) {
    switchDrawAttempted[i]=true;
    bool selected=false;
    const auto recordActive=[&] {stageLake();return fallback;};
    const auto recordCandidate=[&] {queue.m_items.push_back(100);return candidate;};
    const bool admitted=draw.tryOwnedAlternatives(recordActive,recordCandidate,selected);
''' + single_cleanup + r'''
    return admitted;
}
'''


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,default=ROOT/".work/water-receiver-selection")
    args=parser.parse_args()
    scratch=args.output.resolve();scratch.relative_to(ROOT);scratch.mkdir(parents=True,exist_ok=True)
    compiler=shlex.split(os.environ.get("CXX","c++"))
    source=(ROOT/"3dEpiSculpTMorph/island01/island01_demo.cpp").read_text()
    production=extracted(source)
    mutations=[("baseline",production,None)]
    for name,old,reason in (
        ("family-retained-lake","frameWaterPresentation={};frameLakeSurface=nullptr;","rejected family fallback retained receiver facts"),
        ("single-retained-lake","if(i==1)frameLakeSurface=nullptr;","rejected single fallback retained receiver facts")):
        if production.count(old)!=1:raise AssertionError(f"mutation boundary changed: {name}")
        replacement="frameWaterPresentation={};" if name.startswith("family") else "(void)i;"
        mutations.append((name,production.replace(old,replacement,1),reason))
    try:
        for name,body,reason in mutations:
            (scratch/"receiver_selection_branches.inc").write_text(body)
            binary=scratch/name
            subprocess.run(compiler+["-std=c++20","-O0","-Wall","-Wextra","-Werror","-I",str(scratch),
                "-I",str(ROOT/"mGFX/include"),
                str(ROOT/"mGFX/tests/test_water_receiver_selection.cpp"),"-o",str(binary)],check=True,timeout=30)
            result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
            if (reason is None and result.returncode!=0) or (reason and (result.returncode!=1 or reason not in result.stderr)):
                raise AssertionError(f"{name}: exit {result.returncode}: {result.stderr}")
            print(f"{name}: {'PASS' if reason is None else 'expected rejection'}",flush=True)
    finally:
        (scratch/"receiver_selection_branches.inc").write_text(production)

if __name__=="__main__":main()

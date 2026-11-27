"""Test the actual island-authored light through the real GPU light packer."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess

from test_island_water_switch_admission import block

ROOT=Path(__file__).resolve().parents[2]


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,default=ROOT / ".work/island-sun-direction")
    args=parser.parse_args()
    scratch=args.output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True,exist_ok=True)
    glm=os.environ.get("MGFX_TEST_GLM_INCLUDE") or str(ROOT / "build/mgfx-launcher/_deps/glm-src")
    if not (Path(glm) / "glm/glm.hpp").is_file():
        raise RuntimeError("set MGFX_TEST_GLM_INCLUDE to a GLM include directory")
    compiler=shlex.split(os.environ.get("CXX","c++"))
    source=(ROOT / "3dEpiSculpTMorph/island01/island01_demo.cpp").read_text()
    actual=block(source,"double parseIslandSunElevation(")+"\n"+block(source,"math::vec3 islandSunDirection(")+"\n"+block(source,"math::vec3 lighting(Engine& engine,")
    old="positionOrDirection=-glm::normalize"
    if actual.count(old)!=1:
        raise AssertionError("sun direction mutation boundary changed")
    for name,body,expected in (("actual",actual,0),
                               ("missing-negation",actual.replace(old,"positionOrDirection=glm::normalize",1),1)):
        (scratch / "lighting.inc").write_text(body)
        binary=scratch / name
        subprocess.run(compiler+["-std=c++20","-O0","-Wall","-Wextra","-Werror",
                       "-I",str(ROOT / "mGFX/include"),"-I",glm,"-I",str(scratch),
                       str(ROOT / "mGFX/tests/test_island_sun_direction.cpp"),
                       str(ROOT / "mGFX/src/pbr/Light.cpp"),"-o",str(binary)],check=True,timeout=30)
        result=subprocess.run([str(binary)],capture_output=True,text=True,timeout=10)
        if result.returncode!=expected or (expected and "island packed sunlight" not in result.stderr):
            raise AssertionError(f"{name} exited {result.returncode}: {result.stderr}")
        print(f"{name}: {'PASS' if expected==0 else 'expected rejection'}",flush=True)
    (scratch / "lighting.inc").write_text(actual)


if __name__=="__main__":
    main()

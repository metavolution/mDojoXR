"""Check the actual bake shader's versioned roughness moment functions.

This is a native-free value check, not a GPU bake or visual qualification.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT=Path(__file__).resolve().parents[2]


def function(source, signature):
    start=source.index(signature)
    opening=source.index("{",start)
    depth=1
    for end in range(opening+1,len(source)):
        depth+=(source[end]=="{")-(source[end]=="}")
        if not depth:return source[start:end+1]
    raise AssertionError("unclosed shader function: " + signature)


class NatureRoughnessMoments(unittest.TestCase):
    def test_actual_shader_legacy_and_proxy_moments(self):
        compiler=shutil.which("c++")
        if not compiler:self.skipTest("C++ compiler unavailable")
        shader=(ROOT/"mGFX/shaders/island_material.comp").read_text()
        functions="\n".join(function(shader,signature) for signature in
                            ("float roughnessMoment(","float roughnessFromMoment("))
        functions=functions.replace("0.0,1.0", "0.0f,1.0f")
        harness=r'''
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
using std::clamp;using std::sqrt;
struct {std::uint32_t generatorVersion;} pc;
// ACTUAL_FUNCTIONS
bool near(double a,double b){return std::abs(a-b)<1e-6;}
int main() {
  for(auto version:{3u,4u}) {
    pc.generatorVersion=version;
    for(float r:{0.0f,0.04f,0.2f,0.8f,1.0f})
      if(!near(roughnessFromMoment(roughnessMoment(r)),r))return 1;
    const double expected=version==3u ? std::sqrt((0.01+0.81)/2.0)
                                      : std::pow((0.0001+0.6561)/2.0,0.25);
    const float pair=(roughnessMoment(0.1f)+roughnessMoment(0.9f))*0.5f;
    if(!near(roughnessFromMoment(pair),expected))return 2;
    // Float moments, not quantized output pixels, feed the next level.
    const std::array<float,16> values{.1f,.9f,.2f,.8f,.3f,.7f,.4f,.6f,
                                      .2f,.2f,.9f,.9f,.4f,.8f,.5f,.1f};
    std::array<float,4> reduced{};double reference=0;
    for(unsigned i=0;i<values.size();++i) {
      reduced[i/4]+=roughnessMoment(values[i])*0.25f;
      reference+=std::pow(double(values[i]),version==3u ? 2.0 : 4.0)/16.0;
    }
    float last=0;for(float value:reduced)last+=value*0.25f;
    if(!near(last,reference) || !near(roughnessFromMoment(last),
         std::pow(reference,version==3u ? 0.5 : 0.25)))return 3;
  }
  std::cout<<"Versioned bake roughness moments passed\n";
}
'''.replace("// ACTUAL_FUNCTIONS",functions)
        with tempfile.TemporaryDirectory(prefix="nature-moments-",dir=ROOT/"mGFX/tests") as tmp:
            path=Path(tmp)
            (path/"test.cpp").write_text(harness)
            subprocess.run([compiler,"-std=c++20","-Wall","-Wextra","-Werror",
                            str(path/"test.cpp"),"-o",str(path/"test")],check=True)
            subprocess.run([str(path/"test")],check=True)


if __name__=="__main__":unittest.main()

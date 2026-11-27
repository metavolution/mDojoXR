"""Check the real Water Methods startup value parsers without a GPU/window."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


def function(source, signature):
    start=source.index(signature)
    opening=source.index("{",start)
    depth=1
    for end in range(opening+1,len(source)):
        depth+=(source[end]=="{")-(source[end]=="}")
        if not depth:
            return source[start:end+1]
    raise AssertionError("unclosed function " + signature)


class MethodsCli(unittest.TestCase):
    def test_focus_and_numeric_admission(self):
        compiler=shutil.which("c++")
        if not compiler:
            self.skipTest("C++ compiler unavailable")
        source=(ROOT/"3dEpiSculpTMorph/water_methods_demo.cpp").read_text()
        start=source.index("enum class MethodsFocus")
        end=source.index("MethodsFocus parseFocus(",start)
        room=(ROOT/"3dEpiSculpTMorph/WaterExhibitionRoom.h").read_text()
        definitions=source[start:end]+function(source,"MethodsFocus parseFocus(")+"\n"+function(source,"float parseBoundedFloat(")+"\n"+function(room,"float parseWaterSceneScale(")+"\n"+function(source,"WaterReferenceProfile parseReferenceProfile(")
        harness=r'''
#include <array>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
enum class WaterReferenceProfile { Absorbing, ZeroExtinction, MediumDisabled };
namespace mgfx { struct PresentationExtentPlan {
 static constexpr float kMinSceneRenderScale=0.25f, kMaxSceneRenderScale=1.0f;
}; }
// VALUES
template<class F> bool rejects(F fn) { try {fn();return false;} catch(const std::runtime_error&) {return true;} }
int main() {
  for(unsigned i=0;i<7;++i) {
    if(static_cast<unsigned>(parseFocus(kFocusNames[i]))!=i || static_cast<unsigned>(parseFocus(std::to_string(i)))!=i)return 1;
  }
  for(auto token:{"", "7", "01", "Shallow", "shallow-extra"})
    if(!rejects([&]{(void)parseFocus(token);}))return 2;
  if(parseBoundedFloat("x","0.1",0.1f,1.35f)!=0.1f ||
     parseBoundedFloat("x","1.35",0.1f,1.35f)!=1.35f)return 3;
  for(auto token:{"", "nan", "inf", "0.09", "1.36", "0.5x"})
    if(!rejects([&]{(void)parseBoundedFloat("x",token,0.1f,1.35f);}))return 4;
  if(parseWaterSceneScale("0.25")!=0.25f || parseWaterSceneScale("1")!=1.0f ||
     parseWaterSceneScale("0.75")!=0.75f)return 5;
  for(auto token:{"", "nan", "inf", "0.249", "1.001", "0.5x"})
    if(!rejects([&]{(void)parseWaterSceneScale(token);}))return 6;
  if(parseReferenceProfile("absorbing")!=WaterReferenceProfile::Absorbing ||
     parseReferenceProfile("zero-extinction")!=WaterReferenceProfile::ZeroExtinction ||
     parseReferenceProfile("medium-disabled")!=WaterReferenceProfile::MediumDisabled)return 7;
  for(auto token:{"", "zero", "Absorbing"})
    if(!rejects([&]{(void)parseReferenceProfile(token);}))return 8;
}
'''.replace("// VALUES",definitions)
        with tempfile.TemporaryDirectory(prefix="water-methods-cli-",dir=ROOT/"mGFX/tests") as tmp:
            path=Path(tmp)
            (path/"test.cpp").write_text(harness)
            subprocess.run([compiler,"-std=c++20","-Wall","-Wextra","-Werror",str(path/"test.cpp"),"-o",str(path/"test")],check=True)
            subprocess.run([str(path/"test")],check=True)


if __name__=="__main__":
    unittest.main()

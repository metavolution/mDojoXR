"""Exercise Island01's sampled key loop with a sticky-key GLFW model."""
from pathlib import Path
import os
import shlex
import subprocess
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
source = (ROOT / "3dEpiSculpTMorph/island01/island01_demo.cpp").read_text()
mode = "glfwSetInputMode(window,GLFW_STICKY_KEYS,GLFW_TRUE);"
control = "const bool control=keys[GLFW_KEY_LEFT_CONTROL] || keys[GLFW_KEY_RIGHT_CONTROL];"
if source.count(mode) != 1 or source.count(control) != 1:
    raise AssertionError("input setup or sampled modifier changed")
loop = block(source, "for(int key=GLFW_KEY_SPACE;key<=GLFW_KEY_LAST;++key)")
prefix = r'''
#include <array>
#include <iostream>
#include <utility>
constexpr int GLFW_KEY_SPACE=0,GLFW_KEY_F10=1,GLFW_KEY_LEFT_CONTROL=2,GLFW_KEY_RIGHT_CONTROL=3,GLFW_KEY_LAST=3;
constexpr int GLFW_STICKY_KEYS=1,GLFW_TRUE=1,GLFW_PRESS=1,GLFW_RELEASE=0;
struct Window { bool sticky=false; std::array<bool,4> held{},latched{}; };
void glfwSetInputMode(Window* w,int,int value) { w->sticky=value==GLFW_TRUE; }
int glfwGetKey(Window* w,int key) {
    if(w->held[key])return GLFW_PRESS;
    if(w->latched[key]) { w->latched[key]=false; return GLFW_PRESS; }
    return GLFW_RELEASE;
}
void tap(Window* w,int key) { w->held[key]=true; if(w->sticky)w->latched[key]=true; w->held[key]=false; }
int main() {
    Window owned; auto* window=&owned; std::array<bool,4> keys{},keyEdges{};
'''
suffix = r'''
    if(!keyEdges[GLFW_KEY_F10]) { std::cerr<<"quick press lost\n"; return 1; }
    if(!control) { std::cerr<<"sticky modifier lost\n"; return 1; }
    // An action disabled for this poll must not reappear on the next one.
    ''' + loop + r'''
    if(keyEdges[GLFW_KEY_F10]) { std::cerr<<"disabled action deferred\n"; return 1; }
}
'''
body = mode + "\ntap(window,GLFW_KEY_F10);tap(window,GLFW_KEY_LEFT_CONTROL);\n" + loop + "\n" + control
mutations = [
    ("baseline", body, None),
    ("no-sticky", body.replace(mode, "(void)window;", 1), "quick press lost"),
    ("second-modifier-read", body.replace(control, "const bool control=glfwGetKey(window,GLFW_KEY_LEFT_CONTROL)==GLFW_PRESS;", 1), "sticky modifier lost"),
]
scratch = ROOT / ".work/island-sticky-keys"
scratch.mkdir(parents=True, exist_ok=True)
compiler = shlex.split(os.environ.get("CXX", "c++"))
for name, program, expected in mutations:
    unit = scratch / (name + ".cpp")
    unit.write_text(prefix + program + suffix)
    binary = scratch / name
    subprocess.run(compiler + ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror", str(unit), "-o", str(binary)], check=True, timeout=30)
    result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
    if (expected is None and result.returncode != 0) or (expected and (result.returncode != 1 or expected not in result.stderr)):
        raise AssertionError(f"{name}: exit {result.returncode}: {result.stderr}")
    print(f"{name}: {'PASS' if expected is None else 'expected rejection'}", flush=True)

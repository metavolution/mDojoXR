"""Run the actual GLSL depth gate on valid, disoccluded and malformed inputs."""
from pathlib import Path
import subprocess
import sys

from test_water_receiver_footprint import function_source

root = Path(__file__).resolve().parents[1]
work = Path(sys.argv[1]).resolve()
work.mkdir(parents=True, exist_ok=True)
shader = (root / "shaders/taa_wind_pilot.comp").read_text()
functions = "\n".join(function_source(shader, s) for s in
                      ("bool finiteFloat(", "bool validPilotDepthPair("))
source = r'''
#include <cmath>
#include <limits>
using std::isnan; using std::isinf; using std::abs;
''' + functions + r'''
int main() {
    if (!validPilotDepthPair(0.4f, 0.4f)) return 1;
    if (!validPilotDepthPair(0.4f, 0.400005f)) return 2;
    if (validPilotDepthPair(0.4f, 0.41f)) return 3;
    if (validPilotDepthPair(0.4f, 1.0f)) return 4;
    if (validPilotDepthPair(1.0f, 1.0f)) return 5;
    if (validPilotDepthPair(-0.1f, 0.0f)) return 6;
    if (validPilotDepthPair(std::numeric_limits<float>::quiet_NaN(), 0.4f)) return 7;
    if (validPilotDepthPair(0.4f, std::numeric_limits<float>::infinity())) return 8;
}
'''
(work / "wind_depth_test.cpp").write_text(source)
binary = work / "wind_depth_test"
subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-pedantic",
                str(work / "wind_depth_test.cpp"), "-o", str(binary)], check=True)
subprocess.run([str(binary)], check=True)

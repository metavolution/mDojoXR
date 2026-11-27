"""Compile actual Island01 session serialization and receiver selection fragments."""
from pathlib import Path
import argparse
import os
import shlex
import subprocess
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
HOST = ROOT / "3dEpiSculpTMorph/island01/island01_demo.cpp"


def production(source):
    helper = block(source, "bool receiverSunLightingFromJson(")
    serializer = block(source, "nlohmann::json sessionPresetJson(")
    parser = block(source, "SessionPreset parseSessionPreset(")
    parse_prefix = parser.split("    if(auto issues=island::validateRecipe", 1)[0]
    parse_prefix = parse_prefix.replace("const water::WaterMethodRegistry& registry) {", "const water::WaterMethodRegistry& registry) { (void)registry;", 1)
    parse_prefix = parse_prefix.replace("SessionPreset p;p.recipe=j.at(\"recipe\").get<island::IslandWorldRecipe>();", "SessionPreset p;")
    parse_prefix += "    return p;\n}\n"
    select = 'if(family.preset)frameReceiverSunLighting=family.preset->receiverSunLighting;'
    commit = 'state.receiverSunLighting=values.receiverSunLighting;'
    for text in (select, commit):
        if source.count(text) != 1:
            raise AssertionError("production winner/commit boundary changed: " + text)
    draw = block(source, 'if(draw.hasOpaqueMainDraws() && frameReceiverSunLighting && frameLakeSurface')
    if ('frameLakeSurface->receiverSurface(engine,' not in draw or
        'frameReceiverLighting=engine.setWaterReceiverSurfaces(selected);' not in draw or
        source.count('snapshot["receiverSunLighting"]={{"requested",frameReceiverSunLighting}') != 1):
        raise AssertionError("draw or capture does not consume selected frame value")
    return helper + "\n" + serializer + "\n" + parse_prefix + "\n" + r'''
bool selected(bool oldValue, bool candidateValue, bool drawn, bool hasPreset) {
    bool frameReceiverSunLighting=oldValue;
    SessionPreset p; p.receiverSunLighting=candidateValue;
    struct Family { SessionPreset* preset; } family{hasPreset ? &p : nullptr};
    if(drawn) { ''' + select + r''' }
    return frameReceiverSunLighting;
}
bool committed(bool oldValue, bool candidateValue, bool submitted) {
    struct State { bool receiverSunLighting; } state{oldValue};
    SessionPreset values; values.receiverSunLighting=candidateValue;
    if(submitted) { ''' + commit + r''' }
    return state.receiverSunLighting;
}
'''


PREFIX = r'''
#include <nlohmann/json.hpp>
#include <array>
#include <stdexcept>
#include <string>
#include <cstdint>
#include <iostream>
namespace island { enum class IslandPresentationTier { Medium, High }; }
namespace epi_sculpt {
enum class WaterSurfaceLook { ClearDielectric };
const char* waterSurfaceLookCliToken(WaterSurfaceLook) { return "physics"; }
}
namespace water {
enum class ParticleRepresentation { Surface, Droplets };
struct WaterMethodRegistry {};
}
struct Vec { float x=0,y=0,z=0; };
struct Forcing { double windDirectionRadians=0,windSpeedMetersPerSecond=0,gustStrength=0,
    rainIntensity=0,season=0,cloudCoverage=0,oceanTideOffsetMetres=0; unsigned schemaVersion=2; };
struct SessionPreset {
    nlohmann::json recipe=nlohmann::json::object(),opticalProfiles=nlohmann::json::array();
    Forcing forcing; bool paused=false; island::IslandPresentationTier tier=island::IslandPresentationTier::Medium;
    Vec eye,target; bool cinematicOrbit=false; epi_sculpt::WaterSurfaceLook look=epi_sculpt::WaterSurfaceLook::ClearDielectric;
    bool receiverSunLighting=true; water::ParticleRepresentation particles=water::ParticleRepresentation::Surface;
    unsigned inspection=0,selectedBody=0,lakeSamples=129; double disturbanceRadiusMetres=0,
    disturbanceVolumeCubicMetres=0,disturbanceHeightMetres=0;
    std::array<std::string,4> methods,configurations; std::string comparisonMethod; bool comparisonImpulse=false;
};
nlohmann::json opticalProfilesJson(const nlohmann::json& j) { return j; }
nlohmann::json parseOpticalProfiles(const nlohmann::json& j) { return j; }
nlohmann::json coastalNumericsJson(const std::string&,const std::string&) { return nullptr; }
'''

SUFFIX = r'''
int main() {
    water::WaterMethodRegistry registry;
    SessionPreset p; p.receiverSunLighting=false;
    auto j=sessionPresetJson(p);
    auto require=[](bool v,const char* message) { if(!v) throw std::runtime_error(message); };
    try {
        require(j.at("schemaVersion")==4 && j.at("receiverSunLighting")==false,"serialize off");
        require(!parseSessionPreset(j,registry).receiverSunLighting,"parse off");
        j["receiverSunLighting"]=true;
        require(parseSessionPreset(j,registry).receiverSunLighting,"parse on");
        for(int version : {1,2,3}) {
            j["schemaVersion"]=version; j.erase("receiverSunLighting");
            require(parseSessionPreset(j,registry).receiverSunLighting,"legacy on");
        }
        j["schemaVersion"]=4;
        for(auto bad : {nlohmann::json(),nlohmann::json(0),nlohmann::json("off")}) {
            j["receiverSunLighting"]=bad;
            bool refused=false; try { (void)parseSessionPreset(j,registry); } catch(...) { refused=true; }
            require(refused,"malformed accepted");
        }
        j.erase("receiverSunLighting");
        bool refused=false; try { (void)parseSessionPreset(j,registry); } catch(...) { refused=true; }
        require(refused,"missing accepted");
        j["schemaVersion"]=5; j["receiverSunLighting"]=true; refused=false;
        try { (void)parseSessionPreset(j,registry); } catch(...) { refused=true; }
        require(refused,"future version accepted");
        require(!selected(true,false,true,true),"candidate off not drawn");
        require(selected(true,false,false,true),"fallback changed");
        require(selected(true,false,true,false),"ordinary family changed");
        require(!committed(true,false,true),"submitted commit missing");
        require(committed(true,false,false),"unsubmitted commit changed");
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=ROOT / ".work/island-receiver-session")
    scratch = parser.parse_args().output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    source = HOST.read_text()
    body = production(source)
    for name, old, new in (
        ("draw", 'draw.hasOpaqueMainDraws() && frameReceiverSunLighting && frameLakeSurface',
         'draw.hasOpaqueMainDraws() && state.receiverSunLighting && frameLakeSurface'),
        ("capture", 'snapshot["receiverSunLighting"]={{"requested",frameReceiverSunLighting}',
         'snapshot["receiverSunLighting"]={{"requested",state.receiverSunLighting}'),
    ):
        if source.count(old) != 1:
            raise AssertionError("source mutation boundary changed: " + name)
        try:
            production(source.replace(old, new, 1))
        except AssertionError:
            print(f"{name}: expected source rejection", flush=True)
        else:
            raise AssertionError(name + ": selected-frame regression not detected")
    mutations = [("baseline", body, None)]
    for name, old, new, expected in (
        ("serialize", '{"receiverSunLighting",p.receiverSunLighting}', '{"receiverSunLighting",true}', "serialize off"),
        ("parse", 'p.receiverSunLighting=receiverSunLightingFromJson(j,true)', 'p.receiverSunLighting=true', "parse off"),
        ("winner", 'if(family.preset)frameReceiverSunLighting=family.preset->receiverSunLighting;', '(void)family;', "candidate off not drawn"),
        ("commit", 'state.receiverSunLighting=values.receiverSunLighting;', '(void)values;', "submitted commit missing"),
    ):
        if body.count(old) != 1:
            raise AssertionError("mutation boundary changed: " + name)
        mutations.append((name, body.replace(old, new, 1), expected))
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    for name, code, expected in mutations:
        unit = scratch / (name + ".cpp")
        unit.write_text(PREFIX + code + SUFFIX)
        binary = scratch / name
        subprocess.run(compiler + ["-std=c++20", "-O0", "-Wall", "-Wextra", "-Werror", str(unit), "-o", str(binary)], check=True, timeout=60)
        result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=10)
        if (expected is None and result.returncode != 0) or (expected and (result.returncode != 1 or expected not in result.stderr)):
            raise AssertionError(f"{name}: exit {result.returncode}: {result.stderr}")
        print(f"{name}: {'PASS' if expected is None else 'expected rejection'}", flush=True)


if __name__ == "__main__":
    main()

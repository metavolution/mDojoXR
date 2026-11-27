// Focused authored-intent/codec/producer-ABI and actual GLSL coverage checks.
#define GLFW_INCLUDE_NONE
#include "../../3dEpiSculpTMorph/SculptureRuntimeOptions.h"
#include "../../3dEpiSculpTMorph/SculptureParameterRegistry.h"
#include "../../3dEpiSculpTMorph/SculptureSerializer.h"
#include "../../3dEpiSculpTMorph/SculptureGpuAbi.h"
#include "../../3dEpiSculpTMorph/SculptureReliefContourInput.h"
#include "../../3dEpiSculpTMorph/SculptureEventBus.h"
#include "../../3dEpiSculpTMorph/SculptureProducerCadence.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <vector>
#include <thread>

namespace contour_shader {
using std::isnan;
using std::isinf;
using std::min;
using std::max;
using std::abs;
using std::clamp;
float fract(float x) { return x-std::floor(x); }
float smoothstep(float a,float b,float x) {
    const float t=std::clamp((x-a)/(b-a),0.f,1.f);
    return t*t*(3-2*t);
}
#include "field_contours_glsl.inc"
} // namespace contour_shader

namespace {
using namespace epi_sculpt;
int failures=0;
void expect(bool ok,const char* message) {
    if (!ok) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
SculptureRuntimeOptions parse(std::vector<std::string> args) {
    std::vector<char*> pointers;
    for (auto& value:args) pointers.push_back(value.data());
    return SculptureRuntimeOptions::parse(int(pointers.size()),pointers.data());
}
void testAuthoredIntent() {
    SculptureProgramParams original{},enabled=original;
    expect(original.reliefContourDensity==0,"old presets default to no overlay");
    enabled.reliefContourDensity=12.5f;
    expect(!(original==enabled),"authored equality must include contour intent");
    bool registered=false;
    for (const auto& meta:kFloatParams)
        if (meta.name=="reliefContourDensity") registered=meta.isInterpolable && enabled.*meta.member==12.5f;
    expect(registered,"registry must expose contour density to codecs and interpolation");
    const auto restored=SculptureSerializer::deserialize(SculptureSerializer::serialize(enabled));
    expect(restored && restored->reliefContourDensity==12.5f,"parameter codec must round-trip contour intent");
    SculptureWorldMode world{};
    world.params=enabled;
    world.presentationOwnership=SculpturePresentationOwnership::CanonicalFeedback;
    const auto capture=SculptureSerializer::deserializeWorldMode(SculptureSerializer::serializeWorldMode(world));
    expect(capture && capture->params.reliefContourDensity==12.5f,"capture WorldMode must retain contour intent");
    expect(SculptureSerializer::serializeEpimode(world).find("\"reliefContourDensity\": 12.5")!=std::string::npos,
           "JSON capture must describe the observation");
    const auto diff=SculptureSerializer::diff(original,enabled);
    expect(SculptureSerializer::applyDiff(original,diff) && original.reliefContourDensity==12.5f,
           "ordinary state diff/patch must carry contour intent");
    enabled.reliefContourDensity=0;
    const auto without=gpu_abi::packProgramParams(enabled);
    enabled.reliefContourDensity=64;
    const auto with=gpu_abi::packProgramParams(enabled);
    expect(std::memcmp(&without,&with,sizeof(with))==0,"presentation intent must not alter OpenCL program bytes");
}
void testCliAndBounds() {
    expect(!parse({"app"}).reliefContourDensity,"CLI defaults must inherit authored observation");
    expect(parse({"app","--relief-contours","12"}).reliefContourDensity==12,
           "CLI must admit an explicit density");
    expect(parse({"app","--relief-contours","0"}).reliefContourDensity==0,
           "explicit zero must disable an authored overlay");
    for (const auto* bad:{"-1","65","nan","inf","12oops",""})
        expect(!parse({"app","--relief-contours",bad}).reliefContourDensity,"CLI must reject malformed/out-of-range densities");
    const auto missing=parse({"app","--relief-contours","--preset","canonical"});
    expect(!missing.reliefContourDensity && missing.startupSelection=="canonical",
           "a missing value must not swallow the next CLI option");
    expect(resolveReliefContourDensity(-3)==0 && resolveReliefContourDensity(100)==64,
           "authored observation must have bounded density");
    expect(resolveReliefContourDensity(std::numeric_limits<float>::quiet_NaN())==0,
           "nonfinite authored density must disable observation");
}
void testProductionCoverage() {
    using contour_shader::fieldContourCoverage;
    expect(fieldContourCoverage(.5f,12,.001f)>.99f,"exact iso-level must carry ink");
    expect(fieldContourCoverage(.5f+1.f/24,12,.001f)==0,"mid-cell surface must retain its material");
    expect(fieldContourCoverage(.5f,12,0)==0,"a constant field must not become a solid contour fill");
    expect(fieldContourCoverage(.5f,0,.001f)==0,"disabled overlay must have identity coverage");
    expect(fieldContourCoverage(.5f,12,.1f)==0,"subpixel contour frequency must fade out");
    expect(fieldContourCoverage(.5f,12,.04f)<fieldContourCoverage(.5f,12,.001f),
           "minification must attenuate lines before they alias");
    for (int i=-20;i<=20;++i) {
        const float value=i/37.f;
        const float a=fieldContourCoverage(value,8,.005f);
        const float shifted=fieldContourCoverage(value+.125f,8,.005f);
        expect(std::isfinite(a) && a>=0 && a<=1,"coverage must stay finite and bounded");
        expect(std::fabs(a-shifted)<1e-5f,"equal scalar intervals must repeat periodically");
        expect(std::fabs(a-fieldContourCoverage(-value,8,.005f))<1e-5f,
               "signed linear field values must have symmetric levels");
    }
    for (float invalid:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        expect(fieldContourCoverage(invalid,12,.001f)==0,"invalid values must not generate ink");
        expect(fieldContourCoverage(.5f,invalid,.001f)==0,"invalid densities must not generate ink");
        expect(fieldContourCoverage(.5f,12,invalid)==0,"invalid derivatives must not generate ink");
    }
}

void testSignedStyleStateAndMath() {
    using contour_shader::fieldSignedLuminanceCoordinate;
    expect(fieldSignedLuminanceCoordinate(.5f,0)==0,"reference luminance must be neutral");
    expect(fieldSignedLuminanceCoordinate(0,0)==-1
           && fieldSignedLuminanceCoordinate(1,0)==1,"unit luminance endpoints must have opposite signs");
    float previous=-1;
    for (int i=-20;i<=120;++i) {
        const float value=i/100.f;
        const float coordinate=fieldSignedLuminanceCoordinate(value,.01f);
        expect(std::isfinite(coordinate) && coordinate>=-1 && coordinate<=1,
               "diagnostic coordinate must remain finite and bounded");
        expect(coordinate>=previous,"diagnostic palette coordinate must preserve scalar ordering");
        previous=coordinate;
        expect(std::fabs(coordinate+fieldSignedLuminanceCoordinate(1-value,.01f))<1.e-5f,
               "deviations around reference 0.5 must be symmetric");
    }
    expect(std::abs(fieldSignedLuminanceCoordinate(.8f,4))
           <std::abs(fieldSignedLuminanceCoordinate(.8f,.01f)),
           "large footprints must soften signed contrast toward neutral");
    for (float invalid:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
        expect(fieldSignedLuminanceCoordinate(invalid,.01f)==0,"invalid scalar must resolve to neutral");
        expect(fieldSignedLuminanceCoordinate(.8f,invalid)==0,"invalid footprint must resolve to neutral");
    }
    expect(fieldSignedLuminanceCoordinate(.8f,-1)==0,"negative footprint must be rejected");

    SculptureProgramParams ink{},signedView{};
    expect(ink.reliefContourStyle==0,"older authored states must default to ink");
    const auto legacy=SculptureSerializer::deserialize("reliefContourDensity=12\n");
    expect(legacy && legacy->reliefContourDensity==12 && legacy->reliefContourStyle==0,
           "legacy payload without style must load with ink observation");
    signedView.reliefContourDensity=12;
    signedView.reliefContourStyle=1;
    bool registered=false;
    for (const auto& meta:kUintParams)
        if (meta.name=="reliefContourStyle") registered=signedView.*meta.member==1;
    expect(registered,"existing integer registry must expose the diagnostic style");
    expect(ink!=signedView && equivalentProducerParams(ink,signedView),
           "style and density are authored intent without mathematical dirtiness");
    const auto text=SculptureSerializer::deserialize(SculptureSerializer::serialize(signedView));
    expect(text && text->reliefContourStyle==1,"parameter codec must preserve signed style");
    SculptureWorldMode world{};
    world.params=signedView;
    const auto restored=SculptureSerializer::deserializeWorldMode(SculptureSerializer::serializeWorldMode(world));
    expect(restored && restored->params.reliefContourStyle==1,"WorldMode capture must preserve signed style");
    expect(SculptureSerializer::serializeEpimode(world).find("\"reliefContourStyle\": 1")!=std::string::npos,
           "JSON capture must name the diagnostic style");
    const auto diff=SculptureSerializer::diff(ink,signedView);
    expect(SculptureSerializer::applyDiff(ink,diff) && ink.reliefContourStyle==1,
           "ordinary diff/patch must preserve signed style");
    const auto packedSigned=gpu_abi::packProgramParams(signedView);
    signedView.reliefContourStyle=0;
    const auto packedInk=gpu_abi::packProgramParams(signedView);
    expect(std::memcmp(&packedSigned,&packedInk,sizeof(packedInk))==0,
           "diagnostic style must not change packed OpenCL parameters");
    SculptureProducerCadence<SculptureProgramParams> cadence(
        {.updateHz=5,.dispatchOnParameterChange=true},&equivalentProducerParams);
    cadence.commit(cadence.prepare(0,signedView));
    signedView.reliefContourStyle=1;
    expect(!cadence.prepare(.001f,signedView).submit,
           "changing only diagnostic style must not request production");
    expect(resolveReliefContourStyle(0)==0 && resolveReliefContourStyle(1)==1
           && resolveReliefContourStyle(2)==2 && resolveReliefContourStyle(3)==0
           && resolveReliefContourStyle(~0U)==0,
           "unknown authored styles must safely resolve to ink");
}

void testLiveSignedStyle() {
    using Action=ReliefContourAction;
    SculptureReliefContourControl control;
    expect(control.compose({0,0}).style==0,"style starts at authored ink");
    control.apply(Action::CycleStyle);
    expect(control.style()==1 && control.value()==12,"style toggle while off must enable a useful observation");
    expect(control.compose({0,0}).style==1,"session style must survive subsequent authored composition");
    control.apply(Action::CycleStyle);
    expect(control.style()==2 && control.value()==12,"second cycle must select major/minor contours");
    control.apply(Action::CycleStyle);
    expect(control.style()==0 && control.value()==12,"third cycle returns to ink and retains density");
    control.apply(Action::Inherit);
    expect(control.compose({0,1}).style==1 && control.value()==0,"inherit must release density and style overrides");
    control.compose({8,1});
    control.apply(Action::CycleStyle);
    expect(control.style()==2 && control.value()==8 && control.hasOverride(),
           "style-only override must use authored baseline and report its ownership");
    control.apply(Action::Inherit);
    expect(!control.hasOverride() && control.resolve({8,1}).style==1 && control.compose({8,99}).style==0,
           "inherit must release both overrides and invalid authored style resolves to ink");

    SculptureEventBus bus;
    bus.subscribeTo<EventReliefContourControl>([&](const auto& event) { control.apply(event.action); });
    std::thread worker([&] { bus.post(EventReliefContourControl{Action::CycleStyle}); });
    worker.join();
    expect(control.style()==0 && bus.pendingCount()==1,"queued style must wait for application owner");
    expect(bus.drainPending()==1 && control.style()==1,"owner must apply the queued style once");
    SculptureWorldMode frozen{};
    frozen.params.reliefContourStyle=control.style();
    bus.post(EventReliefContourControl{Action::CycleStyle});
    expect(control.style()==2 && frozen.params.reliefContourStyle==1,"later commands must not mutate frozen style");
    expect(reliefContourActionFromKey(GLFW_KEY_RIGHT_BRACKET,GLFW_MOD_ALT|GLFW_MOD_SHIFT)==Action::CycleStyle,
           "Alt+Shift+] must select diagnostic style");
    expect(!reliefContourActionFromKey(GLFW_KEY_V,GLFW_MOD_ALT),"existing Alt+V must retain volumetric action");
    expect(!reliefContourActionFromKey(GLFW_KEY_RIGHT_BRACKET,GLFW_MOD_ALT|GLFW_MOD_SHIFT|GLFW_MOD_CONTROL),
           "style shortcut must not steal Ctrl-modified actions");
}

void testMajorMinorContours() {
    using contour_shader::fieldContourCoverage;
    using contour_shader::fieldHierarchicalContourCoverage;
    const float major=fieldHierarchicalContourCoverage(1.f/3,12,.001f);
    const float minor=fieldHierarchicalContourCoverage(1.f/12,12,.001f);
    expect(major>.99f && minor>.34f && minor<.36f,
           "every fourth level must carry stronger ink than intervening levels");
    expect(fieldHierarchicalContourCoverage(1.f/3+.0015f,12,.001f)
           >fieldContourCoverage(1.f/3+.0015f,12,.001f),
           "major levels must have a wider screen-space footprint");
    expect(fieldContourCoverage(0,12,.08f)==0
           && fieldHierarchicalContourCoverage(0,12,.08f)>.5f,
           "resolvable major structure must survive after minor frequency fades");
    expect(fieldHierarchicalContourCoverage(0,12,.3f)==0,
           "major structure must also fade once its frequency is unresolved");
    expect(fieldHierarchicalContourCoverage(0,0,.001f)==0
           && fieldHierarchicalContourCoverage(0,12,0)==0,
           "disabled/constant fields must not turn into a solid fill");
    expect(fieldHierarchicalContourCoverage(.0625f,128,.001f)
           ==fieldHierarchicalContourCoverage(.0625f,64,.001f),
           "density must be bounded before deriving both frequencies");
    for (int i=-32;i<=32;++i) {
        const float value=i/16.f;
        const float ink=fieldHierarchicalContourCoverage(value,8,.005f);
        expect(std::isfinite(ink) && ink>=0 && ink<=1,"hierarchical coverage stays finite and bounded");
        expect(std::fabs(ink-fieldHierarchicalContourCoverage(value+.5f,8,.005f))<1.e-5f,
               "major hierarchy repeats every four scalar intervals");
        expect(std::fabs(ink-fieldHierarchicalContourCoverage(-value,8,.005f))<1.e-5f,
               "major hierarchy is symmetric for negative field values");
    }
    for (float invalid:{std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity(),-1.f}) {
        expect(fieldHierarchicalContourCoverage(0,invalid,.001f)==0,"invalid density produces no hierarchy");
        expect(fieldHierarchicalContourCoverage(0,12,invalid)==0,"invalid footprint produces no hierarchy");
    }
    expect(fieldHierarchicalContourCoverage(std::numeric_limits<float>::quiet_NaN(),12,.001f)==0,
           "invalid field produces no hierarchy");

    SculptureProgramParams authored{};
    authored.reliefContourDensity=16;
    authored.reliefContourStyle=2;
    const auto restored=SculptureSerializer::deserialize(SculptureSerializer::serialize(authored));
    expect(restored && restored->reliefContourStyle==2,"major/minor style must round-trip in parameter text");
    SculptureWorldMode world{};
    world.params=authored;
    const auto capture=SculptureSerializer::deserializeWorldMode(SculptureSerializer::serializeWorldMode(world));
    expect(capture && capture->params.reliefContourStyle==2,"capture must retain major/minor style");
    expect(SculptureSerializer::serializeEpimode(world).find("\"reliefContourStyle\": 2")!=std::string::npos,
           "JSON output must name the selected hierarchy");
    auto ink=authored;
    ink.reliefContourStyle=0;
    expect(ink!=authored && equivalentProducerParams(ink,authored),
           "major/minor selection is authored identity but not mathematical dirtiness");
    const auto packedInk=gpu_abi::packProgramParams(ink);
    const auto packedMajor=gpu_abi::packProgramParams(authored);
    expect(std::memcmp(&packedInk,&packedMajor,sizeof(packedInk))==0,"major/minor style must not alter GPU math parameters");
    const auto diff=SculptureSerializer::diff(ink,authored);
    expect(SculptureSerializer::applyDiff(ink,diff) && ink.reliefContourStyle==2,
           "diff/patch must carry the hierarchy selection");
    SculptureProducerCadence<SculptureProgramParams> cadence(
        {.updateHz=5,.dispatchOnParameterChange=true},&equivalentProducerParams);
    ink.reliefContourStyle=0;
    cadence.commit(cadence.prepare(0,ink));
    expect(!cadence.prepare(.001f,authored).submit,"major/minor selection alone must not dispatch mathematics");

    using Action=ReliefContourAction;
    for (std::uint32_t style:{0U,1U,2U}) {
        SculptureReliefContourControl control;
        expect(control.compose({16,style}).style==style,"every authored style must be selectable");
        control.apply(Action::CycleStyle);
        expect(control.style()==(style+1U)%3U && control.value()==16,"style cycling preserves selected density");
        control.apply(Action::Inherit);
        expect(control.style()==style && !control.hasOverride(),"inherit releases style override to the last authored baseline");
    }
}

void testLiveContourControl() {
    using Action=ReliefContourAction;
    SculptureReliefContourControl control;
    expect(control.compose({0,0}).density==0 && !control.hasOverride(),"control must start in authored mode");
    control.apply(Action::Toggle);
    expect(control.value()==12 && control.hasOverride(),"toggle must enable a useful default density");
    control.apply(Action::Finer);
    expect(control.value()==16,"finer must select the next density");
    for (float expected:{12.f,8.f,4.f,0.f}) {
        control.apply(Action::Coarser);
        expect(control.value()==expected,"coarser must step down to disabled mode");
    }
    control.apply(Action::Toggle);
    expect(control.value()==4,"toggle must restore the last positive density");
    control.apply(Action::Toggle);
    control.apply(Action::Finer);
    expect(control.value()==4,"refining while off must restore the remembered density");
    control.apply(Action::Inherit);
    expect(!control.hasOverride() && control.compose({7.5f,0}).density==7.5f,"inherit must follow fractional authored values");
    control.apply(Action::Finer);
    expect(control.value()==8,"fractional authored values must refine to the next ladder entry");
    control.apply(Action::Coarser);
    expect(control.value()==4,"fractional-range coarsening must use the lower ladder entry");
    control.setOverride(24.f);
    expect(control.compose({6.f,0}).density==24,"session/CLI override must win until explicitly released");
    control.apply(Action::Inherit);
    expect(control.value()==6 && !control.hasOverride(),"inherit must release a CLI override against the latest baseline");
    control.apply(Action::Toggle);
    control.apply(Action::Inherit);
    expect(control.value()==6,"several commands before composition must use a coherent authored baseline");
    expect(control.compose({64,0}).density==64,"upper authored bound must remain usable");
    control.apply(Action::Finer);
    expect(!control.hasOverride() && control.value()==64,"saturation must not pin an inherited value");
    control.apply(Action::Coarser);
    expect(control.value()==48,"coarsening at maximum must work");
    control.setOverride(std::numeric_limits<float>::quiet_NaN());
    expect(control.value()==0,"nonfinite explicit control values must safely disable the overlay");
    control.apply(Action::Inherit);
    expect(control.compose({-1,0}).density==0 && control.compose({100,0}).density==64,"composed authored values must remain bounded");
}

void testContourKeysAndEvents() {
    using Action=ReliefContourAction;
    expect(reliefContourActionFromKey(GLFW_KEY_C,GLFW_MOD_ALT)==Action::Toggle,"Alt+C must toggle");
    expect(reliefContourActionFromKey(GLFW_KEY_C,GLFW_MOD_ALT|GLFW_MOD_SHIFT)==Action::Inherit,"Alt+Shift+C must restore authored values");
    expect(reliefContourActionFromKey(GLFW_KEY_LEFT_BRACKET,GLFW_MOD_ALT)==Action::Coarser,"Alt+[ must coarsen");
    expect(reliefContourActionFromKey(GLFW_KEY_RIGHT_BRACKET,GLFW_MOD_ALT)==Action::Finer,"Alt+] must refine");
    for (int key:{GLFW_KEY_C,GLFW_KEY_LEFT_BRACKET,GLFW_KEY_RIGHT_BRACKET}) {
        expect(!reliefContourActionFromKey(key,0),"unmodified keys must keep their existing actions");
        expect(!reliefContourActionFromKey(key,GLFW_MOD_ALT|GLFW_MOD_CONTROL),"control-modified shortcuts must not be stolen");
        expect(!reliefContourActionFromKey(key,GLFW_MOD_ALT|GLFW_MOD_SUPER),"platform shortcuts must not be stolen");
    }
    SculptureReliefContourControl control;
    expect(control.compose({8,0}).density==8,"event fixture must start at its authored density");
    SculptureEventBus bus;
    unsigned handled=0,traced=0;
    bus.subscribeTo<EventReliefContourControl>([&](const auto& event) {
        control.apply(event.action); ++handled;
    });
    bus.setTraceListener([&](std::string_view name,const SculptureEvent&) {
        expect(name=="ReliefContourControl","trace vocabulary must name the semantic event");
        ++traced;
    });
    std::thread worker([&] {
        bus.post(EventReliefContourControl{Action::Finer});
        bus.post(EventReliefContourControl{Action::Finer});
    });
    worker.join();
    expect(handled==0 && control.value()==8 && bus.pendingCount()==2,
           "external commands must not mutate owner state before the input boundary");
    expect(bus.drainPending()==2 && handled==2 && traced==2 && control.value()==16,
           "queued density commands must settle once and in order on the owner thread");
    SculptureWorldMode frozen{};
    frozen.params.reliefContourDensity=control.value();
    bus.post(EventReliefContourControl{Action::Toggle});
    expect(control.value()==0 && frozen.params.reliefContourDensity==16,
           "later live input must not mutate an already frozen capture");
    const auto restored=SculptureSerializer::deserializeWorldMode(SculptureSerializer::serializeWorldMode(frozen));
    expect(restored && restored->params.reliefContourDensity==16,"capture must preserve the selected density");
    bus.post(EventReliefContourControl{Action::Inherit});
    expect(control.value()==8 && !control.hasOverride(),"owner commands must restore authored observation immediately");
}

void testPairedObservationSettings() {
    for (float density:{-1.f,0.f,.75f,16.f,128.f,
                        std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::infinity()}) {
        for (std::uint32_t style:{0U,1U,2U,3U,~0U}) {
            const auto admitted=resolveReliefContourSettings({density,style});
            expect(std::isfinite(admitted.density) && admitted.density>=0 && admitted.density<=64,
                   "paired observation admission must bound density");
            expect(admitted.style<=2 && resolveReliefContourSettings(admitted)==admitted,
                   "paired admission must be idempotent and admit only concrete styles");
        }
    }
    expect(std::string_view(reliefContourStyleName(0))=="ink"
           && std::string_view(reliefContourStyleName(1)).find("signed L-0.5")!=std::string_view::npos
           && std::string_view(reliefContourStyleName(2))=="major every 4th level"
           && std::string_view(reliefContourStyleName(~0U))=="ink",
           "shared style labels must describe admitted values with safe fallback");

    SculptureReliefContourControl control;
    expect(control.compose({8,2})==ReliefContourSettings{8,2},
           "composition refreshes one density/style baseline");
    control.setOverride(24.f);
    const auto& saveControl=control;
    const auto saved=saveControl.resolve({32,1});
    expect(saved==ReliefContourSettings{24,1} && control.value()==24 && control.style()==2,
           "const save resolution must not replace the live authored style baseline");
    control.apply(ReliefContourAction::Inherit);
    expect(control.value()==8 && control.style()==2,
           "inherit must return both channels to the composed baseline, not save-time values");
    control.apply(ReliefContourAction::CycleStyle); // authored style 2 -> session ink
    const auto frozen=control.compose({16,1});
    expect(frozen==ReliefContourSettings{16,0},
           "pair composition must refresh authored density while retaining explicit style");
    expect(saveControl.resolve({64,2})==ReliefContourSettings{64,0},
           "const resolution applies only explicit overrides to supplied authored settings");
    control.apply(ReliefContourAction::Inherit);
    expect(control.value()==16 && control.style()==1 && frozen==ReliefContourSettings{16,0},
           "releasing overrides must preserve the refreshed baseline and frozen result");
}
} // namespace

int main() {
    testAuthoredIntent(); testCliAndBounds(); testProductionCoverage();
    testLiveContourControl(); testContourKeysAndEvents();
    testSignedStyleStateAndMath(); testLiveSignedStyle();
    testMajorMinorContours();
    testPairedObservationSettings();
    if (failures) return 1;
    std::cout << "field contours: ink/signed/major-minor, codecs, live controls, frozen capture, producer isolation and filtering passed\n";
}

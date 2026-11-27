// Actual editor policy is included from native.cpp by the companion runner.
#include "mgfx/nature/ProceduralMaterial.h"
#include "mgfx/vk/Common.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <fstream>
#include <functional>
#include <filesystem>
#include <cstdlib>
#include <limits>
#include <memory>
#include <map>
#include <sstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
namespace mgfx::vk {
enum class CaptureAdmission { Accepted, Busy };
enum class CaptureStatus { Completed, Failed };
struct CaptureResult {};
struct CaptureOutcome { CaptureStatus status; CaptureResult image; std::uint64_t submissionSerial; };
}
namespace vk = mgfx::vk;
enum class MeshRecipeStatus { Ready, Pending, Refused };
struct ReloadResult { MeshRecipeStatus status=MeshRecipeStatus::Ready; int generation=1, retireAfterSubmission=0; std::string diagnostic; };
struct FakeClock {
    using time_point=std::chrono::steady_clock::time_point;
    static inline double seconds=0;
    static time_point now() { return time_point(std::chrono::duration_cast<time_point::duration>(std::chrono::duration<double>(seconds))); }
};
namespace mgfx {
using MaterialHandle=int;
constexpr MaterialHandle kInvalidMaterial=0;
namespace math { float vec4(float x) { return x; } }
namespace pbr { struct Material { float baseColorFactor=0, metallic=0, roughness=0; }; }
namespace nature {
struct SurfaceMaterialImages { int id; };
int materialBindings(const SurfaceMaterialImages& images) { return images.id; }
}
struct MaterialLibrary {
    struct Binding { float roughness; int image=0; };
    int next=0, released=0; bool failBinding=false;
    std::map<MaterialHandle, Binding> live;
    MaterialHandle createUniqueMaterial(const pbr::Material& material) {
        const auto handle=++next; live.emplace(handle,Binding{material.roughness}); return handle;
    }
    void updateMaterialImageBindings(MaterialHandle handle, int image) {
        if (failBinding) throw std::runtime_error("binding failure");
        live.at(handle).image=image;
    }
    void releaseMaterial(MaterialHandle handle) { ++released; live.erase(handle); }
};
struct Engine {
    MaterialLibrary library; int reloads=0, meshIdentity=17;
    MaterialLibrary* materials() { return &library; }
    ReloadResult reloadMeshShaderLiterals() { ++reloads; return {}; }
    int meshRecipeReport() const { return meshIdentity; }
};
}
namespace nature = mgfx::nature;
struct Context {};
namespace mgfx::nature {
struct MaterialBaker {
    struct Config { unsigned extent; };
    enum class SubmissionPolicy { Allow, Defer };
    struct Generation { std::uint64_t revision; SurfaceMaterialRecipe recipe; std::shared_ptr<const SurfaceMaterialImages> images; };
    struct Status { std::uint64_t inFlightRevision; };
    std::uint64_t next=0, flight=0; unsigned requests=0, recycles=0, allows=0;
    std::optional<SurfaceMaterialRecipe> last;
    std::optional<std::pair<std::uint64_t,SurfaceMaterialRecipe>> pending;
    std::optional<SurfaceMaterialRecipe> flightRecipe;
    std::optional<Generation> completion;
    std::vector<SubmissionPolicy> calls;
    VkResult failAllow=VK_SUCCESS, failDefer=VK_SUCCESS; bool nonOom=false, failRequest=false;
    double failureDuration=0;
    MaterialBaker(Context&, Config) {}
    std::uint64_t request(const SurfaceMaterialRecipe& recipe) { if (failRequest) throw std::runtime_error("request refused"); last=recipe; ++requests; ++next; pending=std::pair{next,recipe}; return next; }
    std::uint64_t requestIfChanged(const SurfaceMaterialRecipe& recipe) { return last && *last==recipe ? next : request(recipe); }
    Status status() const { return {flight}; }
    void recycle(std::shared_ptr<const SurfaceMaterialImages>) { ++recycles; }
    std::optional<Generation> poll(SubmissionPolicy policy) {
        calls.push_back(policy);
        if (policy==SubmissionPolicy::Defer && failDefer) throw vk::VulkanError("controlled harvest failure",failDefer);
        if (completion) { flight=0; flightRecipe.reset(); return std::exchange(completion, std::nullopt); }
        if (policy==SubmissionPolicy::Allow) {
            ++allows;
            if (nonOom) throw std::runtime_error("non-OOM submit");
            if (failAllow) { FakeClock::seconds+=failureDuration; const auto code=std::exchange(failAllow,VK_SUCCESS); throw vk::VulkanError("controlled submission failure",code); }
            if (!flight && pending) { flight=pending->first; flightRecipe=pending->second; pending.reset(); }
        }
        return {};
    }
};
}
#include "declarations.inc"
constexpr unsigned kMaterialExtent=512;
#include "writer.inc"
struct CaptureEndpoint {
    using Callback=std::function<void(const vk::CaptureOutcome&)>;
    Callback pending;
    bool reject=false; unsigned attempts=0;
    vk::CaptureAdmission requestCaptureOutcome(Callback callback) {
        ++attempts;
        if (reject || pending) return vk::CaptureAdmission::Busy;
        pending=std::move(callback); return vk::CaptureAdmission::Accepted;
    }
    void deliver(vk::CaptureStatus status, std::uint64_t serial) {
        check(bool(pending), "capture callback missing");
        auto callback=std::move(pending); pending={};
        try { callback(vk::CaptureOutcome{status,{},serial}); } catch (...) { /* FrameLoop contains callback exceptions. */ }
    }
};
struct WriterObservations { int image=0, mesh=0, temporal=0, meshValue=0, epoch=0, identities=0; bool enabled=false; std::uint64_t temporalRevision=0, submission=0; bool failImage=false, failMesh=false, failTemporal=false, throwImage=false; };
WriterObservations writers;
bool writePpm(const std::string&, const vk::CaptureResult&) { ++writers.image; if (writers.throwImage) throw std::bad_alloc(); return !writers.failImage; }
bool writeMeshIdentity(const std::string&, int report, std::uint64_t serial) { ++writers.mesh; writers.meshValue=report; writers.submission=serial; return !writers.failMesh; }
bool writeTemporalIdentity(const std::string&, bool enabled, std::uint64_t revision, int epoch, std::uint64_t serial, int identities, int) {
    ++writers.temporal; writers.enabled=enabled; writers.epoch=epoch; writers.identities=identities; writers.temporalRevision=revision; writers.submission=serial; return !writers.failTemporal;
}
constexpr int GLFW_PRESS=1, GLFW_KEY_R=9, GLFW_KEY_SPACE=10;
int glfwGetKey(void* window, int key) { return static_cast<std::array<bool,11>*>(window)->at(static_cast<std::size_t>(key)) ? GLFW_PRESS : 0; }
struct Harness {
    Context ctx;
    mgfx::Engine engine;
    std::unique_ptr<MaterialOwner> activeMaterial;
    MaterialValues desiredMaterial;
    std::optional<nature::MaterialBaker> materialBaker;
    std::uint64_t desiredBakeRevision=0, temporalRevision=1;
    double nextBakeAttemptTime=0, materialEditAt=-1;
    bool temporalInstances=true, capturePending=false, timedMaterialAttempted=false, timedMaterialFailed=false;
    std::optional<MaterialValues> timedMaterialPending;
    MaterialEdit timedMaterial;
    std::array<bool,11> keys{};
    std::array<bool,9> materialKeysDown{};
    CaptureEndpoint loop;
    std::string capture;
    void capturePath() { capture=std::string(std::getenv("TMPDIR"))+"/capture.ppm"; }
    double captureAt=1000, reloadAt=-1;
    bool spaceWasDown=false, reloadWasDown=false, requested=false, captureFailed=false;
    bool literalAuthoring=true, timedReloadAttempted=false, timedReloadFailed=false;
    int objectIdentities=19, temporalViewEpoch=1, temporalObservations=0;
    const std::array<int,9> materialKeys{0,1,2,3,4,5,6,7,8};
    void* window=&keys;
    FakeClock::time_point start{};
    Harness() {
        desiredMaterial.recipe.family=nature::MaterialFamily::Rock;
        activeMaterial=prepareMaterial(engine,desiredMaterial,1,std::make_shared<nature::SurfaceMaterialImages>(nature::SurfaceMaterialImages{1}));
        FakeClock::seconds=0;
    }
    void step(double elapsed) {
        FakeClock::seconds=elapsed;
        auto now=FakeClock::now();
        const auto advanceTemporalRevision=[&] { ++temporalRevision; };
#include "lambdas.inc"
#include "reload.inc"
#include "frame.inc"
#include "capture.inc"
    }
    void edit(MaterialEdit edit, double elapsed=0) {
        check(!timedMaterialAttempted, "timed edit triggered twice");
        timedMaterial=edit; materialEditAt=elapsed; step(elapsed);
    }
    void press(std::size_t key, double elapsed=0) {
        keys.at(key)=true; step(elapsed);
        keys.at(key)=false; step(elapsed);
    }
    void complete(std::uint64_t revision, const nature::SurfaceMaterialRecipe& recipe, int id=2) {
        check(materialBaker->flight==revision && materialBaker->flightRecipe &&
              *materialBaker->flightRecipe==recipe, "completion does not match submitted flight");
        injectGeneration(revision,recipe,id);
    }
    // Deliberately malformed tuples exercise the caller's independent guards.
    void injectGeneration(std::uint64_t revision, const nature::SurfaceMaterialRecipe& recipe, int id=2) {
        materialBaker->completion=nature::MaterialBaker::Generation{revision,recipe,std::make_shared<nature::SurfaceMaterialImages>(nature::SurfaceMaterialImages{id})};
    }
    int exitCode() {
#include "tail.inc"
    }
};

void replayAndGuards() {
    Harness h;
    h.press(6); // A -> B by a key edge.
    auto recipeB=h.desiredMaterial.recipe; auto first=h.desiredBakeRevision;
    MaterialEdit a; a.seed=0; h.edit(a); // B -> A while B is in flight.
    h.complete(first,recipeB); h.step(0);
    check(h.activeMaterial->values.recipe.seed==0 && h.materialBaker->recycles==1, "stale B selected");
    h.press(6); // A -> B again after stale completion.
    check(h.materialBaker->requests==2 && h.desiredBakeRevision!=first, "replay did not force a fresh request");
    auto token=h.desiredBakeRevision;
    h.complete(token,recipeB); h.step(0);
    check(h.activeMaterial->values.recipe==recipeB && h.desiredBakeRevision==0, "matching generation not selected");

    Harness wrongRevision;
    wrongRevision.press(6);
    wrongRevision.injectGeneration(wrongRevision.desiredBakeRevision+1,wrongRevision.desiredMaterial.recipe);
    wrongRevision.step(0);
    check(wrongRevision.activeMaterial->values.recipe.seed==0, "mismatched revision selected");

    Harness wrongRecipe;
    wrongRecipe.press(6);
    auto wrong=wrongRecipe.desiredMaterial.recipe; wrong.seed=2;
    wrongRecipe.injectGeneration(wrongRecipe.desiredBakeRevision,wrong);
    wrongRecipe.step(0);
    check(wrongRecipe.activeMaterial->values.recipe.seed==0, "mismatched recipe selected");
}
void edits() {
    Harness h;
    auto images=h.activeMaterial->images;
    const auto oldHandle=h.activeMaterial->handle;
    h.press(4);
    check(h.activeMaterial->values.roughness==.8f && h.activeMaterial->images==images && !h.materialBaker, "selected scalar did not reuse images");
    check(h.activeMaterial->handle!=oldHandle && h.engine.library.released==1 &&
          !h.engine.library.live.contains(oldHandle) && h.engine.library.live.size()==1 &&
          h.engine.library.live.at(h.activeMaterial->handle).image==images->id,
          "successful publication did not release only the old handle");
    auto revision=h.activeMaterial->revision;
    MaterialEdit scalar; scalar.roughness=.8f; h.edit(scalar);
    check(h.activeMaterial->revision==revision && !h.materialBaker, "identical edit did work");
    h.press(6); auto token=h.desiredBakeRevision; auto oldRecipe=h.desiredMaterial.recipe;
    h.press(3); auto next=h.desiredBakeRevision;
    check(next!=token && h.desiredMaterial.recipe.seed==1 && h.desiredMaterial.recipe.hue==.15f, "rapid edits failed to accumulate");
    h.press(5);
    check(h.desiredBakeRevision==next && h.materialBaker->requests==2, "pending scalar changed bake token");
    h.complete(token,oldRecipe); h.step(0);
    check(h.materialBaker->recycles==1 && h.materialBaker->flight==next,
          "stale flight was not recycled before pending submission");
    h.complete(next,h.desiredMaterial.recipe); h.step(0);
    const auto bound=h.engine.library.live.at(h.activeMaterial->handle);
    check(h.activeMaterial->values.roughness==.85f && bound.roughness==.85f && bound.image==2, "pending scalar not published");

    Harness wetHarness;
    wetHarness.desiredMaterial.recipe.wetness=.5f;
    wetHarness.activeMaterial->values.recipe.wetness=.5f;
    MaterialEdit wet; wet.wetness=0.f;
    check(wet.any(), "zero wetness not recognized"); wetHarness.edit(wet);
    check(wetHarness.desiredMaterial.recipe.wetness==0.f && wetHarness.desiredBakeRevision!=0, "zero wetness edit lost");
    for (float invalid : {-.1f,1.1f,std::numeric_limits<float>::quiet_NaN()}) {
        Harness invalidHarness; const auto desired=invalidHarness.desiredMaterial, selected=invalidHarness.activeMaterial->values;
        MaterialEdit bad; bad.wetness=invalid; invalidHarness.edit(bad);
        check(sameMaterial(desired,invalidHarness.desiredMaterial) && sameMaterial(selected,invalidHarness.activeMaterial->values), "invalid wetness changed state");
    }
    Harness pendingNoop;
    pendingNoop.desiredMaterial.recipe.hue=1.f;
    pendingNoop.activeMaterial->values.recipe.hue=1.f;
    pendingNoop.press(6); const auto pendingToken=pendingNoop.desiredBakeRevision;
    pendingNoop.press(3);
    check(pendingNoop.desiredBakeRevision==pendingToken && pendingNoop.materialBaker->requests==1, "identical pending edit did work");
    Harness refused;
    refused.press(6);
    refused.materialBaker->failRequest=true;
    const auto desired=refused.desiredMaterial, selected=refused.activeMaterial->values;
    const auto unchangedToken=refused.desiredBakeRevision;
    refused.press(3);
    check(sameMaterial(desired,refused.desiredMaterial) && sameMaterial(selected,refused.activeMaterial->values) && refused.desiredBakeRevision==unchangedToken, "request refusal changed state");
}
void publicationFailures() {
    for (int mode=0; mode<3; ++mode) {
        Harness h;
        MaterialEdit scalar;
        scalar.roughness=.3f;
        if (mode==0) h.engine.library.failBinding=true;
        if (mode==1) h.activeMaterial->revision=std::numeric_limits<std::uint64_t>::max();
        if (mode==2) h.temporalRevision=std::numeric_limits<std::uint64_t>::max();
        const auto revision=h.activeMaterial->revision;
        const auto temporal=h.temporalRevision;
        auto* selected=h.activeMaterial.get();
        const auto selectedHandle=selected->handle;
        const auto selectedImage=selected->images->id;
        bool threw=false;
        try { h.edit(scalar); } catch (const std::exception&) { threw=true; }
        check(threw && h.activeMaterial.get()==selected &&
              h.activeMaterial->revision==revision && h.temporalRevision==temporal &&
              h.engine.library.released==static_cast<int>(mode==0) &&
              h.engine.library.live.size()==1 &&
              h.engine.library.live.at(selectedHandle).image==selectedImage,
              "binding failure advanced selection");
    }
}
void retry() {
    for (VkResult code : {VK_ERROR_OUT_OF_HOST_MEMORY,VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
        Harness h;
        MaterialEdit b;
        b.seed=1;
        // Create the baker before the frame so the first Allow can fail.
        h.materialBaker.emplace(h.ctx,nature::MaterialBaker::Config{.extent=kMaterialExtent});
        h.materialBaker->failAllow=code;
        h.materialBaker->failureDuration=.4;
        h.edit(b,2.0);
        check(h.materialBaker->calls.size()==2 &&
              h.materialBaker->calls[0]==nature::MaterialBaker::SubmissionPolicy::Defer &&
              h.materialBaker->calls[1]==nature::MaterialBaker::SubmissionPolicy::Allow &&
              std::abs(h.nextBakeAttemptTime-3.4)<1e-8, "failure deadline or poll order incorrect");
        h.step(3.39);
        check(h.materialBaker->allows==1, "cooldown allowed an early retry");
        h.step(3.4);
        check(h.materialBaker->allows==2, "cooldown prevented deadline retry");
    }
    for (int mode=0; mode<4; ++mode) {
        Harness h;
        h.materialBaker.emplace(h.ctx,nature::MaterialBaker::Config{.extent=kMaterialExtent});
        MaterialEdit b;
        b.seed=1;
        if (mode==0) h.materialBaker->failAllow=VK_ERROR_DEVICE_LOST;
        if (mode==1) h.materialBaker->nonOom=true;
        if (mode==2) h.materialBaker->failDefer=VK_ERROR_OUT_OF_HOST_MEMORY;
        if (mode==3) {
            h.edit(b);
            h.complete(h.desiredBakeRevision,h.desiredMaterial.recipe);
            h.engine.library.failBinding=true;
        }
        bool threw=false;
        try { if (mode==3) h.step(0); else h.edit(b); } catch (const std::exception&) { threw=true; }
        check(threw && h.nextBakeAttemptTime==0, "non-submit-OOM error did not propagate");
    }
}
void timed(std::ostringstream& out, std::ostringstream& err) {
    Harness h; MaterialEdit b; b.seed=4; h.edit(b);
    check(h.timedMaterialPending && h.exitCode()==1 && err.str().find("timed material edit was not published before exit")!=std::string::npos, "pending timed edit did not fail exit");
    h.complete(h.desiredBakeRevision,h.desiredMaterial.recipe); h.step(0);
    check(!h.timedMaterialPending && h.exitCode()==0, "published timed edit stayed pending");
    Harness noop; const auto before=out.str().size();
    MaterialEdit same; same.seed=0; noop.edit(same);
    check(!noop.timedMaterialPending && noop.exitCode()==0 && out.str().substr(before).find("timed material edit already selected")!=std::string::npos, "selected timed no-op failed");
    Harness superseded; b.seed=5; superseded.edit(b); superseded.press(6);
    check(superseded.timedMaterialFailed && superseded.exitCode()==1, "superseded timed edit did not fail exit");
}

std::string sidecar(const Harness& h) {
    std::ifstream in(h.capture+".material.txt");
    check(bool(in), "material sidecar missing");
    return std::string(std::istreambuf_iterator<char>(in),{});
}
std::string field(const std::string& content, const std::string& name) {
    const auto begin=content.find("\n"+name+"=");
    check(begin!=std::string::npos, "material sidecar field missing");
    const auto value=begin+name.size()+2;
    return content.substr(value,content.find('\n',value)-value);
}
void captures() {
    // Manual capture sees A while B is in flight; all key edges advance under the freeze.
    for (float selectedWetness : {.35f, 0.f}) {
        writers={};
        Harness h; h.capturePath();
        h.activeMaterial->values.recipe.wetness=selectedWetness;
        h.desiredMaterial=h.activeMaterial->values;
        h.press(6);
        const auto firstToken=h.desiredBakeRevision;
        const auto firstRecipe=h.desiredMaterial.recipe;
        h.press(8); // A second edit queues B with distinct selected wetness.
        const auto token=h.desiredBakeRevision;
        const auto recipeB=h.desiredMaterial.recipe;
        h.complete(firstToken,firstRecipe); h.step(0);
        check(h.materialBaker->flight==token, "pending capture material was not submitted");
        const auto selected=h.activeMaterial->values;
        const auto selectedRevision=h.activeMaterial->revision;
        const auto selectedTemporal=h.temporalRevision;
        h.keys[GLFW_KEY_SPACE]=true; h.step(1);
        check(h.capturePending && h.loop.attempts==1, "manual capture not accepted");
        h.complete(token,recipeB);
        const auto polls=h.materialBaker->calls.size();
        h.keys[GLFW_KEY_SPACE]=false;
        h.keys[GLFW_KEY_R]=true; h.keys[4]=true;
        h.step(2);
        check(h.materialBaker->calls.size()==polls && h.activeMaterial->revision==selectedRevision &&
              h.materialBaker->completion.has_value(), "capture harvested or published while pending");
        check(h.engine.reloads==0 && h.activeMaterial->values.roughness==.85f,
              "capture allowed reload or edit");
        h.keys[GLFW_KEY_SPACE]=true; h.step(3);
        check(h.loop.attempts==1, "capture overlap reached endpoint");
        // The callback's by-value snapshot must survive ambient state changes.
        h.desiredMaterial.recipe.wetness=.9f;
        h.engine.meshIdentity=99; h.temporalRevision=77; h.objectIdentities=999;
        h.loop.deliver(vk::CaptureStatus::Completed,123);
        check(!h.capturePending && !h.captureFailed && writers.image==1 && writers.mesh==1 && writers.temporal==1 &&
              writers.meshValue==17 && writers.enabled && writers.epoch==1 && writers.identities==19 &&
              writers.temporalRevision==selectedTemporal && writers.submission==123,
              "capture callback did not preserve identities");
        const auto content=sidecar(h);
        check(std::stof(field(content,"wetness"))==selectedWetness &&
              (selectedWetness!=0.f || field(content,"wetness")=="0"),
              "capture sidecar did not preserve selected wetness");
        check(content.find("seed=0\n")!=std::string::npos &&
              content.find("revision="+std::to_string(selectedRevision)+"\n")!=std::string::npos &&
              content.find("submission=123\n")!=std::string::npos,
              "capture sidecar identity mismatch");
        check(std::stoul(field(content,"generator_version"))==selected.recipe.generatorVersion &&
              std::stoul(field(content,"extent"))==kMaterialExtent &&
              std::stof(field(content,"tile_meters"))==selected.recipe.tileMeters &&
              std::stof(field(content,"grain_meters"))==selected.recipe.grainMeters &&
              std::stof(field(content,"hue"))==selected.recipe.hue &&
              std::stof(field(content,"roughness_factor"))==selected.roughness,
              "capture sidecar material values mismatch");
        h.desiredMaterial.recipe=recipeB;
        h.step(4); // All three keys remain down: no phantom edges.
        check(h.engine.reloads==0 && h.loop.attempts==1 && h.activeMaterial->values.roughness==.85f &&
              h.activeMaterial->values.recipe==recipeB, "held key became phantom edit or capture");
        h.keys[GLFW_KEY_SPACE]=false; h.keys[GLFW_KEY_R]=false; h.keys[4]=false; h.step(5);
        h.press(4,6);
        check(h.activeMaterial->values.roughness==.8f, "editing did not resume after capture");
        h.keys[GLFW_KEY_SPACE]=true; h.step(7);
        check(h.capturePending && h.loop.attempts==2, "subsequent capture not accepted");
        h.loop.deliver(vk::CaptureStatus::Completed,124);
        check(!h.capturePending && h.loop.attempts==2, "subsequent callback ownership failed");
    }
    // Automatic capture waits for selection, but does not wait for a future timed edit.
    Harness automatic; automatic.capturePath();
    automatic.press(6); automatic.captureAt=0;
    automatic.step(1);
    check(!automatic.capturePending && automatic.loop.attempts==0, "automatic capture admitted pending material");
    automatic.complete(automatic.desiredBakeRevision,automatic.desiredMaterial.recipe);
    automatic.step(2);
    check(automatic.capturePending && automatic.requested, "automatic capture did not start after publication");
    automatic.loop.deliver(vk::CaptureStatus::Completed,200);
    Harness future; future.capturePath();
    future.captureAt=0; future.materialEditAt=10; future.timedMaterial.seed=3;
    future.step(1);
    check(future.capturePending && future.requested && !future.timedMaterialAttempted,
          "future edit blocked automatic capture");
    future.loop.deliver(vk::CaptureStatus::Completed,201);
    check(sidecar(future).find("wetness=0\n")!=std::string::npos, "default dry wetness missing");

    Harness due; due.capturePath(); due.captureAt=0;
    due.materialEditAt=1; due.timedMaterial.seed=4; due.reloadAt=1;
    due.step(0); due.step(1);
    check(!due.timedMaterialAttempted && !due.timedReloadAttempted && due.engine.reloads==0,
          "capture allowed due timed work");
    due.loop.deliver(vk::CaptureStatus::Completed,202);
    due.step(2);
    check(due.timedMaterialAttempted && due.timedReloadAttempted && due.engine.reloads==1 &&
          due.desiredMaterial.recipe.seed==4, "timed work did not resume after capture");
    Harness rejected; rejected.capturePath(); rejected.loop.reject=true;
    rejected.keys[GLFW_KEY_SPACE]=true; rejected.step(0);
    check(!rejected.capturePending && !rejected.loop.pending && !rejected.captureFailed,
          "rejected capture froze editor or retained callback");
    rejected.press(4,1);
    check(rejected.activeMaterial->values.roughness==.8f, "rejected capture blocked editing");
    for (int failure=0; failure<5; ++failure) {
        writers={}; Harness failed; failed.capturePath(); failed.captureAt=0;
        failed.step(0);
        check(failed.requested && failed.capturePending, "automatic failure setup did not request capture");
        if (failure==1) writers.failImage=true;
        if (failure==4) writers.throwImage=true;
        if (failure==2) writers.failMesh=true;
        if (failure==3) writers.failTemporal=true;
        failed.loop.deliver(failure==0 ? vk::CaptureStatus::Failed : vk::CaptureStatus::Completed,300);
        check(!failed.capturePending && failed.captureFailed && failed.exitCode()==1,
              "failed capture did not release freeze and fail exit");
        failed.keys[GLFW_KEY_SPACE]=false; failed.step(1);
        failed.press(4,2);
        check(failed.activeMaterial->values.roughness==.8f, "failed capture blocked later editing");
    }
}

struct StreamCapture {
    std::ostringstream out, err;
    std::streambuf* oldOut=std::cout.rdbuf(out.rdbuf());
    std::streambuf* oldErr=std::cerr.rdbuf(err.rdbuf());
    ~StreamCapture() { std::cout.rdbuf(oldOut); std::cerr.rdbuf(oldErr); }
};
int main() {
    try {
        StreamCapture logs;
        replayAndGuards(); edits(); publicationFailures(); retry(); timed(logs.out,logs.err); captures();
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

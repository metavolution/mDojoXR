// Execute the actual demo live block with CPU recipe code and controlled
// baker/publication endpoints. No renderer, Vulkan, or GPU is executed.
#include "DemoOptions.h"
#include "mgfx/vk/Common.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <new>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef MGFX_TEST_WEAR_VALIDATION_COUNTER
namespace mgfx::nature { extern unsigned testWearValidationCount; }
#endif
namespace nature = mgfx::nature;
namespace pbr { struct Material { float roughness = 1.0f; }; }
// The extracted production draw loop records its transform calls here. These
// values deliberately model only the translation and rotation it uses.
namespace math {
struct vec3 {
    float x = 0.0f, y = 0.0f, z = 0.0f;
    vec3() = default;
    vec3(float xValue, float yValue, float zValue) : x(xValue), y(yValue), z(zValue) {}
};
struct mat4 {
    explicit mat4(float) {}
    vec3 translation{};
    vec3 axis{};
    float angle = 0.0f;
    unsigned rotationCalls = 0;
};
}
namespace glm {
inline math::mat4 translate(math::mat4 model, const math::vec3& value) {
    model.translation = value;
    return model;
}
inline math::mat4 rotate(math::mat4 model, float angle, const math::vec3& axis) {
    model.angle = angle;
    model.axis = axis;
    ++model.rotationCalls;
    return model;
}
}
struct TestImages { int id = 0; };
namespace vk = mgfx::vk;
namespace mgfx::nature {
struct MaterialBaker {
    struct Config { std::uint32_t extent = 512; std::uint64_t maxPayloadBytes = 64ull * 1024 * 1024; };
    enum class SubmissionPolicy { Allow, Defer };
    struct Generation { std::shared_ptr<TestImages> images; std::uint64_t revision = 0; };
};
int materialBindings(const TestImages& images) { return images.id; }
}
namespace {
#include "nature_material_constants.inc"
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
using Generation = nature::MaterialBaker::Generation;
using material_authoring::WetnessResponseMode;
using material_authoring::CyclePlayback;
struct SinkContext { double* clock; std::vector<std::string>* events; unsigned* constructions;
    std::uint32_t* extent; std::uint64_t* budget; };
struct BakerSink {
    BakerSink(SinkContext& context, const nature::MaterialBaker::Config& config)
        : clock(context.clock), events(context.events) {
        *context.extent = config.extent;
        *context.budget = config.maxPayloadBytes;
        ++*context.constructions;
    }
    unsigned attempts = 0, polls = 0, allowPolls = 0, recycled = 0, submitAttempts = 0;
    mutable unsigned statusCalls = 0;
    bool failNext = false;
    bool requestOom = false;
    bool inFlight = false;
    double* clock = nullptr;
    double submitDelay = 0.0;
    VkResult nextSubmitError = VK_SUCCESS;
    bool nextSubmitBadAlloc = false, nextHarvestError = false;
    std::uint64_t requestedRevision = 0, inFlightRevision = 0, completedRevision = 0;
    std::uint64_t submittedBakes = 0;
    std::vector<nature::SurfaceMaterialRecipe> requests;
    std::vector<nature::SurfaceMaterialRecipe> submissions;
    std::optional<nature::SurfaceMaterialRecipe> pending;
    std::vector<nature::MaterialBaker::SubmissionPolicy> policies;
    std::optional<Generation> ready;
    std::vector<int> recycledIds;
    std::vector<std::string>* events = nullptr;
    void requestIfChanged(const nature::SurfaceMaterialRecipe& recipe) {
        ++attempts;
        if (requestOom) throw vk::VulkanError("controlled request OOM", VK_ERROR_OUT_OF_HOST_MEMORY);
        if (failNext) { failNext = false; throw std::runtime_error("controlled request failure"); }
        // Record every call so duplicate host requests remain observable.
        requests.push_back(recipe);
        pending = recipe;
        ++requestedRevision;
    }
    struct Status {
        std::uint64_t submittedBakes, requestedRevision, inFlightRevision, completedRevision;
    };
    Status status() const { ++statusCalls; return {submittedBakes, requestedRevision, inFlightRevision, completedRevision}; }
    std::optional<Generation> poll(nature::MaterialBaker::SubmissionPolicy policy =
                                   nature::MaterialBaker::SubmissionPolicy::Allow) {
        policies.push_back(policy);
        if (policy == nature::MaterialBaker::SubmissionPolicy::Defer) {
            ++polls;
            if (nextHarvestError && inFlight) { nextHarvestError = false; throw vk::VulkanError("controlled harvest failure", VK_ERROR_OUT_OF_DEVICE_MEMORY); }
        } else ++allowPolls;
        auto completed = std::exchange(ready, std::nullopt);
        if (completed) {
            if (events) events->push_back("harvest");
            inFlight = false;
            inFlightRevision = 0;
            completedRevision = completed->revision;
        }
        if (policy == nature::MaterialBaker::SubmissionPolicy::Allow && !inFlight && pending) {
            ++submitAttempts;
            if (events) events->push_back("submit");
            if (clock) *clock += submitDelay;
            if (nextSubmitBadAlloc) { nextSubmitBadAlloc = false; throw std::bad_alloc(); }
            if (nextSubmitError != VK_SUCCESS) throw vk::VulkanError("controlled submission failure", std::exchange(nextSubmitError, VK_SUCCESS));
            submissions.push_back(*pending);
            pending.reset();
            inFlight = true;
            inFlightRevision = requestedRevision;
            ++submittedBakes;
        }
        return completed;
    }
    void recycle(std::shared_ptr<TestImages> images) {
        check(static_cast<bool>(images), "recycle received no generation");
        if (events) events->push_back("recycle");
        ++recycled;
        recycledIds.push_back(images->id);
    }
};
struct LibrarySink {
    unsigned scalarUpdates = 0;
    bool failNextBinding = false;
    bool bindingOom = false;
    std::vector<int> bindingIds;
    std::vector<float> roughness;
    std::vector<std::string>* events = nullptr;
    void updateMaterialImageBindings(int handle, int id) {
        check(handle == 33, "publication targeted wrong material");
        if (bindingOom) throw vk::VulkanError("controlled binding OOM", VK_ERROR_OUT_OF_DEVICE_MEMORY);
        if (failNextBinding) { failNextBinding = false; throw std::runtime_error("controlled publication failure"); }
        if (events) events->push_back("publish");
        bindingIds.push_back(id);
    }
    void updateMaterial(int handle, const pbr::Material& material) {
        check(handle == 33, "scalar update targeted wrong material");
        ++scalarUpdates;
        roughness.push_back(material.roughness);
    }
};
struct EngineSink {
    LibrarySink library;
    LibrarySink* materials() { return &library; }
};
struct MaterialSlot { int handle = 0; };
struct DrawRecord { int mesh; int material; math::mat4 pose; };
struct DrawSink {
    std::vector<DrawRecord> records;
    void draw(int mesh, int material, const math::mat4& pose) {
        records.push_back({mesh, material, pose});
    }
};
struct Harness {
    material_authoring::BakeOptions bakeOptions{};
    bool live = true, wear = false, transition = false, sequence = false, easedSequence = false, smootherSequence = false, wetCycle = false;
    WetnessResponseMode wetnessResponse = WetnessResponseMode::None;
    material_authoring::WetnessBands wetnessBands;
    material_authoring::FramePolicy framePolicy{};
    double bakeHz = 10.0;
    double submitHz = 0.0;
    double morphSeconds = 0.0;
    double distanceSequenceMeters = 0.0;
    double pingPongDistanceMeters = 0.0;
    std::optional<double> cycleSeconds{};
    CyclePlayback cyclePlayback = CyclePlayback::Forward;
    nature::SurfaceMaterialRecipe liveRecipe{};
    nature::SurfaceMaterialRecipe transitionRecipe{};
    std::optional<material_authoring::PreparedSampler> sampler;
    bool samplerPrepared = false;
    unsigned curvePreparations = 0;
    nature::SurfaceMaterialRecipe desiredRecipe{};
    nature::MaterialWearProfile wearProfile{1.0, 4};
    double lastRecipeTime = -1.0;
    double lastSubmissionTime = -1.0;
#include "nature_material_retry_state.inc"
    double clock = 0.0;
    float lastPathZ = 0.0f;
    std::optional<BakerSink> baker;
    unsigned bakerConstructions = 0;
    std::uint32_t bakerExtent = 0;
    std::uint64_t bakerBudget = 0;
    bool bakerPrepared = false;
    EngineSink engine;
    std::array<MaterialSlot, 4> materials{};
    std::uint64_t published = 0;
    std::vector<std::string> events;

    Harness() {
        engine.library.events = &events;
        materials[3].handle = 33;
        liveRecipe.family = nature::MaterialFamily::Bark;
        liveRecipe.seed = 17;
        liveRecipe.corrosion = 0.25f;
        transitionRecipe = material_authoring::makeTransitionRecipe(liveRecipe);
        desiredRecipe = liveRecipe;
    }
    void prepareBaker() {
        if (bakerPrepared) return;
        SinkContext context{&clock, &events, &bakerConstructions, &bakerExtent, &bakerBudget};
#include "nature_material_baker_setup.inc"
        bakerPrepared = true;
    }
    void step(double t) {
        prepareBaker();
        check(t >= clock, "test clock moved backwards");
        clock = t;
        if (!samplerPrepared) {
            const material_authoring::DemoOptions options{.live = live, .sampler = {
                .wear = wear, .transition = transition, .sequence = sequence,
                .easedSequence = easedSequence, .smootherSequence = smootherSequence,
                .wetCycle = wetCycle, .wetnessResponse = wetnessResponse,
                .morphSeconds = morphSeconds, .distanceSequenceMeters = distanceSequenceMeters,
                .pingPongDistanceMeters = pingPongDistanceMeters, .cycleSeconds = cycleSeconds,
                .cyclePlayback = cyclePlayback, .wetnessBands = wetnessBands}};
#include "nature_material_sampler_setup.inc"
            samplerPrepared = true;
            ++curvePreparations;
        }
#include "nature_material_publication.inc"
#include "nature_material_bake_time.inc"
#include "nature_material_path.inc"
        lastPathZ = pathZ;
#include "nature_material_live_block.inc"
    }
    std::vector<DrawRecord> drawPoses() {
        DrawSink draw;
        const float pathZ = lastPathZ;
        const int sphere = 1;
#include "nature_material_draw.inc"
        return draw.records;
    }
    double submissionTime() const { return clock; }
    void complete(int id) {
        if (!baker->inFlight || baker->inFlightRevision == 0)
            throw std::runtime_error("test completion requires in-flight work: " + std::to_string(id));
        check(!baker->ready, "test attempted to overwrite an unharvested completion");
        baker->ready = Generation{std::make_shared<TestImages>(TestImages{id}),
                                 baker->inFlightRevision};
    }
};

void sameTickAndPolling() {
    Harness h;
    h.step(0.0);
    h.complete(1);
    h.step(0.01);
    h.step(0.02);
    check(h.baker->requests.size() == 1 && h.baker->attempts == 1,
          "same cadence tick repeated recipe request");
    check(h.baker->polls == 3 && h.published == 1 && h.baker->recycled == 1 &&
          h.engine.library.bindingIds == std::vector<int>{1} && h.baker->recycledIds == std::vector<int>{1},
          "same-tick polling failed to publish and recycle exactly once");
    check(h.engine.library.scalarUpdates == 3 &&
          h.engine.library.roughness[0] != h.engine.library.roughness[1],
          "default scalar animation did not update every frame");
    check(h.baker->statusCalls > 0 && h.lastSubmissionTime == -1.0,
          "unlimited mode advanced its submission clock");
    h.step(0.1);
    check(h.baker->requests.size() == 2 && h.baker->polls == 4 && h.engine.library.scalarUpdates == 4,
          "next cadence tick failed to request or continue frame work");
}
void submissionBudget() {
    using Policy = nature::MaterialBaker::SubmissionPolicy;
    Harness h; h.submitHz = 2.0;
    // An allowed idle poll must not consume the first submission slot.
    h.lastRecipeTime = 0.0;
    h.step(0.0);
    check(h.baker->policies.back() == Policy::Defer && h.baker->submittedBakes == 0 &&
          h.lastSubmissionTime == -1.0, "idle poll consumed a submission slot");
    h.step(0.11);
    check(h.baker->submittedBakes == 1 && h.lastSubmissionTime == 0.11,
          "first eligible request did not submit");
    h.complete(21);
    h.step(0.21);
    check(h.baker->policies.back() == Policy::Defer && h.published == 1 &&
          h.baker->recycledIds == std::vector<int>{21} && h.baker->pending &&
          h.baker->submittedBakes == 1 && h.lastSubmissionTime == 0.11,
          "deferred poll did not harvest without submitting");
    h.step(0.31); h.step(0.41);
    check(h.baker->submittedBakes == 1 && h.baker->pending &&
          *h.baker->pending == h.baker->requests.back(), "pending recipe did not coalesce");
    h.step(0.62);
    check(h.baker->policies.back() == Policy::Allow && h.baker->submittedBakes == 2 &&
          h.baker->submissions.back() == h.baker->requests.back() && h.lastSubmissionTime == 0.62,
          "next slot did not submit latest pending recipe");
    // An allowed poll while work is still in flight is not a submission.
    h.step(1.21);
    check(h.baker->policies.back() == Policy::Defer && h.baker->submittedBakes == 2 &&
          h.lastSubmissionTime == 0.62, "in-flight poll consumed a submission slot");
    h.complete(22);
    h.engine.library.failNextBinding = true;
    try { h.step(1.22); throw std::runtime_error("publication failure was lost"); }
    catch (const std::runtime_error& e) {
        check(std::string_view(e.what()) == "controlled publication failure", "wrong publication exception");
    }
    check(h.baker->submittedBakes == 2 && h.lastSubmissionTime == 0.62 && h.baker->recycled == 1 && h.published == 1,
          "publication failure did not stop before submission or recycling");
    h.step(1.23);
    check(h.baker->policies.back() == Policy::Allow && h.baker->submittedBakes == 3,
          "later frame did not submit outstanding work");
}
void saturatedWearWithSubmissionBudget() {
    using Policy = nature::MaterialBaker::SubmissionPolicy;
    Harness h; h.wear = true; h.submitHz = 2.0;
    h.step(0.0); h.step(1.0); h.step(2.0);
    check(h.desiredRecipe.corrosion == 1.0f, "budgeted wear failed to saturate");
    h.complete(31); h.step(2.01);
    const auto requests = h.baker->attempts;
    h.complete(32); h.step(2.1);
    check(h.baker->attempts == requests && h.baker->policies.back() == Policy::Defer &&
          h.baker->polls == 5 && h.published == 2 && h.baker->recycled == 2 &&
          h.engine.library.bindingIds == std::vector<int>({31, 32}),
          "saturated deferred wear failed to harvest");
}
void submissionDurationCounts() {
    using Policy = nature::MaterialBaker::SubmissionPolicy;
    Harness h; h.submitHz = 2.0; h.prepareBaker(); h.baker->submitDelay = 0.25;
    h.step(0.0);
    check(h.baker->submittedBakes == 1 && h.lastSubmissionTime == 0.25,
          "slow submission used frame-start timestamp");
    h.complete(41);
    h.step(0.5);
    check(h.baker->policies.back() == Policy::Defer && h.baker->submittedBakes == 1 &&
          h.published == 1, "submission budget expired before recording finished");
    h.step(0.75);
    check(h.baker->policies.back() == Policy::Allow && h.baker->submittedBakes == 2 &&
          h.lastSubmissionTime == 1.0, "submission budget did not reopen after recording interval");
}
void authoredTargetValues() {
    Harness h;
    auto expected = h.liveRecipe;
    expected.hue = 0.65f;
    expected.grainMeters = expected.tileMeters * 0.125f;
    expected.brickAspect = 4.0f;
    expected.petrify = 1.0f;
    expected.corrosion = 0.85f;
    expected.damageUvX = 0.75f;
    expected.damageUvY = 0.25f;
    check(h.transitionRecipe == expected, "authored target values differ");
}
void transitionCadenceAndMidpoint() {
    Harness h; h.transition = true;
    // At the sampled tick 3.6, the cosine blend lies strictly between 16/32
    // and 17/32. Downward quantization therefore selects exactly one half.
    h.step(3.61);
    check(h.baker->requests.size() == 1 && h.baker->attempts == 1,
          "transition did not request its sampled recipe");
    const auto& actual = h.baker->requests[0];
    const auto& base = h.liveRecipe;
    const auto& target = h.transitionRecipe;
    const auto midpoint = [](float a, float b) { return a + (b - a) * 0.5f; };
    const auto near = [](float a, float b) { return std::abs(a - b) < 1.0e-6f; };
    check(actual.generatorVersion == base.generatorVersion && actual.family == base.family &&
          actual.seed == base.seed &&
          near(actual.tileMeters, midpoint(base.tileMeters, target.tileMeters)) &&
          near(actual.grainMeters, midpoint(base.grainMeters, target.grainMeters)) &&
          near(actual.hue, midpoint(base.hue, target.hue)) &&
          near(actual.brickAspect, midpoint(base.brickAspect, target.brickAspect)) &&
          near(actual.petrify, midpoint(base.petrify, target.petrify)) &&
          near(actual.corrosion, midpoint(base.corrosion, target.corrosion)) &&
          near(actual.damageUvX, midpoint(base.damageUvX, target.damageUvX)) &&
          near(actual.damageUvY, midpoint(base.damageUvY, target.damageUvY)) &&
          h.desiredRecipe == actual,
          "transition quantized midpoint differs");
    h.complete(11);
    h.step(3.62);
    h.step(3.63);
    check(h.baker->requests.size() == 1 && h.baker->attempts == 1 &&
          h.baker->polls == 3 && h.published == 1 && h.baker->recycled == 1 &&
          h.engine.library.bindingIds == std::vector<int>{11} &&
          h.baker->recycledIds == std::vector<int>{11},
          "transition same-tick request or frame publication differs");
    h.step(3.71);
    h.complete(12);
    h.step(3.72);
    check(h.baker->requests.size() == 2 && h.baker->attempts == 2 &&
          h.baker->polls == 5 && h.published == 2 && h.baker->recycled == 2 &&
          h.engine.library.bindingIds == std::vector<int>({11, 12}) &&
          h.baker->recycledIds == std::vector<int>({11, 12}) &&
          h.engine.library.scalarUpdates == 5 &&
          h.engine.library.roughness[0] != h.engine.library.roughness[1],
          "transition next-tick request or per-frame work differs");
    h.step(7.0);
    check(h.desiredRecipe == target, "transition hold did not reach exact target");
    const auto attempts = h.baker->attempts;
    h.complete(13);
    h.step(7.01);
    check(h.baker->attempts == attempts && h.published == 3 && h.baker->recycled == 3 &&
          h.engine.library.bindingIds.back() == 13,
          "transition endpoint hold lost completion or repeated same-tick request");
    h.step(14.0);
    check(h.desiredRecipe == base, "transition failed to return to original recipe");
}
void saturationAndLateCompletion() {
    Harness h; h.wear = true;
    // Isolate the post-saturation guard from the independent initial-recipe guard.
    h.lastRecipeTime = 0.0;
    h.step(0.0);
    h.step(1.0);
    h.step(2.0);
    check(h.desiredRecipe.corrosion == 1.0f && h.baker->requests.size() == 2,
          "wear did not request saturation at full distance");
    const auto requests = h.baker->requests.size();
    const double lastTick = h.lastRecipeTime;
    h.complete(7);
    h.step(2.1);
    h.step(2.2);
    check(h.baker->requests.size() == requests && h.lastRecipeTime == lastTick,
          "saturated wear continued recipe requests");
    check(h.baker->polls == 5 && h.published == 1 && h.baker->recycled == 1 &&
          h.engine.library.bindingIds == std::vector<int>{7} && h.baker->recycledIds == std::vector<int>{7},
          "saturated wear lost a late completed generation");
    check(h.engine.library.scalarUpdates == 0, "wear path unexpectedly animated roughness");
}
void authoredSequence() {
    Harness h; h.sequence = true;
    h.step(0.0);
    check(h.desiredRecipe == h.liveRecipe, "sequence start differs");
    h.step(0.01);
    check(h.baker->attempts == 0 && h.baker->submittedBakes == 0,
          "sequence cold-published recipe was rebaked");
    h.step(3.0); // 0.15 normalized progress: halfway to the stone stop.
    check(std::abs(h.desiredRecipe.petrify - 0.5f) < 1e-6f &&
          std::abs(h.desiredRecipe.hue - 0.25f) < 1e-6f &&
          h.desiredRecipe.corrosion == h.liveRecipe.corrosion,
          "sequence midpoint differs from authored stone transition");
    h.complete(51); h.step(3.01);
    h.step(6.0);
    const auto stone = h.desiredRecipe;
    check(stone.petrify == 1.0f && stone.hue == 0.4f &&
          stone.corrosion == h.liveRecipe.corrosion, "sequence stone stop differs");
    h.step(8.0);
    check(h.desiredRecipe == stone, "sequence hold changed recipe");
    const auto attempts = h.baker->attempts;
    h.complete(52); h.step(8.01);
    check(h.baker->attempts == attempts && h.published == 2 && h.baker->recycled == 2 &&
          h.engine.library.bindingIds == std::vector<int>({51, 52}) && h.baker->polls == 7 &&
          h.engine.library.scalarUpdates == 7,
          "sequence hold interrupted polling, publication or scalar work");
    h.step(10.0);
    check(h.desiredRecipe == stone, "sequence hold endpoint differs");
    h.step(16.0);
    check(h.desiredRecipe == h.transitionRecipe, "sequence weathered stop differs");
    h.step(20.0);
    check(h.desiredRecipe == h.liveRecipe, "sequence loop did not return to base");
    Harness frozen; frozen.sequence = true; frozen.live = false;
    frozen.step(3.0);
    check(!frozen.baker && frozen.bakerConstructions == 0 &&
          frozen.engine.library.scalarUpdates == 0, "static sequence performed live work");
}
void wetCycle() {
    Harness h; h.wetCycle = true; h.submitHz = 0.1; h.bakeHz = 20.0;
    h.step(0.0); h.step(0.01);
    check(h.desiredRecipe == h.liveRecipe && h.liveRecipe.wetness == 0.0f &&
          h.baker->attempts == 0 && h.baker->submittedBakes == 0 && h.curvePreparations == 1,
          "wet cycle cold dry recipe was rebaked");
    h.step(1.75);
    auto quarter = h.liveRecipe; quarter.wetness = 5.0f / 32.0f;
    check(h.desiredRecipe == quarter, "wet cycle quarter differs from smoothstep");
    check(h.baker->submittedBakes == 1, "wet cycle first request did not submit");
    h.step(7.0);
    auto wet = h.liveRecipe; wet.wetness = 1.0f;
    check(h.desiredRecipe == wet && h.baker->pending && *h.baker->pending == wet &&
          h.baker->submittedBakes == 1, "wet cycle wet stop or submission budget differs");
    h.complete(71); h.step(8.0);
    check(h.desiredRecipe == wet && h.published == 1 && h.baker->recycled == 1 &&
          h.baker->submittedBakes == 1 && h.baker->pending && *h.baker->pending == wet &&
          h.events == std::vector<std::string>({"submit", "harvest", "publish", "recycle"}),
          "wet cycle hold did not harvest under submission budget");
    const auto attempts = h.baker->attempts;
    h.step(10.5); h.step(13.0);
    check(h.desiredRecipe == wet && h.baker->attempts == attempts &&
          h.baker->submittedBakes == 2 && h.baker->submissions.back() == wet,
          "wet cycle hold requested another recipe or missed budget");
    h.step(17.5);
    auto halfway = h.liveRecipe; halfway.wetness = 10.0f / 32.0f;
    check(h.desiredRecipe == halfway && h.baker->pending && *h.baker->pending == halfway,
          "wet cycle return differs from smoothstep");
    h.complete(72); h.step(20.0);
    check(h.desiredRecipe == h.liveRecipe && h.published == 2 && h.baker->recycled == 2 &&
          h.baker->submittedBakes == 2 && h.baker->pending && *h.baker->pending == h.liveRecipe &&
          h.engine.library.scalarUpdates == 0 && h.curvePreparations == 1 &&
          h.events == std::vector<std::string>({"submit", "harvest", "publish", "recycle",
                                                "submit", "harvest", "publish", "recycle"}),
          "wet cycle dry wrap interrupted harvesting or budget");
    Harness frozen; frozen.wetCycle = true; frozen.live = false;
    frozen.step(1.75);
    check(!frozen.baker && !frozen.sampler && frozen.bakerConstructions == 0 &&
          frozen.engine.library.scalarUpdates == 0, "static wet cycle performed live work");
}
void responseContinuousState() {
    Harness fine; fine.wetnessResponse = WetnessResponseMode::Constant; fine.bakeHz = 20.0;
    nature::PreparedMaterialWetness reference(fine.liveRecipe, nature::MaterialWetnessResponseProfile{});
    for (int i = 0; i <= 20; ++i) fine.step(i * 0.05);
    check(fine.desiredRecipe == reference.sample(0.5), "response lost continuous state");
}
void wetResponseMode() {
    Harness h; h.wetnessResponse = WetnessResponseMode::Constant; h.submitHz = 0.1; h.bakeHz = 20.0;
    nature::PreparedMaterialWetness reference(h.liveRecipe, nature::MaterialWetnessResponseProfile{});
    const auto expected = [&](double state) { return reference.sample(state); };
    h.step(0.0);
    check(h.sampler && h.baker->attempts == 0 && h.desiredRecipe == h.liveRecipe,
          "response cold dry recipe or prepared mode differs");
    h.step(0.25);
    check(h.desiredRecipe == expected(1.0 - std::exp2(-0.25)) && h.baker->submittedBakes == 1,
          "response quarter recipe differs");
    h.complete(81); h.step(0.5);
    check(h.published == 1 && h.baker->recycled == 1 && h.baker->submittedBakes == 1 &&
          h.baker->pending && *h.baker->pending == h.desiredRecipe &&
          h.engine.library.bindingIds == std::vector<int>{81},
          "response failed to harvest or coalesce under budget");
    h.step(1.0);
    check(h.desiredRecipe == expected(0.5), "response wetting half-life differs");
    h.step(7.0); h.step(8.0);
    const double dryStart = 255.0 / 256.0;
    check(h.desiredRecipe == expected(dryStart), "response wet pulse endpoint differs");
    h.step(12.0);
    const double dryHalf = dryStart * 0.5;
    check(h.desiredRecipe == expected(dryHalf) && h.baker->submittedBakes == 2 &&
          h.baker->submissions.back() == h.desiredRecipe,
          "response drying half-life or submission budget differs");
    Harness sparse; sparse.wetnessResponse = WetnessResponseMode::Constant;
    sparse.step(0.0); sparse.step(8.0);
    check(sparse.desiredRecipe == expected(dryStart), "sparse wet pulse differs from chunked integration");
    Harness crossing; crossing.wetnessResponse = WetnessResponseMode::Constant;
    crossing.step(0.0); crossing.step(12.0);
    check(crossing.desiredRecipe == expected(dryHalf) && crossing.desiredRecipe == h.desiredRecipe,
          "sparse switch crossing differs from chunked integration");
    h.step(20.0);
    check(h.desiredRecipe == expected(dryHalf * 0.25), "response reset or stopped drying beyond twenty seconds");
    h.step(24.0);
    check(h.desiredRecipe == expected(dryHalf * 0.125), "response did not continue drying beyond twenty seconds");
    check(h.engine.library.scalarUpdates == 0, "response changed fixed roughness scalar");
    Harness frozen; frozen.wetnessResponse = WetnessResponseMode::Constant; frozen.live = false;
    frozen.step(0.0); frozen.step(1.0);
    check(!frozen.sampler && !frozen.baker && frozen.desiredRecipe == frozen.liveRecipe &&
          frozen.engine.library.scalarUpdates == 0,
          "static response constructed live helpers or performed live work");
}
void curvedWetResponseMode() {
    Harness h;
    h.wetnessResponse = WetnessResponseMode::Curved;
    h.bakeHz = 20.0;
    h.submitHz = 0.1;
    h.step(0.0);
    check(h.desiredRecipe.wetness == 0.0f && h.baker->attempts == 0,
          "curved response rebaked the cold dry recipe");
    h.step(1.0);
    check(h.desiredRecipe.wetness == 0.5f, "curved response initial absorption differs");
    h.complete(91);
    h.step(3.0);
    check(h.desiredRecipe.wetness == 0.75f && h.published == 1 &&
          h.baker->submittedBakes == 1 && h.baker->pending &&
          h.engine.library.bindingIds == std::vector<int>{91},
          "curved response did not preserve saturation or async budget");
    h.step(8.0);
    const double wet = 1.0 - 0.5 * std::exp2(-3.5);
    h.step(12.0);
    // Upper-band drying reaches .5 at 4*log2(wet/.5), then the
    // lower band decays with a two-second half-life.
    const double lowerTime = 4.0 - 4.0 * std::log2(wet / 0.5);
    const double dry = 0.5 * std::exp2(-lowerTime / 2.0);
    const float expected = static_cast<float>(std::floor(dry * 32.0) / 32.0);
    check(h.desiredRecipe.wetness == expected && h.engine.library.scalarUpdates == 0,
          "curved response drying differs");
    Harness sparse;
    sparse.wetnessResponse = WetnessResponseMode::Curved;
    sparse.step(0.0); sparse.step(12.0);
    check(sparse.desiredRecipe.wetness == expected,
          "curved response lost a crossed wet/dry interval");
    Harness frozen;
    frozen.wetnessResponse = WetnessResponseMode::Curved;
    frozen.live = false;
    frozen.step(1.0);
    check(!frozen.sampler && !frozen.baker && frozen.desiredRecipe == frozen.liveRecipe,
          "static curved response performed live work");
}
void customWetResponseMode() {
    Harness h;
    h.wetnessResponse = WetnessResponseMode::Curved;
    h.wetnessBands.append("0.5,2,1");
    h.wetnessBands.append("1,4,2");
    h.wetnessBands.validate();
    h.submitHz = 0.1;
    h.step(0.0);
    h.step(2.0);
    check(h.desiredRecipe.wetness == 0.5f,
          "custom wet response rates did not reach the caller");
    h.complete(92);
    h.step(6.0);
    check(h.desiredRecipe.wetness == 0.75f && h.published == 1 &&
          h.baker->submittedBakes == 1 && h.baker->pending &&
          h.engine.library.bindingIds == std::vector<int>{92},
          "custom wet response lost saturation or async budget");
    h.step(12.0);
    const double wet = 1.0 - 0.5 * std::exp2(-1.5);
    const double dryTime = 4.0 - 2.0 * std::log2(wet / 0.5);
    const double dry = 0.5 * std::exp2(-dryTime);
    const float expected = static_cast<float>(std::floor(dry * 32.0) / 32.0);
    check(h.desiredRecipe.wetness == expected && h.engine.library.scalarUpdates == 0,
          "custom wet response drying rates differ");
    Harness sparse;
    sparse.wetnessResponse = WetnessResponseMode::Curved;
    sparse.wetnessBands = h.wetnessBands;
    sparse.step(0.0); sparse.step(12.0);
    check(sparse.desiredRecipe.wetness == expected, "custom wet response lost crossed intervals");
    Harness frozen;
    frozen.wetnessResponse = WetnessResponseMode::Curved;
    frozen.wetnessBands = h.wetnessBands;
    frozen.live = false;
    frozen.step(1.0);
    check(!frozen.sampler && !frozen.baker && frozen.desiredRecipe == frozen.liveRecipe,
          "static custom response constructed live owners");
}
void easedSequence(bool smoother = false) {
    Harness h; h.easedSequence = !smoother; h.smootherSequence = smoother; h.submitHz = 0.1;
    h.step(0.0); h.step(0.01);
    check(h.desiredRecipe == h.liveRecipe && h.baker->attempts == 0 &&
          h.baker->submittedBakes == 0, "eased sequence cold recipe was rebaked");
    h.step(1.5);
    check(std::abs(h.desiredRecipe.petrify - (smoother ? 3.0f : 5.0f) / 32.0f) < 1e-6f,
          smoother ? "smoother sequence quarter differs from smootherstep" :
                     "eased sequence quarter differs from smoothstep");
    check(h.baker->submittedBakes == 1, "eased sequence first request did not submit");
    h.step(6.0);
    auto stone = h.liveRecipe; stone.petrify = 1.0f; stone.hue = 0.4f;
    check(h.desiredRecipe == stone && h.baker->pending && *h.baker->pending == stone &&
          h.baker->submittedBakes == 1, "eased sequence stone or submission budget differs");
    h.complete(61); h.step(8.0);
    check(h.desiredRecipe == stone && h.published == 1 && h.baker->recycled == 1 &&
          h.baker->submittedBakes == 1 && h.baker->pending && *h.baker->pending == stone &&
          h.events == std::vector<std::string>({"submit", "harvest", "publish", "recycle"}),
          "eased sequence hold did not harvest under submission budget");
    const auto stoneAttempts = h.baker->attempts;
    h.step(9.9);
    check(h.desiredRecipe == stone && h.baker->attempts == stoneAttempts,
          "eased sequence stone hold changed recipe");
    h.step(10.0);
    check(h.desiredRecipe == h.transitionRecipe && h.baker->submittedBakes == 1,
          "eased sequence weathered cut differs");
    h.step(13.0);
    const float expectedPetrify = std::lerp(h.transitionRecipe.petrify, h.liveRecipe.petrify, 0.5f);
    check(std::abs(h.desiredRecipe.petrify - expectedPetrify) < 1e-6f &&
          h.baker->submittedBakes == 2 && h.baker->submissions.back() == h.desiredRecipe,
          "eased sequence return differs from smoothstep or submission budget");
    h.step(16.0);
    check(h.desiredRecipe == h.liveRecipe, "eased sequence bark hold start differs");
    h.complete(62); h.step(19.9);
    check(h.desiredRecipe == h.liveRecipe && h.published == 2 && h.baker->recycled == 2 &&
          h.baker->submittedBakes == 2 && h.baker->pending && *h.baker->pending == h.liveRecipe &&
          h.baker->polls == 10 && h.engine.library.scalarUpdates == 0 &&
          h.events == std::vector<std::string>({"submit", "harvest", "publish", "recycle",
                                                "submit", "harvest", "publish", "recycle"}),
          "eased sequence bark hold interrupted harvesting or budget");
    const auto barkAttempts = h.baker->attempts;
    h.step(20.0);
    check(h.desiredRecipe == h.liveRecipe && h.baker->attempts == barkAttempts &&
          h.baker->submittedBakes == 2 && h.baker->polls == 11,
          "eased sequence wrap requested an equal recipe");
    Harness frozen; frozen.easedSequence = !smoother; frozen.smootherSequence = smoother; frozen.live = false;
    frozen.step(1.5);
    check(!frozen.baker && !frozen.sampler && frozen.bakerConstructions == 0 &&
          frozen.engine.library.scalarUpdates == 0, "static eased sequence performed live work");
}
void curveModes() {
    Harness ordinary; ordinary.step(0.0); ordinary.step(0.1);
    check(ordinary.sampler && ordinary.curvePreparations == 1,
          "default sampler was not prepared exactly once");
    Harness frozen; frozen.live = false; frozen.sequence = true;
    frozen.step(0.0); frozen.step(0.1);
    check(!frozen.sampler && frozen.curvePreparations == 1,
          "static mode constructed a sampler");
    for (int mode = 0; mode < 5; ++mode) {
        Harness h;
        h.sequence = mode == 0; h.transition = mode == 1;
        if (mode == 2) h.morphSeconds = 4.0;
        if (mode == 3) h.distanceSequenceMeters = 4.0;
        if (mode == 4) h.pingPongDistanceMeters = 4.0;
        h.step(0.0); h.step(0.1);
        check(h.sampler && h.curvePreparations == 1,
              "authored sampler was not prepared exactly once");
    }
}

void initialPublishedRecipe() {
    for (int mode = 0; mode < 3; ++mode) {
        Harness h;
        h.wear = mode == 0; h.transition = mode == 1; h.sequence = mode == 2;
        h.step(0.0);
        h.step(0.1);
        check(h.baker->attempts == 0 && h.baker->submittedBakes == 0 &&
              !h.baker->pending && h.desiredRecipe == h.liveRecipe &&
              h.lastRecipeTime == 0.1 && h.baker->polls == 2,
              "cold-published recipe caused async bake");
        const double changedTime = mode == 0 ? 0.6 : (mode == 1 ? 2.0 : 3.0);
        h.baker->failNext = true;
        try { h.step(changedTime); throw std::runtime_error("changed request failure was lost"); }
        catch (const std::runtime_error& e) {
            check(std::string_view(e.what()) == "controlled request failure", "wrong changed request exception");
        }
        check(h.desiredRecipe == h.liveRecipe && h.lastRecipeTime == 0.1 && h.baker->polls == 2,
              "failed changed request advanced recipe or cadence clock");
        h.step(changedTime);
        check(h.baker->requests.size() == 1 && h.baker->submittedBakes == 1 &&
              h.desiredRecipe != h.liveRecipe && h.desiredRecipe == h.baker->requests.back(),
              "first changed recipe failed to submit");
        h.step(changedTime + 0.11);
        check(h.baker->requests.size() == 1 && h.baker->submittedBakes == 1 &&
              !h.baker->pending && h.baker->polls == 4,
              "unchanged later sample repeated an in-flight request");
        h.complete(60 + mode);
        h.step(changedTime + 0.12);
        check(h.baker->requests.size() == 1 && h.baker->polls == 5 && h.published == 1 &&
              h.baker->recycled == 1 && h.engine.library.bindingIds.back() == 60 + mode,
              "unchanged sample failed to harvest and publish");
        if (mode != 0) {
            h.step(mode == 1 ? 14.0 : 20.0);
            check(h.desiredRecipe == h.liveRecipe && h.baker->requests.size() == 2 &&
                  h.baker->requests.back() == h.liveRecipe,
                  "return to base recipe did not request a bake");
        }
    }
    Harness deferred;
    deferred.sequence = true; deferred.submitHz = 5.0; deferred.lastSubmissionTime = 3.0;
    deferred.step(3.0);
    const auto pendingRecipe = deferred.desiredRecipe;
    check(deferred.baker->requests.size() == 1 && deferred.baker->pending &&
          *deferred.baker->pending == pendingRecipe && deferred.baker->submittedBakes == 0,
          "changed recipe was not deferred");
    deferred.step(3.1);
    check(deferred.baker->requests.size() == 1 && deferred.baker->pending &&
          *deferred.baker->pending == pendingRecipe && deferred.baker->submittedBakes == 0,
          "unchanged sample replaced the pending recipe");
    deferred.submitHz = 0.0;
    deferred.step(3.11);
    check(deferred.baker->submittedBakes == 1 && !deferred.baker->pending &&
          deferred.baker->submissions.back() == pendingRecipe,
          "pending recipe did not submit after budget opened");
}
void oneShotMorph() {
    Harness h; h.morphSeconds = 4.0;
    h.step(0.0);
    check(h.desiredRecipe == h.liveRecipe && h.baker->attempts == 0,
          "morph start did not retain cold recipe");
    h.step(1.0);
    // smoothstep(1/4) is 5/32, already an exact quantization step.
    check(std::abs(h.desiredRecipe.petrify - 5.0f / 32.0f) < 1e-6f,
          "morph quarter differs from eased quantized value");
    h.step(2.0);
    check(std::abs(h.desiredRecipe.petrify - 0.5f) < 1e-6f,
          "morph midpoint differs");
    h.step(4.0);
    check(h.desiredRecipe == h.transitionRecipe, "morph endpoint was not exact target");
    const auto attempts = h.baker->attempts;
    h.step(8.0);
    check(h.desiredRecipe == h.transitionRecipe && h.baker->attempts == attempts &&
          h.engine.library.scalarUpdates == 0,
          "morph endpoint did not hold");

    Harness endpoint; endpoint.morphSeconds = 4.0;
    endpoint.step(0.0); endpoint.step(4.0);
    check(endpoint.baker->requests.size() == 1 && endpoint.baker->submittedBakes == 1 &&
          endpoint.baker->requests.front() == endpoint.transitionRecipe,
          "morph target was not requested once");
    endpoint.complete(70);
    endpoint.step(5.0); endpoint.step(6.0);
    check(endpoint.baker->requests.size() == 1 && endpoint.baker->submittedBakes == 1 &&
          !endpoint.baker->pending && endpoint.published == 1 && endpoint.baker->recycled == 1 &&
          endpoint.baker->polls == 4 && endpoint.engine.library.scalarUpdates == 0 &&
          endpoint.engine.library.bindingIds == std::vector<int>{70},
          "morph hold lost completion or created fresh work");

    Harness retry; retry.morphSeconds = 4.0;
    retry.step(0.0); retry.baker->failNext = true;
    bool failed = false;
    try { retry.step(1.0); }
    catch (const std::runtime_error& e) { failed = std::string_view(e.what()) == "controlled request failure"; }
    check(failed && retry.desiredRecipe == retry.liveRecipe && retry.lastRecipeTime == 0.0,
          "failed morph request advanced desired state");
    retry.step(1.0);
    check(retry.baker->attempts == 2 && retry.baker->requests.size() == 1 &&
          std::abs(retry.desiredRecipe.petrify - 5.0f / 32.0f) < 1e-6f,
          "failed morph request did not retry");

    Harness frozen; frozen.morphSeconds = 4.0; frozen.live = false;
    frozen.step(2.0); frozen.step(5.0);
    check(frozen.desiredRecipe == frozen.liveRecipe && !frozen.baker &&
          frozen.bakerConstructions == 0 && frozen.engine.library.scalarUpdates == 0,
          "static morph performed live work");
    Harness almost; almost.morphSeconds = std::nextafter(1.0, 2.0);
    almost.step(1.0);
    check(std::abs(almost.desiredRecipe.petrify - 31.0f / 32.0f) < 1e-6f,
          "morph reached target before duration");
    Harness tiny; tiny.morphSeconds = std::numeric_limits<double>::denorm_min();
    tiny.step(0.0); tiny.step(0.1);
    check(tiny.desiredRecipe == tiny.transitionRecipe, "tiny morph duration missed endpoint");
}

void oomRecovery() {
    for (const VkResult failure : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
        Harness h;
        h.step(0.1);
        check(h.baker->inFlight && h.baker->submittedBakes == 1, "recovery setup did not start flight");
        h.step(0.2); // newer desire coalesces behind the first flight
        check(h.baker->pending && h.baker->requestedRevision > h.baker->inFlightRevision,
              "recovery setup lost pending desire");
        h.complete(90);
        h.events.clear();
        h.baker->nextSubmitError = failure;
        h.baker->submitDelay = 0.25;
        h.step(0.3);
        check(h.events == std::vector<std::string>({"harvest", "publish", "recycle", "submit"}),
              "completion was not published before rejected attempt");
        check(h.engine.library.bindingIds == std::vector<int>{90} && h.published == 1 &&
              h.baker->recycledIds == std::vector<int>{90} && h.baker->pending &&
              !h.baker->inFlight && h.baker->submittedBakes == 1 && h.baker->submitAttempts == 2 &&
              h.nextBakeAttemptTime == 1.55 && h.lastSubmissionTime == -1.0,
              "OOM did not preserve published material and pending desire");
        const auto deadline = h.nextBakeAttemptTime;
        const auto previousRequests = h.baker->requests.size();
        h.step(0.6); h.step(0.9); h.step(1.54);
        check(h.baker->submitAttempts == 2 && h.nextBakeAttemptTime == deadline,
              "cooldown allowed an early retry");
        check(h.baker->polls == 6 && h.engine.library.scalarUpdates == 6 &&
              h.baker->requests.size() > previousRequests && h.baker->pending &&
              *h.baker->pending == h.baker->requests.back() && h.published == 1,
              "cooldown interrupted harvesting or coalescing");
        h.baker->submitDelay = 0.0;
        h.step(1.56);
        check(h.baker->submitAttempts == 3 && h.baker->submittedBakes == 2 &&
              h.baker->submissions.back() == h.baker->requests.back() && !h.baker->pending &&
              h.published == 1 && h.baker->recycled == 1,
              "retry did not submit latest desire exactly once");
    }
}

void oomBudgetInteraction() {
    Harness h; h.submitHz = 0.5;
    h.step(0.1);
    h.complete(91);
    h.step(0.2); // completion while rate limit is active
    h.baker->nextSubmitError = VK_ERROR_OUT_OF_HOST_MEMORY;
    h.baker->submitDelay = 0.25;
    h.step(2.1); // rate window open; rejection observed at 2.35
    check(h.baker->submittedBakes == 1 && h.lastSubmissionTime == 0.1 &&
          h.nextBakeAttemptTime == 3.35 && h.baker->pending,
          "failed attempt advanced successful submission clock");
    h.step(3.34);
    check(h.baker->submitAttempts == 2, "rate-limited OOM retried early");
    h.baker->submitDelay = 0.0;
    h.step(3.36);
    check(h.baker->submittedBakes == 2 && h.lastSubmissionTime == 3.36,
          "retry did not honor cooldown and submission budget");
    h.complete(92);
    h.step(3.5);
    check(h.baker->submittedBakes == 2 && h.published == 2 && h.baker->pending,
          "successful retry failed to restart submission budget");
    h.step(5.36);
    check(h.baker->submittedBakes == 3 && h.lastSubmissionTime == 5.36,
          "submission budget did not reopen after successful retry");
}

void fatalRecoveryBoundaries() {
    {
        Harness h; h.prepareBaker(); h.baker->requestOom = true;
        bool propagated = false;
        try { h.step(0.1); } catch (const vk::VulkanError& e) { propagated = e.result() == VK_ERROR_OUT_OF_HOST_MEMORY; }
        check(propagated && h.baker->polls == 0 && h.nextBakeAttemptTime == 0.0,
              "request OOM entered submission recovery");
    }
    {
        Harness h; h.step(0.1); h.step(0.2); h.baker->nextHarvestError = true;
        bool propagated = false;
        try { h.step(0.3); } catch (const vk::VulkanError& e) { propagated = e.result() == VK_ERROR_OUT_OF_DEVICE_MEMORY; }
        check(propagated && h.baker->inFlight && h.baker->submitAttempts == 1 && h.nextBakeAttemptTime == 0.0,
              "harvest OOM entered submission recovery");
    }
    {
        Harness h; h.step(0.1); h.step(0.2); h.complete(93);
        h.engine.library.bindingOom = true;
        bool propagated = false;
        try { h.step(0.3); } catch (const vk::VulkanError& e) { propagated = e.result() == VK_ERROR_OUT_OF_DEVICE_MEMORY; }
        check(propagated && h.baker->submitAttempts == 1 && h.baker->recycled == 0 &&
              h.published == 0 && h.nextBakeAttemptTime == 0.0,
              "binding OOM entered recovery or published before binding");
    }
    {
        Harness h; h.prepareBaker(); h.baker->nextSubmitError = VK_ERROR_DEVICE_LOST;
        bool propagated = false;
        try { h.step(0.1); } catch (const vk::VulkanError& e) { propagated = e.result() == VK_ERROR_DEVICE_LOST; }
        check(propagated && h.nextBakeAttemptTime == 0.0 && h.baker->pending,
              "non-OOM Vulkan error entered recovery");
    }
    {
        Harness h; h.prepareBaker(); h.baker->nextSubmitBadAlloc = true;
        bool propagated = false;
        try { h.step(0.1); } catch (const std::bad_alloc&) { propagated = true; }
        check(propagated && h.nextBakeAttemptTime == 0.0 && h.baker->pending,
              "allocation error entered Vulkan OOM recovery");
    }
}

struct ParsedOptions {
    material_authoring::BakeOptions bake;
    double morphSeconds;
    bool live, wear, transition, sequence, easedSequence, smootherSequence, wetCycle;
    WetnessResponseMode wetnessResponse;
    double distanceSequenceMeters, pingPongDistanceMeters;
    std::optional<double> cycleSeconds;
    CyclePlayback cyclePlayback;
    material_authoring::WetnessBands wetnessBands;
};
ParsedOptions parseOptions(std::vector<std::string> words) {
    std::vector<char*> argvStorage;
    for (auto& word : words) argvStorage.push_back(word.data());
    const auto options = material_authoring::parseDemoOptions(static_cast<int>(argvStorage.size()), argvStorage.data());
    const auto& sampler = options.sampler;
    return {options.bake, sampler.morphSeconds, options.live, sampler.wear, sampler.transition, sampler.sequence,
            sampler.easedSequence, sampler.smootherSequence, sampler.wetCycle, sampler.wetnessResponse,
            sampler.distanceSequenceMeters, sampler.pingPongDistanceMeters, sampler.cycleSeconds,
            sampler.cyclePlayback, sampler.wetnessBands};
}

void startupOptions() {
    const auto parse = [](std::vector<std::string> words) {
        std::vector<char*> args;
        for (auto& word : words) args.push_back(word.data());
        return material_authoring::parseDemoOptions(static_cast<int>(args.size()), args.data());
    };
    const auto defaults = parse({"demo"});
    check(defaults.live && defaults.seconds == 0.0 && defaults.bakeHz == 15.0 && defaults.submitHz == 0.0 &&
          defaults.bake.extent == 512 && defaults.bake.maxPayloadBytes == 64ull * 1024 * 1024 &&
          !defaults.sampler.wear && !defaults.sampler.cycleSeconds,
          "startup option defaults differ");
    for (const auto& words : std::vector<std::vector<std::string>>{
             {"demo", "--seconds", "1e-300", "--bake-hz", "240", "--submit-hz", "1e-300", "--static"},
             {"demo", "--static", "--submit-hz", "1e-300", "--bake-hz", "240", "--seconds", "1e-300"}}) {
        const auto options = parse(words);
        check(!options.live && options.seconds == 1e-300 && options.bakeHz == 240.0 && options.submitHz == 1e-300,
              "startup numeric values or argument order differ");
    }
    const auto repeated = parse({"demo", "--seconds", "2", "--bake-hz", "1", "--submit-hz", "1",
                                 "--seconds", "3", "--bake-hz", "240", "--submit-hz", "240"});
    check(repeated.seconds == 3.0 && repeated.bakeHz == 240.0 && repeated.submitHz == 240.0,
          "repeated startup numeric options differ");
    const auto rejects = [&](std::vector<std::string> words) {
        bool refused = false;
        try { (void)parse(std::move(words)); } catch (const std::exception&) { refused = true; }
        check(refused, "invalid startup options accepted before native initialization");
    };
    for (const std::string flag : {"--seconds", "--bake-hz", "--submit-hz"}) {
        for (const std::string value : {"0", "-0", "-1", "+1", "nan", "inf", "1x", " 1", "1 ", "1e999", ""})
            rejects({"demo", flag, value});
        rejects({"demo", flag});
    }
    for (const std::string flag : {"--bake-hz", "--submit-hz"}) rejects({"demo", flag, "240.001"});
    rejects({"demo", "--unknown"});
    rejects({"demo", "--bake-extent", "1024"});
    rejects({"demo", "--wear", "--sequence"});
}

void cycleDuration() {
    using material_authoring::PreparedSampler;
    using material_authoring::SamplerOptions;

    // Exercise the actual demo's sampler setup, cadence, publication and hold.
    Harness h;
    h.smootherSequence = true;
    h.cycleSeconds = 40.0;
    h.submitHz = 0.1;
    h.step(0.0);
    h.step(3.0); // One quarter of the first 12-second transition.
    check(std::abs(h.desiredRecipe.petrify - 3.0f / 32.0f) < 1e-6f,
          "custom cycle quarter differs");
    check(h.baker->submittedBakes == 1, "custom cycle first request did not submit");
    h.complete(81);
    h.step(12.0);
    auto stone = h.liveRecipe;
    stone.petrify = 1.0f;
    stone.hue = 0.4f;
    check(h.desiredRecipe == stone && h.published == 1 && h.baker->recycled == 1 &&
          h.baker->submittedBakes == 1 && h.baker->pending && *h.baker->pending == stone,
          "custom cycle failed to harvest under submission budget");
    h.step(16.0);
    check(h.desiredRecipe == stone && h.baker->submittedBakes == 2,
          "custom cycle stone hold differs");
    h.step(20.0);
    check(h.desiredRecipe == h.transitionRecipe, "custom cycle weathered cut differs");
    h.step(26.0);
    check(std::abs(h.desiredRecipe.petrify - 0.5f) < 1e-6f,
          "custom cycle return midpoint differs");
    h.step(32.0);
    check(h.desiredRecipe == h.liveRecipe, "custom cycle bark hold start differs");
    h.complete(82);
    const auto holdAttempts = h.baker->attempts;
    h.step(39.9);
    check(h.desiredRecipe == h.liveRecipe && h.baker->attempts == holdAttempts &&
          h.published == 2 && h.baker->recycled == 2,
          "custom cycle bark hold or harvest differs");
    h.step(40.0);
    check(h.desiredRecipe == h.liveRecipe && h.baker->attempts == holdAttempts &&
          h.engine.library.scalarUpdates == 0 && h.lastPathZ == 0.0f &&
          !h.framePolicy.moveSphere && !h.framePolicy.animateRoughness,
          "custom cycle wrap or frame policy differs");
    const auto poses = h.drawPoses();
    check(poses.size() == 4 && poses[3].pose.rotationCalls == 0,
          "custom cycle unexpectedly rotated the sphere");

    Harness frozen;
    frozen.live = false;
    frozen.smootherSequence = true;
    frozen.cycleSeconds = 40.0;
    frozen.step(3.0);
    check(!frozen.baker && !frozen.sampler && frozen.bakerConstructions == 0 &&
          frozen.engine.library.scalarUpdates == 0 && frozen.lastPathZ == 0.0f,
          "static custom cycle constructed live owners");

    // Compare each looping mode against the default using exact binary fractions
    // of its period, so this checks time scaling rather than threshold rounding.
    for (const auto& options : {SamplerOptions{.sequence = true},
                                SamplerOptions{.easedSequence = true},
                                SamplerOptions{.smootherSequence = true},
                                SamplerOptions{.wetCycle = true}}) {
        PreparedSampler reference(nature::SurfaceMaterialRecipe{}, {}, options);
        for (double period : {2.0, 40.0,
                              std::numeric_limits<double>::denorm_min() * 8.0,
                              std::numeric_limits<double>::max()}) {
            auto custom = options;
            custom.cycleSeconds = period;
            PreparedSampler sampled(nature::SurfaceMaterialRecipe{}, {}, custom);
            for (double fraction : {0.0, 0.125, 0.25, 0.5, 0.625, 0.75, 0.875, 1.0}) {
                check(sampled.sample(period * fraction, 0.0) ==
                          reference.sample(20.0 * fraction, 0.0),
                      "custom cycle time scaling differs");
            }
        }
        auto explicitDefault = options;
        explicitDefault.cycleSeconds = 20.0;
        PreparedSampler selected(nature::SurfaceMaterialRecipe{}, {}, explicitDefault);
        for (double time : {0.0, 2.5, 5.0, 10.0, 15.0, 20.0, 22.5}) {
            check(selected.sample(time, 0.0) == reference.sample(time, 0.0),
                  "explicit default cycle differs");
        }
    }

    const auto rejectsBoth = [](const SamplerOptions& options, const char* message) {
        bool validationRefused = false;
        bool constructorRefused = false;
        try { options.validate(); } catch (const std::invalid_argument&) { validationRefused = true; }
        try { (void)PreparedSampler(nature::SurfaceMaterialRecipe{}, {}, options); }
        catch (const std::invalid_argument&) { constructorRefused = true; }
        check(validationRefused && constructorRefused, message);
    };
    for (double invalid : {0.0, -0.0, -1.0, std::numeric_limits<double>::quiet_NaN(),
                           std::numeric_limits<double>::infinity(),
                           -std::numeric_limits<double>::infinity()}) {
        rejectsBoth(SamplerOptions{.sequence = true, .cycleSeconds = invalid},
                    "invalid cycle duration accepted");
    }
    for (auto options : {SamplerOptions{}, SamplerOptions{.wear = true},
                         SamplerOptions{.transition = true},
                         SamplerOptions{.wetnessResponse = WetnessResponseMode::Constant},
                         SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved},
                         SamplerOptions{.morphSeconds = 4.0},
                         SamplerOptions{.distanceSequenceMeters = 4.0},
                         SamplerOptions{.pingPongDistanceMeters = 4.0}}) {
        options.cycleSeconds = 20.0;
        rejectsBoth(options, "cycle duration accepted without looping mode");
    }

    check(!parseOptions({"demo"}).cycleSeconds, "default cycle duration became explicit");
    for (const std::string mode : {"--sequence", "--eased-sequence", "--smoother-sequence", "--wet-cycle"}) {
        for (const std::string period : {"20", "40"}) {
            const auto before = parseOptions({"demo", "--cycle-seconds", period, mode});
            const auto after = parseOptions({"demo", mode, "--cycle-seconds", period, "--static"});
            check(before.cycleSeconds && after.cycleSeconds &&
                  *before.cycleSeconds == std::stod(period) && *after.cycleSeconds == *before.cycleSeconds &&
                  before.live && !after.live, "valid cycle CLI options rejected");
        }
    }
    const auto rejectsCli = [](std::vector<std::string> words) {
        bool refused = false;
        try { (void)parseOptions(std::move(words)); } catch (const std::exception&) { refused = true; }
        check(refused, "invalid cycle CLI accepted");
    };
    for (const std::string value : {"0", "-0", "-1", "nan", "inf", "-inf", "x", "4x", "1e999"})
        rejectsCli({"demo", "--sequence", "--cycle-seconds", value});
    rejectsCli({"demo", "--sequence", "--cycle-seconds"});
    rejectsCli({"demo", "--cycle-seconds", "20"});
    rejectsCli({"demo", "--static", "--cycle-seconds", "20"});
    for (const std::string mode : {"--wear", "--transition", "--wet-response", "--wet-response-curved"}) {
        rejectsCli({"demo", mode, "--cycle-seconds", "20"});
        rejectsCli({"demo", "--cycle-seconds", "20", mode, "--static"});
    }
    for (const std::string mode : {"--morph-seconds", "--distance-sequence", "--pingpong-distance"}) {
        rejectsCli({"demo", mode, "4", "--cycle-seconds", "20"});
        rejectsCli({"demo", "--cycle-seconds", "20", mode, "4", "--static"});
    }
}

void cyclePlayback() {
    using material_authoring::PreparedSampler;
    using material_authoring::SamplerOptions;
    const nature::SurfaceMaterialRecipe base{};
    const auto target = material_authoring::makeTransitionRecipe(base);
    auto stone = base;
    stone.petrify = 1.0f;
    stone.hue = 0.4f;

    // These asymmetric authored stops make the playback direction observable.
    SamplerOptions smooth{.easedSequence = true, .cycleSeconds = 40.0,
                          .cyclePlayback = CyclePlayback::Reverse};
    PreparedSampler reverse(base, {}, smooth);
    check(reverse.sample(6.0, 0.0) == base && reverse.sample(20.0, 0.0) == target &&
          reverse.sample(28.0, 0.0) == stone, "reverse authored stops differ");
    smooth.cyclePlayback = CyclePlayback::PingPong;
    PreparedSampler ping(base, {}, smooth);
    check(ping.sample(6.0, 0.0) == stone && ping.sample(10.0, 0.0) == target &&
          ping.sample(30.0, 0.0) == target, "ping-pong authored stops differ");

    for (const auto& mode : {SamplerOptions{.sequence = true}, SamplerOptions{.easedSequence = true},
                             SamplerOptions{.smootherSequence = true}, SamplerOptions{.wetCycle = true}}) {
        auto options = mode;
        options.cycleSeconds = 40.0;
        PreparedSampler forward(base, {}, options);
        auto explicitForward = options;
        explicitForward.cyclePlayback = CyclePlayback::Forward;
        PreparedSampler selected(base, {}, explicitForward);
        options.cyclePlayback = CyclePlayback::Reverse;
        PreparedSampler backward(base, {}, options);
        options.cyclePlayback = CyclePlayback::PingPong;
        PreparedSampler alternating(base, {}, options);
        for (double t : {0.0, 5.0, 10.0, 15.0, 20.0, 25.0, 30.0, 35.0, 40.0, 45.0}) {
            const double phase = std::fmod(t, 40.0);
            check(selected.sample(t, 0.0) == forward.sample(t, 0.0), "default playback differs");
            check(backward.sample(t, 0.0) == forward.sample(phase == 0.0 ? 0.0 : 40.0 - phase, 0.0),
                  "reverse cycle mapping differs");
            check(alternating.sample(t, 0.0) == forward.sample(2.0 * std::min(phase, 40.0 - phase), 0.0),
                  "ping-pong cycle mapping differs");
        }
        // Sampling is seekable and never accumulates the previously sampled recipe.
        const auto first = backward.sample(5.0, 0.0);
        (void)backward.sample(35.0, 0.0);
        check(backward.sample(5.0, 0.0) == first, "reverse seek accumulated state");
        const auto repeat = alternating.sample(10.0, 0.0);
        (void)alternating.sample(30.0, 0.0);
        check(alternating.sample(10.0, 0.0) == repeat, "ping-pong seek accumulated state");

        // Tiny and maximal periods exercise arithmetic without overflow or underflow.
        for (double period : {std::numeric_limits<double>::denorm_min(),
                              8.0 * std::numeric_limits<double>::denorm_min(),
                              std::numeric_limits<double>::max()}) {
            for (auto playback : {CyclePlayback::Forward, CyclePlayback::Reverse, CyclePlayback::PingPong}) {
                options.cycleSeconds = period;
                options.cyclePlayback = playback;
                PreparedSampler extreme(base, {}, options);
                for (double t : {0.0, period * 0.5, period, std::numeric_limits<double>::max()}) {
                    const auto recipe = extreme.sample(t, 0.0);
                    check(nature::validateMaterialRecipe(recipe).empty(), "extreme cycle produced invalid recipe");
                }
                check(extreme.sample(0.0, 0.0) == extreme.sample(period, 0.0),
                      "extreme cycle wrap differs");
                if (period != std::numeric_limits<double>::denorm_min())
                    check(extreme.sample(period * 0.5, 0.0) ==
                              (playback == CyclePlayback::PingPong ? base : forward.sample(20.0, 0.0)),
                          "extreme cycle midpoint differs");
            }
        }
    }

    // Prepared options remain independent of later source mutations.
    smooth.cyclePlayback = CyclePlayback::Reverse;
    PreparedSampler snapshot(base, {}, smooth);
    smooth.cyclePlayback = CyclePlayback::PingPong;
    check(snapshot.sample(6.0, 0.0) == base, "cycle playback snapshot changed");

    const auto rejectsBoth = [&](const SamplerOptions& options, const char* message) {
        bool validation = false, construction = false;
        try { options.validate(); } catch (const std::invalid_argument&) { validation = true; }
        try { (void)PreparedSampler(base, {}, options); } catch (const std::invalid_argument&) { construction = true; }
        check(validation && construction, message);
    };
    rejectsBoth(SamplerOptions{.sequence = true, .cyclePlayback = static_cast<CyclePlayback>(127)},
                "invalid cycle playback accepted");
    for (auto options : {SamplerOptions{}, SamplerOptions{.wear = true}, SamplerOptions{.transition = true},
                         SamplerOptions{.wetnessResponse = WetnessResponseMode::Constant},
                         SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved},
                         SamplerOptions{.morphSeconds = 4.0}, SamplerOptions{.distanceSequenceMeters = 4.0},
                         SamplerOptions{.pingPongDistanceMeters = 4.0}}) {
        for (auto playback : {CyclePlayback::Reverse, CyclePlayback::PingPong}) {
            options.cyclePlayback = playback;
            rejectsBoth(options, "playback accepted without looping mode");
        }
    }

    check(parseOptions({"demo"}).cyclePlayback == CyclePlayback::Forward, "default playback CLI differs");
    const auto rejectsCli = [](std::vector<std::string> words) {
        bool refused = false;
        try { (void)parseOptions(std::move(words)); } catch (const std::exception&) { refused = true; }
        check(refused, "invalid playback CLI accepted");
    };
    for (const auto& [flag, playback] : {std::pair{"--reverse-sequence", CyclePlayback::Reverse},
                                         std::pair{"--pingpong-sequence", CyclePlayback::PingPong}}) {
        for (const std::string mode : {"--sequence", "--eased-sequence", "--smoother-sequence", "--wet-cycle"}) {
            check(parseOptions({"demo", flag, mode}).cyclePlayback == playback &&
                  parseOptions({"demo", mode, flag, flag, "--static"}).cyclePlayback == playback,
                  "valid playback CLI rejected");
        }
        rejectsCli({"demo", flag});
        rejectsCli({"demo", flag, "--static"});
        for (const std::string mode : {"--wear", "--transition", "--wet-response", "--wet-response-curved"}) {
            rejectsCli({"demo", flag, mode});
            rejectsCli({"demo", mode, flag, "--static"});
        }
        for (const std::string mode : {"--morph-seconds", "--distance-sequence", "--pingpong-distance"}) {
            rejectsCli({"demo", flag, mode, "4"});
            rejectsCli({"demo", mode, "4", flag, "--static"});
        }
    }
    rejectsCli({"demo", "--sequence", "--reverse-sequence", "--pingpong-sequence"});
    rejectsCli({"demo", "--sequence", "--pingpong-sequence", "--reverse-sequence", "--static"});

    // Drive the actual caller through a hold, harvest and deferred submission.
    Harness h;
    h.easedSequence = true; h.cycleSeconds = 40.0; h.cyclePlayback = CyclePlayback::PingPong;
    h.submitHz = 0.1;
    h.step(0.0); h.step(6.0);
    auto hostStone = h.liveRecipe; hostStone.petrify = 1.0f; hostStone.hue = 0.4f;
    check(h.desiredRecipe == hostStone && h.baker->submittedBakes == 1,
          "caller playback wiring differs");
    const auto attempts = h.baker->attempts;
    h.complete(81); h.step(8.0);
    check(h.desiredRecipe == hostStone && h.baker->attempts == attempts && h.published == 1 &&
          h.baker->recycled == 1 && h.baker->submittedBakes == 1,
          "playback hold lost deduplication or harvest");
    h.step(10.0);
    check(h.desiredRecipe == h.transitionRecipe && h.baker->pending && h.baker->submittedBakes == 1,
          "playback did not defer submission");
    h.step(20.0);
    check(h.desiredRecipe == h.liveRecipe && h.baker->submittedBakes == 2 &&
          h.baker->submissions.back() == h.liveRecipe && h.engine.library.scalarUpdates == 0 &&
          h.lastPathZ == 0.0f && !h.framePolicy.moveSphere && !h.framePolicy.animateRoughness &&
          h.drawPoses()[3].pose.rotationCalls == 0, "playback caller wrap or frame policy differs");
    Harness frozen;
    frozen.live = false; frozen.easedSequence = true; frozen.cyclePlayback = CyclePlayback::Reverse;
    frozen.step(10.0);
    check(!frozen.baker && !frozen.sampler && frozen.desiredRecipe == frozen.liveRecipe &&
          frozen.engine.library.scalarUpdates == 0, "static playback performed live work");
}

void customWetBandOptions() {
    const auto custom = parseOptions({"demo", "--wet-band", "0.5,2,1", "--wet-band", "1,4,2"});
    const auto bands = custom.wetnessBands.view();
    check(custom.live && custom.wetnessResponse == WetnessResponseMode::Curved && bands.size() == 2 &&
          bands[0].upperWetness == 0.5 && bands[0].wettingHalfLifeSeconds == 2.0 &&
          bands[1].upperWetness == 1.0 && bands[1].dryingHalfLifeSeconds == 2.0,
          "custom wet band CLI values differ");
    check(parseOptions({"demo"}).wetnessBands.empty() &&
          parseOptions({"demo", "--wet-response-curved"}).wetnessBands.empty(),
          "empty wet band configuration changed defaults");
    const auto disabled = parseOptions({"demo", "--wet-band", "1,2,2", "--static"});
    check(!disabled.live && disabled.wetnessResponse == WetnessResponseMode::Curved &&
          disabled.wetnessBands.view().size() == 1,
          "static custom wet band options rejected");
    for (const auto& words : std::vector<std::vector<std::string>>{
             {"demo", "--wet-response", "--wet-band", "1,2,2"},
             {"demo", "--wet-band", "1,2,2", "--wet-response"},
             {"demo", "--wet-response-curved", "--wet-band", "1,2,2"},
             {"demo", "--wet-band", "1,2,2", "--wet-response-curved"}}) {
        const auto combined = parseOptions(words);
        check(combined.wetnessResponse == WetnessResponseMode::Curved &&
              combined.wetnessBands.view().size() == 1,
              "custom wet band mode depends on flag order");
    }
    auto detached = [] {
        material_authoring::WetnessBands local;
        local.append("1,2,2");
        auto copy = local;
        return material_authoring::PreparedSampler(nature::SurfaceMaterialRecipe{}, {},
            {.wetnessResponse = WetnessResponseMode::Curved, .wetnessBands = copy});
    }();
    check(detached.sample(1.0, 0.0).wetness == 9.0f / 32.0f,
          "custom wet bands borrowed expired input or ignored rates");
    const auto rejects = [](std::vector<std::string> words) {
        bool refused = false;
        try { (void)parseOptions(std::move(words)); } catch (const std::exception&) { refused = true; }
        check(refused, "invalid custom wet band accepted before Vulkan");
    };
    for (const std::string spec : {"0,1,2", "0.5,1,2", "1,0,2", "1,1,-2", "1,nan,2",
                                   "1,inf,2", "nan,1,2", "1,1,inf", "", "1", "1,2",
                                   "1,,2", ",1,2", "1,2,", "1,2,3,4", "1,2,3,",
                                   "1,2x,3", "1,2,3x", " 1,2,3", "1, 2,3", "1,2,3 ",
                                   "1,1e999,2"})
        rejects({"demo", "--static", "--wet-band", spec});
    rejects({"demo", "--wet-band"});
    rejects({"demo", "--wet-band", "0.75,1,2", "--wet-band", "0.5,1,2", "--wet-band", "1,1,2"});
    rejects({"demo", "--wet-band", "0.5,1,2", "--wet-band", "0.5,1,2", "--wet-band", "1,1,2"});
    rejects({"demo", "--wear", "--wet-band", "1,2,2"});
    rejects({"demo", "--wet-band", "1,2,2", "--wear"});
    std::vector<std::string> maximum{"demo"};
    for (int i = 1; i <= 8; ++i) {
        maximum.push_back("--wet-band");
        maximum.push_back(std::to_string(i / 8.0) + ",1,2");
    }
    check(parseOptions(maximum).wetnessBands.view().size() == 8, "eight custom bands rejected");
    maximum.insert(maximum.end(), {"--wet-band", "1,1,2"});
    rejects(maximum);
    material_authoring::WetnessBands transactional;
    transactional.append("0.5,2,1");
    bool malformed = false;
    try { transactional.append("1,2,junk"); } catch (const std::exception&) { malformed = true; }
    check(malformed && transactional.view().size() == 1 &&
          transactional.view()[0].upperWetness == 0.5, "malformed append changed authored bands");
    transactional.append("1,4,2");
    transactional.validate();
}
void morphOptions() {
    const auto valid = parseOptions({"demo", "--morph-seconds", "1e-300", "--static"});
    check(valid.morphSeconds == 1e-300 && !valid.live && !valid.wear &&
          !valid.transition && !valid.sequence, "valid morph options rejected");
    check(parseOptions({"demo"}).morphSeconds == 0.0, "default morph mode changed");
    const auto eased = parseOptions({"demo", "--eased-sequence"});
    const auto staticEased = parseOptions({"demo", "--eased-sequence", "--static"});
    check(eased.live && eased.easedSequence && !eased.sequence &&
          staticEased.easedSequence && !staticEased.live && !parseOptions({"demo"}).easedSequence,
          "valid eased sequence options rejected");
    const auto smoother = parseOptions({"demo", "--smoother-sequence"});
    const auto staticSmoother = parseOptions({"demo", "--smoother-sequence", "--static"});
    check(smoother.live && smoother.smootherSequence && !smoother.easedSequence &&
          staticSmoother.smootherSequence && !staticSmoother.live &&
          !parseOptions({"demo"}).smootherSequence, "valid smoother sequence options rejected");
    const auto wet = parseOptions({"demo", "--wet-cycle"});
    const auto staticWet = parseOptions({"demo", "--wet-cycle", "--static"});
    check(wet.live && wet.wetCycle && staticWet.wetCycle && !staticWet.live &&
          !parseOptions({"demo"}).wetCycle, "valid wet cycle options rejected");
    const auto response = parseOptions({"demo", "--wet-response"});
    const auto staticResponse = parseOptions({"demo", "--wet-response", "--static"});
    check(response.live && response.wetnessResponse == WetnessResponseMode::Constant && !response.wetCycle &&
          staticResponse.wetnessResponse == WetnessResponseMode::Constant && !staticResponse.live &&
          parseOptions({"demo"}).wetnessResponse == WetnessResponseMode::None,
          "valid wet response options rejected");
    const auto curved = parseOptions({"demo", "--wet-response-curved"});
    const auto staticCurved = parseOptions({"demo", "--wet-response-curved", "--static"});
    check(curved.wetnessResponse == WetnessResponseMode::Curved &&
          staticCurved.wetnessResponse == WetnessResponseMode::Curved && !staticCurved.live,
          "valid curved wet response options rejected");
    const auto distance = parseOptions({"demo", "--distance-sequence", "4", "--static"});
    check(distance.distanceSequenceMeters == 4.0 && !distance.live,
          "valid distance sequence options rejected");
    const auto pingPong = parseOptions({"demo", "--pingpong-distance", "4", "--static"});
    check(pingPong.pingPongDistanceMeters == 4.0 && !pingPong.live &&
          parseOptions({"demo"}).pingPongDistanceMeters == 0.0,
          "valid ping-pong distance options rejected");
    for (const auto& words : std::vector<std::vector<std::string>>{
             {"demo", "--smoother-sequence", "--eased-sequence"},
             {"demo", "--smoother-sequence", "--wear"},
             {"demo", "--smoother-sequence", "--transition"},
             {"demo", "--smoother-sequence", "--sequence"},
             {"demo", "--smoother-sequence", "--wet-cycle"},
             {"demo", "--smoother-sequence", "--wet-response"},
             {"demo", "--smoother-sequence", "--morph-seconds", "4"},
             {"demo", "--smoother-sequence", "--distance-sequence", "4"},
             {"demo", "--smoother-sequence", "--pingpong-distance", "4"},
             {"demo", "--wet-response-curved", "--wear"},
             {"demo", "--wet-response-curved", "--wet-cycle"},
             {"demo", "--wet-response", "--wear"},
             {"demo", "--wet-response", "--transition"},
             {"demo", "--wet-response", "--sequence"},
             {"demo", "--wet-response", "--eased-sequence"},
             {"demo", "--wet-response", "--wet-cycle"},
             {"demo", "--wet-response", "--morph-seconds", "4"},
             {"demo", "--wet-response", "--distance-sequence", "4"},
             {"demo", "--wet-response", "--pingpong-distance", "4"},
             {"demo", "--wet-cycle", "--wear"},
             {"demo", "--wet-cycle", "--transition"},
             {"demo", "--wet-cycle", "--sequence"},
             {"demo", "--wet-cycle", "--eased-sequence"},
             {"demo", "--wet-cycle", "--morph-seconds", "4"},
             {"demo", "--wet-cycle", "--distance-sequence", "4"},
             {"demo", "--wet-cycle", "--pingpong-distance", "4"},
             {"demo", "--eased-sequence", "--wear"},
             {"demo", "--eased-sequence", "--transition"},
             {"demo", "--eased-sequence", "--sequence"},
             {"demo", "--eased-sequence", "--morph-seconds", "4"},
             {"demo", "--eased-sequence", "--distance-sequence", "4"},
             {"demo", "--eased-sequence", "--pingpong-distance", "4"},
             {"demo", "--pingpong-distance"}, {"demo", "--pingpong-distance", "0"},
             {"demo", "--pingpong-distance", "-1"}, {"demo", "--pingpong-distance", "nan"},
             {"demo", "--pingpong-distance", "inf"}, {"demo", "--pingpong-distance", "-inf"},
             {"demo", "--pingpong-distance", "x"}, {"demo", "--pingpong-distance", "1x"},
             {"demo", "--pingpong-distance", "4", "--wear"},
             {"demo", "--transition", "--pingpong-distance", "4"},
             {"demo", "--sequence", "--pingpong-distance", "4"},
             {"demo", "--morph-seconds", "2", "--pingpong-distance", "4"},
             {"demo", "--distance-sequence", "2", "--pingpong-distance", "4"},
             {"demo", "--morph-seconds"}, {"demo", "--morph-seconds", "0"},
             {"demo", "--morph-seconds", "-1"}, {"demo", "--morph-seconds", "nan"},
             {"demo", "--morph-seconds", "inf"}, {"demo", "--morph-seconds", "-inf"},
             {"demo", "--morph-seconds", "x"}, {"demo", "--morph-seconds", "1x"},
             {"demo", "--wear", "--morph-seconds", "4"},
             {"demo", "--morph-seconds", "4", "--transition"},
             {"demo", "--sequence", "--morph-seconds", "4"},
             {"demo", "--distance-sequence"}, {"demo", "--distance-sequence", "0"},
             {"demo", "--distance-sequence", "-1"}, {"demo", "--distance-sequence", "nan"},
             {"demo", "--distance-sequence", "inf"}, {"demo", "--distance-sequence", "x"},
             {"demo", "--distance-sequence", "1x"},
             {"demo", "--distance-sequence", "4", "--wear"},
             {"demo", "--transition", "--distance-sequence", "4"},
             {"demo", "--sequence", "--distance-sequence", "4"},
             {"demo", "--morph-seconds", "2", "--distance-sequence", "4"}}) {
        bool rejected = false;
        try { (void)parseOptions(words); } catch (const std::exception&) { rejected = true; }
        check(rejected, "invalid or conflicting morph option accepted");
    }
}
void wetnessResponseOptions() {
    // The prepared boundary must not silently discard authored data, even
    // when a caller constructs options directly instead of using the CLI.
    material_authoring::WetnessBands bands;
    bands.append("1,2,2");
    for (const auto mode : {WetnessResponseMode::None, WetnessResponseMode::Constant}) {
        bool refused = false;
        try {
            (void)material_authoring::PreparedSampler(nature::SurfaceMaterialRecipe{}, {},
                {.wetnessResponse = mode, .wetnessBands = bands});
        } catch (const std::invalid_argument&) { refused = true; }
        check(refused, "non-curved sampler silently ignored authored wet bands");
    }
    bool refused = false;
    try {
        (void)material_authoring::PreparedSampler(nature::SurfaceMaterialRecipe{}, {},
            {.wetnessResponse = static_cast<WetnessResponseMode>(127)});
    } catch (const std::invalid_argument&) { refused = true; }
    check(refused, "invalid wet response mode reached sampling");
    for (const auto& words : std::vector<std::vector<std::string>>{
             {"demo", "--wet-response-curved", "--wet-response"},
             {"demo", "--wet-response", "--wet-response-curved"}}) {
        const auto combined = parseOptions(words);
        check(combined.wetnessResponse == WetnessResponseMode::Curved &&
              combined.wetnessBands.empty(), "preset wet response mode depends on flag order");
    }
}
void samplerOptionAdmission() {
    using material_authoring::PreparedSampler;
    using material_authoring::SamplerOptions;
    const auto rejects = [](const SamplerOptions& options) {
        bool validationRefused = false;
        bool constructorRefused = false;
        try { options.validate(); } catch (const std::invalid_argument&) { validationRefused = true; }
        try { (void)PreparedSampler(nature::SurfaceMaterialRecipe{}, {}, options); }
        catch (const std::invalid_argument&) { constructorRefused = true; }
        check(validationRefused && constructorRefused, "invalid sampler options accepted");
    };
    const std::array fields{&SamplerOptions::morphSeconds, &SamplerOptions::distanceSequenceMeters,
                            &SamplerOptions::pingPongDistanceMeters};
    for (const auto field : fields) {
        for (double value : {-1.0, std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity(),
                             -std::numeric_limits<double>::infinity()}) {
            SamplerOptions options;
            options.*field = value;
            rejects(options);
        }
        for (double value : {0.0, -0.0, 1.0}) {
            SamplerOptions options;
            options.*field = value;
            options.validate();
            (void)PreparedSampler(nature::SurfaceMaterialRecipe{}, {}, options);
        }
    }
    rejects(SamplerOptions{.wear = true, .transition = true});
    rejects(SamplerOptions{.sequence = true, .easedSequence = true});
    rejects(SamplerOptions{.easedSequence = true, .smootherSequence = true});
    rejects(SamplerOptions{.wetCycle = true, .wetnessResponse = WetnessResponseMode::Constant});
    rejects(SamplerOptions{.morphSeconds = 1.0, .distanceSequenceMeters = 1.0});
    rejects(SamplerOptions{.distanceSequenceMeters = 1.0, .pingPongDistanceMeters = 1.0});
    rejects(SamplerOptions{.wetnessResponse = static_cast<WetnessResponseMode>(127)});
    material_authoring::WetnessBands bands;
    bands.append("1,2,2");
    rejects(SamplerOptions{.wetnessBands = bands});
    rejects(SamplerOptions{.wetnessResponse = WetnessResponseMode::Constant, .wetnessBands = bands});
    SamplerOptions validBands{.wetnessResponse = WetnessResponseMode::Curved, .wetnessBands = bands};
    validBands.validate();
    (void)PreparedSampler(nature::SurfaceMaterialRecipe{}, {}, validBands);
    material_authoring::WetnessBands incomplete;
    incomplete.append("0.5,1,2");
    rejects(SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved, .wetnessBands = incomplete});
}

void samplerSnapshot() {
    using material_authoring::PreparedSampler;
    using material_authoring::SamplerOptions;
    material_authoring::WetnessBands bands;
    bands.append("0.5,2,1");
    bands.append("1,4,2");
    const std::array modes{
        SamplerOptions{}, SamplerOptions{.wear = true}, SamplerOptions{.transition = true},
        SamplerOptions{.sequence = true}, SamplerOptions{.easedSequence = true},
        SamplerOptions{.smootherSequence = true}, SamplerOptions{.wetCycle = true},
        SamplerOptions{.wetnessResponse = WetnessResponseMode::Constant},
        SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved},
        SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved, .wetnessBands = bands},
        SamplerOptions{.morphSeconds = 4.0}, SamplerOptions{.distanceSequenceMeters = 4.0},
        SamplerOptions{.pingPongDistanceMeters = 4.0},
        SamplerOptions{.smootherSequence = true, .cycleSeconds = 40.0},
        SamplerOptions{.easedSequence = true, .cyclePlayback = CyclePlayback::Reverse},
        SamplerOptions{.wetCycle = true, .cyclePlayback = CyclePlayback::PingPong}};
    for (const auto& original : modes) {
        auto pair = [&] {
            auto sourceOptions = original;
            nature::SurfaceMaterialRecipe sourceBase{};
            sourceBase.wetness = 0.125f;
            nature::MaterialWearProfile sourceProfile{8.0, 32};
            const auto cleanOptions = sourceOptions;
            const auto cleanBase = sourceBase;
            const auto cleanProfile = sourceProfile;
            PreparedSampler subject(sourceBase, sourceProfile, sourceOptions);
            PreparedSampler clean(cleanBase, cleanProfile, cleanOptions);
            check(subject.sample(0.0, 0.0) == clean.sample(0.0, 0.0),
                  "prepared sampler initial snapshot differs");
            sourceOptions = SamplerOptions{.transition = true}; // Different valid selection.
            sourceBase.seed = 123;
            sourceBase.hue = 0.9f;
            sourceBase.wetness = 0.75f;
            sourceProfile = {0.125, 1};
            check(subject.sample(1.0, 1.0) == clean.sample(1.0, 1.0),
                  "prepared sampler changed after source mutation");
            sourceOptions = SamplerOptions{.wear = true, .sequence = true, .cycleSeconds = -1.0};
            check(subject.sample(3.0, 3.0) == clean.sample(3.0, 3.0),
                  "prepared sampler changed after source mutation");
            return std::pair{std::move(subject), std::move(clean)};
        }(); // All constructor inputs, including the independent copies, are gone.
        for (double time : {7.0, 12.0, 40.0}) {
            check(pair.first.sample(time, time) == pair.second.sample(time, time),
                  "prepared sampler changed after source lifetime ended");
        }
    }
}

void samplerInputAdmission() {
    using material_authoring::PreparedSampler;
    using material_authoring::SamplerOptions;
    const std::array modes{
        SamplerOptions{}, SamplerOptions{.wear = true}, SamplerOptions{.transition = true},
        SamplerOptions{.sequence = true}, SamplerOptions{.easedSequence = true},
        SamplerOptions{.smootherSequence = true},
        SamplerOptions{.wetCycle = true},
        SamplerOptions{.wetnessResponse = WetnessResponseMode::Constant},
        SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved},
        SamplerOptions{.morphSeconds = 4.0}, SamplerOptions{.distanceSequenceMeters = 4.0},
        SamplerOptions{.pingPongDistanceMeters = 4.0}};
    const std::array badValues{-1.0, std::numeric_limits<double>::quiet_NaN(),
                               std::numeric_limits<double>::infinity(),
                               -std::numeric_limits<double>::infinity()};
    for (const auto& options : modes) {
        PreparedSampler sampler(nature::SurfaceMaterialRecipe{}, {}, options);
        for (double value : badValues) {
            for (bool badTime : {true, false}) {
                bool refused = false;
                try { (void)sampler.sample(badTime ? value : 0.0, badTime ? 0.0 : value); }
                catch (const std::invalid_argument& e) {
                    refused = std::string_view(e.what()) == "sample time and distance must be finite and nonnegative";
                }
                check(refused, "invalid sampler inputs accepted");
            }
        }
        (void)sampler.sample(-0.0, -0.0);
    }
    // Stateless modes may seek backwards through otherwise valid inputs.
    for (const auto& options : {SamplerOptions{}, SamplerOptions{.sequence = true},
                                SamplerOptions{.smootherSequence = true},
                                SamplerOptions{.distanceSequenceMeters = 4.0}}) {
        PreparedSampler sampler(nature::SurfaceMaterialRecipe{}, {}, options);
        const auto first = sampler.sample(1.0, 1.0);
        (void)sampler.sample(3.0, 3.0);
        check(sampler.sample(1.0, 1.0) == first, "stateless sampler could not seek backwards");
    }
    for (auto mode : {WetnessResponseMode::Constant, WetnessResponseMode::Curved}) {
        PreparedSampler sampler(nature::SurfaceMaterialRecipe{}, {}, SamplerOptions{.wetnessResponse = mode});
        const auto atOne = sampler.sample(1.0, 0.0);
        check(sampler.sample(1.0, 0.0) == atOne, "equal wet sample changed state");
        bool refused = false;
        try { (void)sampler.sample(0.5, 0.0); }
        catch (const std::invalid_argument& e) {
            refused = std::string_view(e.what()) == "wetness response sample time must be nondecreasing";
        }
        check(refused, "backward wet sample missed sampler boundary");
    }
}

void samplerStateRollback() {
    using material_authoring::PreparedSampler;
    using material_authoring::SamplerOptions;
    for (auto mode : {WetnessResponseMode::Constant, WetnessResponseMode::Curved}) {
        const SamplerOptions options{.wetnessResponse = mode};
        PreparedSampler subject(nature::SurfaceMaterialRecipe{}, {}, options);
        PreparedSampler clean(nature::SurfaceMaterialRecipe{}, {}, options);
        check(subject.sample(7.0, 0.0) == clean.sample(7.0, 0.0), "wet sampler setup differs");
        for (const auto& [time, distance] : std::array{
                 std::pair{-1.0, 0.0}, std::pair{7.0, -1.0},
                 std::pair{std::numeric_limits<double>::quiet_NaN(), 0.0},
                 std::pair{7.0, std::numeric_limits<double>::infinity()}, std::pair{5.0, 0.0}}) {
            bool refused = false;
            try { (void)subject.sample(time, distance); }
            catch (const std::invalid_argument&) { refused = true; }
            check(refused, "invalid sampler inputs accepted");
        }
        check(subject.sample(7.0, 0.0) == clean.sample(7.0, 0.0),
              "rejected wet sample changed continuation");
        const unsigned before = material_authoring::testRecipeSampleFailures;
        material_authoring::testFailRecipeSample = true;
        bool failed = false;
        try { (void)subject.sample(12.0, 0.0); }
        catch (const std::runtime_error& e) {
            failed = std::string_view(e.what()) == "controlled sampler recipe failure";
        }
        check(failed && !material_authoring::testFailRecipeSample &&
              material_authoring::testRecipeSampleFailures == before + 1,
              "controlled sampler recipe failure was not injected");
        bool unchanged = false;
        try {
            // The failed call crossed the wet/dry switch. Retrying its exact
            // time exposes an early commit of either state or timestamp.
            unchanged = subject.sample(12.0, 0.0) == clean.sample(12.0, 0.0);
        } catch (const std::exception&) {}
        check(unchanged, "rejected wet sample changed continuation");
    }
}

void framePolicyModes() {
    using material_authoring::SamplerOptions;
    struct Case { SamplerOptions options; bool moves; bool animates; };
    material_authoring::WetnessBands bands;
    bands.append("1,2,2");
    const std::array cases{
        Case{SamplerOptions{}, false, true},
        Case{SamplerOptions{.transition = true}, false, true},
        Case{SamplerOptions{.sequence = true}, false, true},
        Case{SamplerOptions{.wear = true}, true, false},
        Case{SamplerOptions{.distanceSequenceMeters = 4.0}, true, false},
        Case{SamplerOptions{.pingPongDistanceMeters = 4.0}, true, false},
        Case{SamplerOptions{.easedSequence = true}, false, false},
        Case{SamplerOptions{.smootherSequence = true}, false, false},
        Case{SamplerOptions{.wetCycle = true}, false, false},
        Case{SamplerOptions{.wetnessResponse = WetnessResponseMode::Constant}, false, false},
        Case{SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved}, false, false},
        Case{SamplerOptions{.morphSeconds = 4.0}, false, false},
        Case{SamplerOptions{.wetnessResponse = WetnessResponseMode::Curved, .wetnessBands = bands}, false, false}};
    for (const auto& item : cases) {
        item.options.validate();
        for (bool live : {true, false}) {
            Harness h;
            h.live = live;
            h.wear = item.options.wear;
            h.transition = item.options.transition;
            h.sequence = item.options.sequence;
            h.easedSequence = item.options.easedSequence;
            h.smootherSequence = item.options.smootherSequence;
            h.wetCycle = item.options.wetCycle;
            h.wetnessResponse = item.options.wetnessResponse;
            h.morphSeconds = item.options.morphSeconds;
            h.distanceSequenceMeters = item.options.distanceSequenceMeters;
            h.pingPongDistanceMeters = item.options.pingPongDistanceMeters;
            h.cycleSeconds = item.options.cycleSeconds;
            h.cyclePlayback = item.options.cyclePlayback;
            h.wetnessBands = item.options.wetnessBands;
            for (std::size_t i = 0; i < 3; ++i) h.materials[i].handle = static_cast<int>(30 + i);
            const bool moves = live && item.moves;
            const bool animates = live && item.animates;
            constexpr std::array path{0.0f, 0.5f, 1.0f, 0.5f, 0.0f};
            constexpr std::array angles{0.0f, 0.625f, 1.25f, 0.625f, 0.0f};
            constexpr std::array positionsX{-3.0f, -1.0f, 1.0f, 3.0f};
            for (std::size_t frame = 0; frame < path.size(); ++frame) {
                h.step(static_cast<double>(frame));
                const float expectedZ = moves ? path[frame] : 0.0f;
                check(h.framePolicy.moveSphere == moves && std::abs(h.lastPathZ - expectedZ) < 1e-6f,
                      "frame policy movement differs");
                const auto poses = h.drawPoses();
                check(poses.size() == 4, "frame policy draw pose differs");
                for (std::size_t i = 0; i < poses.size(); ++i) {
                    const auto& record = poses[i];
                    const bool rotates = i == 3 && moves;
                    const float expectedAngle = rotates ? angles[frame] : 0.0f;
                    check(record.mesh == 1 && record.material == static_cast<int>(30 + i) &&
                          std::abs(record.pose.translation.x - positionsX[i]) < 1e-6f &&
                          record.pose.translation.y == 0.0f &&
                          std::abs(record.pose.translation.z - (i == 3 ? expectedZ : 0.0f)) < 1e-6f &&
                          record.pose.rotationCalls == (rotates ? 1u : 0u) &&
                          std::abs(record.pose.angle - expectedAngle) < 1e-6f &&
                          (!rotates || (record.pose.axis.x == 1.0f && record.pose.axis.y == 0.0f &&
                                        record.pose.axis.z == 0.0f)),
                          "frame policy draw pose differs");
                }
            }
            check(h.framePolicy.animateRoughness == animates &&
                  h.engine.library.scalarUpdates == (animates ? 5u : 0u) &&
                  h.engine.library.roughness.size() == (animates ? 5u : 0u),
                  "frame policy scalar updates differ");
            for (std::size_t frame = 0; frame < h.engine.library.roughness.size(); ++frame) {
                const float expected = static_cast<float>(0.55 + 0.45 * std::sin(double(frame) * 1.3));
                check(std::abs(h.engine.library.roughness[frame] - expected) < 1e-6f,
                      "frame policy scalar updates differ");
            }
        }
    }
}
void preparedWearMode() {
#ifdef MGFX_TEST_WEAR_VALIDATION_COUNTER
    nature::testWearValidationCount = 0;
#endif
    Harness h; h.wear = true;
    h.step(0.0);
    check(h.sampler && h.curvePreparations == 1 && h.desiredRecipe == h.liveRecipe,
          "wear mode did not prepare its original base");
#ifdef MGFX_TEST_WEAR_VALIDATION_COUNTER
    check(nature::testWearValidationCount == 1, "prepared wear revalidated in demo");
#endif
    h.step(0.6); h.step(0.7);
    check(h.curvePreparations == 1 && h.baker->requests.size() == 1 &&
          h.desiredRecipe.corrosion > h.liveRecipe.corrosion,
          "prepared wear lost cadence or recreated its owner");
#ifdef MGFX_TEST_WEAR_VALIDATION_COUNTER
    check(nature::testWearValidationCount == 1, "prepared wear revalidated in demo");
#endif
    h.step(2.0);
    h.complete(85); h.step(2.01);
    check(h.desiredRecipe.corrosion == 1.0f && h.published == 1 && h.baker->recycled == 1,
          "prepared wear saturation interrupted completion publication");
    const auto attempts = h.baker->attempts;
    h.step(3.0);
    check(h.baker->attempts == attempts && h.baker->polls == 6 && h.curvePreparations == 1,
          "prepared wear saturation interrupted polling or repeated requests");
    Harness frozen; frozen.live = false; frozen.wear = true;
    frozen.step(0.0); frozen.step(1.0);
    check(!frozen.sampler && !frozen.baker && frozen.curvePreparations == 1,
          "static wear prepared live resources");
}
void distanceSequence() {
    Harness h; h.distanceSequenceMeters = 4.0;
    h.step(0.0);
    check(h.sampler && h.desiredRecipe == h.liveRecipe && h.baker->attempts == 0 &&
          h.lastPathZ == 0.0f, "distance sequence start differs");
    h.step(1.0); // 0.5m travelled, 0.5m displacement.
    const auto intermediate = h.desiredRecipe;
    check(intermediate.petrify > 0.0f && intermediate.petrify < 1.0f &&
          h.baker->submittedBakes == 1 && h.lastPathZ == 0.5f,
          "distance sequence midpoint did not request an intermediate recipe");
    h.step(3.0); // 1.5m travelled after reversal, 0.5m displacement again.
    check(h.lastPathZ == 0.5f && h.desiredRecipe.petrify == 1.0f &&
          h.desiredRecipe != intermediate && h.baker->pending &&
          *h.baker->pending == h.desiredRecipe,
          "distance sequence followed displacement rather than accumulated travel");
    const auto stone = h.desiredRecipe;
    h.complete(81); h.step(3.01);
    check(h.published == 1 && h.baker->recycled == 1 &&
          h.baker->submissions.back() == stone,
          "distance hold did not publish and submit the latest desire");
    const auto requests = h.baker->attempts;
    h.step(4.0); // The equal stone stops hold through 2m.
    check(h.desiredRecipe == stone && h.baker->attempts == requests,
          "distance sequence hold caused a new request");
    h.step(6.0);
    const auto weathering = h.desiredRecipe;
    check(weathering != stone && weathering != h.transitionRecipe && h.baker->pending &&
          *h.baker->pending == weathering,
          "distance sequence did not progress beyond the hold");
    h.complete(82); h.step(6.01);
    check(h.published == 2 && h.baker->submissions.back() == weathering,
          "distance sequence failed to submit coalesced weathering");
    h.step(8.0);
    check(h.desiredRecipe == h.transitionRecipe && h.baker->pending &&
          *h.baker->pending == h.transitionRecipe,
          "distance sequence missed exact final recipe");
    h.complete(83); h.step(8.01);
    check(h.published == 3 && h.baker->submissions.back() == h.transitionRecipe,
          "distance sequence failed to submit final recipe");
    const auto finalRequests = h.baker->attempts;
    h.step(9.0);
    h.complete(84); h.step(9.01); h.step(12.0);
    check(h.desiredRecipe == h.transitionRecipe && h.baker->attempts == finalRequests &&
          h.published == 4 && h.baker->recycled == 4 && h.engine.library.scalarUpdates == 0 &&
          h.engine.library.bindingIds == std::vector<int>({81, 82, 83, 84}),
          "distance endpoint hold lost completion or repeated a request");
    Harness frozen; frozen.live = false; frozen.distanceSequenceMeters = 4.0;
    frozen.step(3.0);
    check(!frozen.baker && !frozen.sampler && frozen.lastPathZ == 0.0f &&
          frozen.desiredRecipe == frozen.liveRecipe && frozen.engine.library.scalarUpdates == 0,
          "static distance sequence performed live work");
}
void pingPongDistance() {
    Harness h; h.pingPongDistanceMeters = 4.0; h.submitHz = 0.1;
    h.step(0.0);
    check(h.sampler && h.curvePreparations == 1 && h.desiredRecipe == h.liveRecipe &&
          h.baker->attempts == 0 && h.baker->submittedBakes == 0 && h.lastPathZ == 0.0f,
          "ping-pong start did not retain cold recipe");
    h.step(1.0); // 0.5m of cumulative travel.
    const auto intermediate = h.desiredRecipe;
    check(intermediate.petrify > 0.0f && intermediate.petrify < 1.0f &&
          h.baker->submittedBakes == 1 && h.lastPathZ == 0.5f,
          "ping-pong midpoint did not request an intermediate recipe");
    h.step(3.0);
    check(h.baker->pending && *h.baker->pending == h.desiredRecipe &&
          h.desiredRecipe != intermediate, "ping-pong did not coalesce pending travel");
    h.complete(91); h.step(3.01);
    check(h.published == 1 && h.baker->submittedBakes == 1 && h.baker->pending,
          "ping-pong completion bypassed submission budget");
    h.step(8.0); // Exactly one 4m leg.
    check(h.desiredRecipe == h.transitionRecipe && h.baker->pending &&
          *h.baker->pending == h.transitionRecipe && h.baker->submittedBakes == 1,
          "ping-pong leg did not reach final recipe under budget");
    h.step(15.0); // Return to 0.5m along the authored curve.
    check(h.desiredRecipe == intermediate && h.lastPathZ == 0.5f &&
          h.baker->submittedBakes == 2 && h.baker->submissions.back() == intermediate,
          "ping-pong return did not submit the matching coalesced recipe");
    const auto requests = h.baker->attempts;
    h.complete(92); h.step(15.01);
    check(h.baker->attempts == requests && h.published == 2 && h.baker->recycled == 2,
          "ping-pong same bin lost completion or repeated a request");
    h.step(16.0); // Two legs return to the base.
    check(h.desiredRecipe == h.liveRecipe && h.baker->pending &&
          *h.baker->pending == h.liveRecipe && h.baker->submittedBakes == 2 &&
          h.engine.library.scalarUpdates == 0 && h.curvePreparations == 1,
          "ping-pong two legs did not return to base under budget");
    h.step(17.0);
    check(h.desiredRecipe == intermediate && h.baker->pending &&
          *h.baker->pending == intermediate && h.baker->submittedBakes == 2,
          "ping-pong did not repeat after two legs");
    Harness frozen; frozen.live = false; frozen.pingPongDistanceMeters = 4.0;
    frozen.step(3.0);
    check(!frozen.baker && !frozen.sampler && frozen.lastPathZ == 0.0f &&
          frozen.desiredRecipe == frozen.liveRecipe && frozen.engine.library.scalarUpdates == 0,
          "static ping-pong performed live work");
}
void bakerConstructionModes() {
    for (int mode = 0; mode < 10; ++mode) {
        Harness h;
        h.live = mode != 0;
        h.wear = mode == 2;
        h.transition = mode == 3;
        h.sequence = mode == 4;
        if (mode == 5) h.morphSeconds = 4.0;
        if (mode == 6) h.distanceSequenceMeters = 4.0;
        if (mode == 7) h.pingPongDistanceMeters = 4.0;
        h.wetCycle = mode == 8;
        h.wetnessResponse = mode == 9 ? WetnessResponseMode::Constant : WetnessResponseMode::None;
        h.prepareBaker();
        if (!h.live) {
            check(!h.baker && h.bakerConstructions == 0, "static mode constructed baker");
        } else {
            check(h.baker && h.bakerConstructions == 1, "live mode did not construct exactly one baker");
        }
        h.step(0.0); h.step(0.01);
        check(h.bakerConstructions == (h.live ? 1u : 0u), "baker construction repeated across frames");
    }
    for (int mode = 0; mode < 8; ++mode) {
        Harness h;
        h.live = false;
        h.wear = mode == 0; h.transition = mode == 1; h.sequence = mode == 2;
        if (mode == 3) h.morphSeconds = 4.0;
        if (mode == 4) h.distanceSequenceMeters = 4.0;
        if (mode == 5) h.pingPongDistanceMeters = 4.0;
        h.wetCycle = mode == 6;
        h.wetnessResponse = mode == 7 ? WetnessResponseMode::Constant : WetnessResponseMode::None;
        h.prepareBaker();
        h.step(0.0);
        check(!h.baker && !h.sampler && h.bakerConstructions == 0,
              "static authored mode constructed baker or wear value");
    }
}
void staticMode() {
    Harness h; h.live = false;
    h.step(0.0); h.step(0.1);
    check(!h.baker && h.bakerConstructions == 0 && h.engine.library.scalarUpdates == 0 &&
          h.lastRecipeTime == -1.0 && h.desiredRecipe == h.liveRecipe,
          "static mode performed live work");
}
void requestRetry() {
    Harness h;
    const auto original = h.desiredRecipe;
    h.prepareBaker();
    h.baker->failNext = true;
    try { h.step(0.1); throw std::runtime_error("request failure was lost"); }
    catch (const std::runtime_error& e) {
        check(std::string_view(e.what()) == "controlled request failure", "wrong request exception");
    }
    check(h.baker->attempts == 1 && h.baker->requests.empty() && h.lastRecipeTime == -1.0 &&
          h.desiredRecipe == original && h.baker->polls == 0,
          "failed request advanced recipe or cadence clock");
    h.step(0.1);
    check(h.baker->attempts == 2 && h.baker->requests.size() == 1 && h.lastRecipeTime == 0.1 &&
          h.desiredRecipe == h.baker->requests[0] && h.desiredRecipe != original && h.baker->polls == 1,
          "failed recipe request did not retry at the same tick");
}
// Isolated endpoint doubles for the contiguous cold startup region. The library
// retains child images, while weak wrapper witnesses do not affect ownership.
namespace startup {
struct Image { int id; };
struct Images { std::array<std::shared_ptr<const Image>, 3> children; };
using Bindings = std::array<std::shared_ptr<const Image>, 3>;
struct Context {
    bool failBatch = false, failPublication = false, failConstruction = false;
    unsigned imageCreates = 0, constructorAttempts = 0;
    std::vector<std::string> events;
    std::vector<std::vector<mgfx::nature::SurfaceMaterialRecipe>> batchRecipes;
    std::vector<std::uint32_t> batchExtents;
    std::vector<std::uint64_t> batchBudgets;
    std::uint32_t bakerExtent = 0;
    std::uint64_t bakerBudget = 0;
    std::vector<std::weak_ptr<const Images>> wrappers;
    std::vector<const Images*> identities;
    std::vector<Bindings> bakedChildren, publishedChildren;
    std::vector<const Images*> recycled;
    std::vector<Bindings> recycledChildren;
};
namespace nature {
using mgfx::nature::SurfaceMaterialRecipe;
using mgfx::nature::MaterialFamily;
using SurfaceMaterialImages = Images;
std::vector<std::shared_ptr<const Images>> bakeMaterials(
    Context& context, std::span<const SurfaceMaterialRecipe> recipes, std::uint32_t extent, std::uint64_t budget) {
    context.batchRecipes.emplace_back(recipes.begin(), recipes.end());
    context.batchExtents.push_back(extent);
    context.batchBudgets.push_back(budget);
    std::vector<std::shared_ptr<const Images>> results;
    for (std::size_t i = 0; i < recipes.size(); ++i) {
        if (context.failBatch && i == 2) {
            context.events.push_back("batch-failed");
            throw std::runtime_error("controlled cold batch failure");
        }
        auto images = std::make_shared<Images>();
        for (auto& child : images->children) child = std::make_shared<Image>(Image{static_cast<int>(++context.imageCreates)});
        context.events.push_back("bake"); // Each returned output is complete before publication.
        context.wrappers.push_back(images);
        context.identities.push_back(images.get());
        context.bakedChildren.push_back(images->children);
        results.push_back(std::move(images));
    }
    return results;
}
Bindings materialBindings(const Images& images) { return images.children; }
struct MaterialBaker {
    struct Config { std::uint32_t extent = 512; std::uint64_t maxPayloadBytes = 64ull * 1024 * 1024; };
    Context& context;
    MaterialBaker(Context& context_, const Config& config) : context(context_) {
        context.bakerExtent = config.extent;
        context.bakerBudget = config.maxPayloadBytes;
        ++context.constructorAttempts;
        if (context.failConstruction) {
            context.events.push_back("construct-failed");
            throw std::runtime_error("controlled cold construction failure");
        }
        context.events.push_back("construct");
    }
    void recycle(std::shared_ptr<const Images> images) {
        context.events.push_back("recycle");
        context.recycled.push_back(images.get());
        if (images) context.recycledChildren.push_back(images->children);
    }
};
}
struct Library {
    Context& context;
    int createUniqueMaterial(const pbr::Material&) { return static_cast<int>(context.publishedChildren.size()); }
    void updateMaterialImageBindings(int handle, const Bindings& bindings) {
        check(handle == static_cast<int>(context.publishedChildren.size()), "cold publication targeted wrong material");
        if (context.failPublication && handle == 3) {
            context.events.push_back("publish-failed");
            throw std::runtime_error("controlled cold publication failure");
        }
        context.events.push_back("publish");
        context.publishedChildren.push_back(bindings);
    }
};
struct Engine { Library library; Library* materials() { return &library; } };
struct MaterialOwner { Library* library = nullptr; int handle = 0; };
std::vector<nature::SurfaceMaterialRecipe> expectedRecipes() {
    using nature::MaterialFamily;
    const auto recipe = [](MaterialFamily family, std::uint32_t seed) {
        return nature::SurfaceMaterialRecipe{
            .generatorVersion = nature::SurfaceMaterialRecipe::kGeneratorVersion,
            .family = family, .seed = seed, .tileMeters = 4.0f, .grainMeters = 0.25f,
            .hue = 0.1f, .brickAspect = 2.0f, .petrify = 0.0f, .corrosion = 0.0f,
            .damageUvX = 0.5f, .damageUvY = 0.5f};
    };
    return {recipe(MaterialFamily::Sand, 42), recipe(MaterialFamily::Rock, 43),
            recipe(MaterialFamily::BrickWall, 44), recipe(MaterialFamily::Bark, 45)};
}
void setup(Context& context, bool live, const material_authoring::BakeOptions& bakeOptions = {}) {
    Engine engine{{context}};
#include "nature_material_cold_setup.inc"
    check(context.batchRecipes.size() == 1 && context.batchExtents.size() == 1 && context.batchBudgets.size() == 1,
          "cold batch call count differs");
    check(context.batchRecipes[0] == expectedRecipes() && context.batchExtents[0] == bakeOptions.extent &&
          context.batchBudgets[0] == bakeOptions.maxPayloadBytes,
          "cold batch inputs differ");
    if (live) check(context.bakerExtent == bakeOptions.extent && context.bakerBudget == bakeOptions.maxPayloadBytes,
                    "cold baker options differ");
    check(desiredRecipe == expectedRecipes()[3], "cold desired recipe differs");
    if (live) check(context.recycled.size() == 1 && context.identities.size() == 4 &&
                    context.recycled[0] == context.identities[3], "cold handoff count or wrapper identity differs");
    for (std::size_t i = 0; i < context.wrappers.size(); ++i) {
        if (!live || i < 3) check(context.wrappers[i].expired(), "cold wrapper unexpectedly retained");
    }
}
void coldStart() {
    Context live;
    setup(live, true);
    check(live.recycled.size() == 1 && live.identities.size() == 4 &&
          live.recycled[0] == live.identities[3], "cold handoff count or wrapper identity differs");
    check(live.constructorAttempts == 1 && live.imageCreates == 12 &&
          live.publishedChildren.size() == 4 && live.recycledChildren.size() == 1 &&
          live.recycledChildren[0] == live.bakedChildren[3] &&
          live.publishedChildren[3] == live.bakedChildren[3], "cold handoff image identity or creation count differs");
    for (std::size_t i = 0; i < 4; ++i) {
        check(live.publishedChildren[i] == live.bakedChildren[i], "cold publication image identity differs");
        for (std::size_t j = 0; j < i; ++j)
            check(live.identities[i] != live.identities[j], "cold wrappers were not distinct");
    }
    check(live.events == std::vector<std::string>({"bake", "bake", "bake", "bake", "publish", "publish",
                                                    "publish", "publish", "construct", "recycle"}),
          "cold publication and handoff order differs");
    Context frozen;
    setup(frozen, false);
    check(frozen.imageCreates == 12 && frozen.publishedChildren.size() == 4 &&
          frozen.constructorAttempts == 0 && frozen.recycled.empty() &&
          frozen.events == std::vector<std::string>({"bake", "bake", "bake", "bake", "publish", "publish", "publish", "publish"}),
          "static cold setup constructed baker or retained wrapper");
    Context batchFailed;
    batchFailed.failBatch = true;
    bool batchCaught = false;
    try { setup(batchFailed, true); }
    catch (const std::runtime_error& e) {
        batchCaught = std::string_view(e.what()) == "controlled cold batch failure";
    }
    check(batchCaught && batchFailed.batchRecipes.size() == 1 &&
          batchFailed.batchRecipes[0] == expectedRecipes() &&
          batchFailed.batchExtents == std::vector<std::uint32_t>{512} &&
          batchFailed.imageCreates == 6 && batchFailed.wrappers.size() == 2 &&
          batchFailed.publishedChildren.empty() && batchFailed.constructorAttempts == 0 &&
          batchFailed.recycled.empty() &&
          batchFailed.events == std::vector<std::string>({"bake", "bake", "batch-failed"}),
          "failed cold batch reached publication or lost its failure");
    for (const auto& wrapper : batchFailed.wrappers)
        check(wrapper.expired(), "failed cold batch retained a wrapper");
    for (int failure = 0; failure != 2; ++failure) {
        Context failed;
        failed.failPublication = failure == 0;
        failed.failConstruction = failure == 1;
        bool caught = false;
        try { setup(failed, true); }
        catch (const std::runtime_error& e) {
            caught = std::string_view(e.what()) == (failure == 0 ? "controlled cold publication failure" : "controlled cold construction failure");
        }
        check(caught && failed.imageCreates == 12 && failed.recycled.empty() &&
              failed.constructorAttempts == static_cast<unsigned>(failure) &&
              failed.publishedChildren.size() == (failure == 0 ? 3u : 4u),
              "failed cold startup reached handoff or lost its failure");
        const std::vector<std::string> expected = failure == 0
            ? std::vector<std::string>{"bake", "bake", "bake", "bake", "publish", "publish", "publish", "publish-failed"}
            : std::vector<std::string>{"bake", "bake", "bake", "bake", "publish", "publish", "publish", "publish", "construct-failed"};
        check(failed.events == expected, "failed cold startup ordering differs");
        for (const auto& wrapper : failed.wrappers)
            check(wrapper.expired(), "failed cold startup retained a wrapper");
    }
}
} // namespace startup

void bakeQuality() {
    using material_authoring::BakeOptions;
    constexpr std::uint64_t mib = 1024ull * 1024;
    const BakeOptions defaults{};
    defaults.validate();
    check(defaults.extent == 512 && defaults.maxPayloadBytes == 64 * mib &&
          BakeOptions::kStartupMaterialCount == 4, "default bake options differ");
    const auto parsedDefault = parseOptions({"demo"}).bake;
    check(parsedDefault.extent == defaults.extent && parsedDefault.maxPayloadBytes == defaults.maxPayloadBytes,
          "default bake CLI differs");
    for (const auto& [extent, required] : std::array<std::pair<std::uint32_t, std::uint64_t>, 2>{{
             {512, 26564928}, {1024, 106256704}}}) {
        const auto footprint = nature::materialBakeFootprint(extent);
        check(footprint.scratchBytes + 4 * footprint.outputBytes == required, "startup footprint differs");
        BakeOptions{.extent = extent, .maxPayloadBytes = required}.validate();
        for (const auto budget : std::array<std::uint64_t, 3>{required - 1, footprint.scratchBytes - 1, 0}) {
            bool rejected = false;
            try { BakeOptions{.extent = extent, .maxPayloadBytes = budget}.validate(); }
            catch (const std::invalid_argument&) { rejected = true; }
            check(rejected, "invalid bake budget accepted");
        }
    }
    bool invalidExtent = false;
    try { BakeOptions{.extent = 256}.validate(); } catch (const std::invalid_argument&) { invalidExtent = true; }
    check(invalidExtent, "unsupported bake extent accepted");

    for (const auto& words : std::vector<std::vector<std::string>>{
             {"demo", "--bake-extent", "1024", "--bake-budget-mib", "128"},
             {"demo", "--bake-budget-mib", "128", "--bake-extent", "1024"},
             {"demo", "--static", "--bake-extent", "1024", "--bake-budget-mib", "128"}}) {
        const auto parsed = parseOptions(words);
        check(parsed.bake.extent == 1024 && parsed.bake.maxPayloadBytes == 128 * mib,
              "valid bake CLI selection differs");
        startup::Context context;
        startup::setup(context, parsed.live, parsed.bake);
        check(context.constructorAttempts == (parsed.live ? 1u : 0u), "static quality constructed baker");
    }
    for (const auto& [extent, budget] : std::array<std::pair<const char*, const char*>, 2>{{
             {"512", "26"}, {"1024", "102"}}}) {
        (void)parseOptions({"demo", "--bake-extent", extent, "--bake-budget-mib", budget});
    }
    for (const auto& words : std::vector<std::vector<std::string>>{
             {"demo", "--bake-extent"}, {"demo", "--bake-budget-mib"},
             {"demo", "--bake-extent", "-512"}, {"demo", "--bake-extent", "512x"},
             {"demo", "--bake-extent", "4294967296"}, {"demo", "--bake-extent", "256"},
             {"demo", "--bake-extent", "1024"},
             {"demo", "--bake-extent", "512", "--bake-budget-mib", "25"},
             {"demo", "--bake-extent", "1024", "--bake-budget-mib", "101"},
             {"demo", "--bake-budget-mib", "0"},
             {"demo", "--bake-budget-mib", "-1"}, {"demo", "--bake-budget-mib", "1.5"},
             {"demo", "--bake-budget-mib", "18446744073709551616"},
             {"demo", "--bake-budget-mib", "17592186044416"}}) {
        bool rejected = false;
        try { (void)parseOptions(words); } catch (const std::exception&) { rejected = true; }
        check(rejected, "invalid bake CLI accepted before native setup");
    }
    Harness live;
    live.bakeOptions = BakeOptions{.extent = 1024, .maxPayloadBytes = 128 * mib};
    live.prepareBaker();
    check(live.baker && live.bakerExtent == live.bakeOptions.extent &&
          live.bakerBudget == live.bakeOptions.maxPayloadBytes, "live baker options differ");
}
}
int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "startup-options") startupOptions();
        else if (argc > 1 && std::string_view(argv[1]) == "bake-quality") bakeQuality();
        else if (argc > 1 && std::string_view(argv[1]) == "cold-start") startup::coldStart();
        else if (argc > 1 && std::string_view(argv[1]) == "cadence") sameTickAndPolling();
        else if (argc > 1 && std::string_view(argv[1]) == "saturation") saturationAndLateCompletion();
        else if (argc > 1 && std::string_view(argv[1]) == "budget") submissionBudget();
        else if (argc > 1 && std::string_view(argv[1]) == "duration") submissionDurationCounts();
        else if (argc > 1 && std::string_view(argv[1]) == "sequence") authoredSequence();
        else if (argc > 1 && std::string_view(argv[1]) == "eased") easedSequence();
        else if (argc > 1 && std::string_view(argv[1]) == "smoother") easedSequence(true);
        else if (argc > 1 && std::string_view(argv[1]) == "wet") wetCycle();
        else if (argc > 1 && std::string_view(argv[1]) == "response") wetResponseMode();
        else if (argc > 1 && std::string_view(argv[1]) == "response-curved") curvedWetResponseMode();
        else if (argc > 1 && std::string_view(argv[1]) == "response-custom") customWetResponseMode();
        else if (argc > 1 && std::string_view(argv[1]) == "wet-band-options") customWetBandOptions();
        else if (argc > 1 && std::string_view(argv[1]) == "response-mode-options") wetnessResponseOptions();
        else if (argc > 1 && std::string_view(argv[1]) == "sampler-options") samplerOptionAdmission();
        else if (argc > 1 && std::string_view(argv[1]) == "sampler-snapshot") samplerSnapshot();
        else if (argc > 1 && std::string_view(argv[1]) == "sampler-inputs") samplerInputAdmission();
        else if (argc > 1 && std::string_view(argv[1]) == "sampler-rollback") samplerStateRollback();
        else if (argc > 1 && std::string_view(argv[1]) == "cycle-duration") cycleDuration();
        else if (argc > 1 && std::string_view(argv[1]) == "cycle-playback") cyclePlayback();
        else if (argc > 1 && std::string_view(argv[1]) == "frame-policy") framePolicyModes();
        else if (argc > 1 && std::string_view(argv[1]) == "response-continuous") responseContinuousState();
        else if (argc > 1 && std::string_view(argv[1]) == "initial") initialPublishedRecipe();
        else if (argc > 1 && std::string_view(argv[1]) == "morph") oneShotMorph();
        else if (argc > 1 && std::string_view(argv[1]) == "curve-mode") curveModes();
        else if (argc > 1 && std::string_view(argv[1]) == "target-values") authoredTargetValues();
        else if (argc > 1 && std::string_view(argv[1]) == "recovery") oomRecovery();
        else if (argc > 1 && std::string_view(argv[1]) == "baker-modes") bakerConstructionModes();
        else if (argc > 1 && std::string_view(argv[1]) == "distance") distanceSequence();
        else if (argc > 1 && std::string_view(argv[1]) == "pingpong") pingPongDistance();
        else if (argc > 1 && std::string_view(argv[1]) == "wear-prepared") preparedWearMode();
        else { startupOptions(); bakeQuality(); startup::coldStart(); sameTickAndPolling(); authoredTargetValues(); transitionCadenceAndMidpoint(); saturationAndLateCompletion();
               staticMode(); requestRetry(); submissionBudget(); saturatedWearWithSubmissionBudget();
               submissionDurationCounts(); authoredSequence(); easedSequence(); easedSequence(true); wetCycle(); wetResponseMode(); curvedWetResponseMode(); customWetResponseMode(); customWetBandOptions(); wetnessResponseOptions(); samplerOptionAdmission(); samplerSnapshot(); samplerInputAdmission(); samplerStateRollback(); cycleDuration(); cyclePlayback(); framePolicyModes(); responseContinuousState(); curveModes(); initialPublishedRecipe(); oneShotMorph(); morphOptions();
               oomRecovery(); oomBudgetInteraction(); fatalRecoveryBoundaries(); bakerConstructionModes(); distanceSequence(); pingPongDistance(); preparedWearMode(); }
        std::cout << "nature material cadence passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

// Actual request/poll methods with controlled native construction, submit and
// fence endpoints. Host control flow and ownership are not native GPU proof.
#include "mgfx/nature/ProceduralMaterialBake.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"

#include <array>
#include <chrono>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace mgfx::nature;
void check(bool value, const char* reason) {
    if (!value) throw std::runtime_error(reason);
}
struct RequestState {
    using Clock = std::chrono::steady_clock;
    struct Desire { std::uint64_t revision; SurfaceMaterialRecipe recipe; };
    struct { std::uint32_t extent = 512; } plan;
    std::optional<Desire> pending;
    std::optional<SurfaceMaterialRecipe> lastRequestedRecipe;
    std::optional<MaterialBaker::Generation> ready;
    VkDevice device = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    bool inFlight = false;
    Desire flight{};
    std::shared_ptr<SurfaceMaterialImages> flightImages;
    Clock::time_point flightStart{};
    bool rejectSubmission = false;
    unsigned submitAttempts = 0;
    MaterialBaker::Status status{};

    void submit(const Desire& desire) {
        ++submitAttempts;
        if (rejectSubmission)
            throw mgfx::vk::VulkanError("controlled submit failure", VK_ERROR_OUT_OF_DEVICE_MEMORY);
        flightImages = std::make_shared<SurfaceMaterialImages>();
        flight = desire;
        flightStart = Clock::now();
        inFlight = true;
        ++status.submittedBakes;
    }
};
RequestState* observed = nullptr;
std::uint64_t initialRevision = 0;
VkResult fenceResult = VK_NOT_READY;
VkResult waitResult = VK_SUCCESS;
unsigned fenceQueries = 0, fenceWaits = 0;
}

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence) {
    ++fenceQueries;
    return fenceResult;
}
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(
    VkDevice, std::uint32_t count, const VkFence*, VkBool32 all, std::uint64_t timeout) {
    ++fenceWaits;
    check(count == 1 && all == VK_TRUE && timeout == UINT64_MAX, "unexpected fence wait request");
    return waitResult;
}

namespace mgfx::nature {
// Replace native endpoints and construction/destruction. The methods tested are
// copied verbatim from their production definitions by the isolated runner.
struct MaterialBaker::Impl : RequestState {};
MaterialBaker::MaterialBaker(vk::Context&, const Config& config) : m(std::make_unique<Impl>()) {
    m->plan.extent = config.extent;
    m->status.requestedRevision = initialRevision;
    observed = m.get();
    fenceResult = VK_NOT_READY;
    waitResult = VK_SUCCESS;
    fenceQueries = fenceWaits = 0;
}
MaterialBaker::~MaterialBaker() = default;
}
#include "material_baker_requests.inc"

namespace {
void unchangedWorkAndForcedRefresh() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    SurfaceMaterialRecipe a;
    check(baker.idle(), "new baker is not idle");
    check(baker.requestIfChanged(a) == 1 && observed->pending &&
          observed->pending->revision == 1 && observed->pending->recipe == a,
          "initial change-aware request was not queued");
    check(baker.requestIfChanged(a) == 1 && baker.status().unchangedRequests == 1 &&
          baker.status().coalescedRequests == 0 && observed->pending->revision == 1,
          "identical pending recipe created work");

    // These host state facts isolate request policy, not the native poll path.
    observed->pending.reset();
    observed->status.inFlightRevision = 1;
    check(baker.requestIfChanged(a) == 1 && !observed->pending &&
          baker.status().inFlightRevision == 1 && baker.status().unchangedRequests == 2,
          "identical in-flight recipe created work");
    observed->status.inFlightRevision = 0;
    observed->status.completedRevision = 1;
    check(baker.requestIfChanged(a) == 1 && !observed->pending && baker.idle() &&
          baker.status().unchangedRequests == 3,
          "identical completed recipe created work");

    check(baker.request(a) == 2 && observed->pending &&
          observed->pending->revision == 2 && !baker.idle(),
          "explicit request did not force a new revision");
    check(baker.requestIfChanged(a) == 2 && baker.status().coalescedRequests == 0,
          "forced request did not update latest recipe identity");
    auto b = a; b.hue = 0.4f;
    check(baker.requestIfChanged(b) == 3 && observed->pending->recipe == b &&
          baker.status().coalescedRequests == 1,
          "changed recipe did not replace pending desire");
    check(baker.requestIfChanged(b) == 3 && baker.status().coalescedRequests == 1,
          "repeated latest desire changed coalescing");
    check(baker.requestIfChanged(a) == 4 && observed->pending->recipe == a &&
          baker.status().coalescedRequests == 2,
          "historical recipe was mistaken for the latest request");
}

void everyRecipeFieldMatters() {
    SurfaceMaterialRecipe base;
    auto variants = std::array<SurfaceMaterialRecipe,12>{};
    variants.fill(base);
    variants[0].generatorVersion = SurfaceMaterialRecipe::kLegacyGeneratorVersion;
    variants[1].family = MaterialFamily::Rock;
    variants[2].seed = 42;
    variants[3].tileMeters = 8.0f;
    variants[4].grainMeters = 0.5f;
    variants[5].hue = 0.4f;
    variants[6].brickAspect = 3.0f;
    variants[7].petrify = 0.5f;
    variants[8].corrosion = 0.5f;
    variants[9].damageUvX = 0.25f;
    variants[10].damageUvY = 0.75f;
    variants[11].wetness = 0.5f;
    for (const auto& changed : variants) {
        mgfx::vk::Context context;
        MaterialBaker baker(context);
        check(baker.requestIfChanged(base) == 1 && baker.requestIfChanged(changed) == 2 &&
              baker.requestIfChanged(changed) == 2 && observed->pending->recipe == changed &&
              baker.status().unchangedRequests == 1 && baker.status().coalescedRequests == 1,
              "recipe field change was suppressed");
    }
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    // -0 and +0 are semantically equal recipe values.
    base.hue = 0.0f;
    check(baker.requestIfChanged(base) == 1, "zero hue was not accepted");
    base.hue = -0.0f;
    check(baker.requestIfChanged(base) == 1, "signed zero caused a redundant bake");
}

void rejectedRequestsPreserveDesire() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    SurfaceMaterialRecipe valid;
    (void)baker.requestIfChanged(valid);
    auto invalid = valid;
    invalid.hue = std::numeric_limits<float>::quiet_NaN();
    bool rejected = false;
    try { (void)baker.requestIfChanged(invalid); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(rejected && baker.status().requestedRevision == 1 &&
          baker.status().unchangedRequests == 0 && baker.status().coalescedRequests == 0 &&
          observed->lastRequestedRecipe == valid && observed->pending->recipe == valid &&
          observed->pending->revision == 1,
          "invalid request altered the accepted desire");
    check(baker.requestIfChanged(valid) == 1 && baker.status().unchangedRequests == 1,
          "rejected request replaced latest recipe identity");
}

void revisionExhaustion() {
    constexpr auto max = std::numeric_limits<std::uint64_t>::max();
    initialRevision = max - 1;
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    initialRevision = 0;
    SurfaceMaterialRecipe a;
    check(baker.request(a) == max && baker.requestIfChanged(a) == max &&
          baker.status().unchangedRequests == 1,
          "last valid revision or duplicate at exhaustion failed");
    auto b = a; ++b.seed;
    bool changed = false, forced = false, invalid = false;
    try { (void)baker.requestIfChanged(b); }
    catch (const std::overflow_error&) { changed = true; }
    try { (void)baker.request(a); }
    catch (const std::overflow_error&) { forced = true; }
    b.hue = std::numeric_limits<float>::quiet_NaN();
    try { (void)baker.requestIfChanged(b); }
    catch (const std::invalid_argument&) { invalid = true; }
    check(changed && forced && invalid, "revision exhaustion was admitted");
    check(baker.status().requestedRevision == max && baker.status().coalescedRequests == 0 &&
          baker.status().unchangedRequests == 1 && observed->pending->revision == max &&
          observed->pending->recipe == a && observed->lastRequestedRecipe == a,
          "revision rejection changed pending state");
}

void deferredSubmissionAndHarvest() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    using Policy = MaterialBaker::SubmissionPolicy;
    SurfaceMaterialRecipe a, b, c;
    b.seed = 1; c.seed = 2;
    check(baker.request(a) == 1 && baker.request(b) == 2, "initial requests failed");
    for (int i = 0; i < 2; ++i)
        check(!baker.poll(Policy::Defer) && observed->submitAttempts == 0 &&
              observed->pending && observed->pending->revision == 2 && observed->pending->recipe == b &&
              !observed->inFlight && fenceQueries == 0 && fenceWaits == 0 && !baker.idle(),
              "defer submitted pending request");
    check(!baker.poll(Policy::Allow) && observed->submitAttempts == 1 &&
          observed->inFlight && observed->flight.revision == 2 && observed->flight.recipe == b &&
          !observed->pending, "allow did not submit latest deferred request");
    check(baker.request(c) == 3, "in-flight request failed");
    const auto queries = fenceQueries;
    check(!baker.poll(Policy::Defer) && fenceQueries == queries + 1 && fenceWaits == 0 &&
          observed->inFlight && observed->pending && observed->pending->revision == 3 &&
          observed->submitAttempts == 1, "not-ready deferred poll changed work or waited");
    fenceResult = VK_SUCCESS;
    const auto completed = baker.poll(Policy::Defer);
    check(completed && completed->revision == 2 && completed->recipe == b && completed->images &&
          completed->superseded && !observed->inFlight && observed->pending &&
          observed->pending->revision == 3 && observed->pending->recipe == c &&
          observed->submitAttempts == 1 && baker.status().completedBakes == 1 &&
          baker.status().completedRevision == 2 && baker.status().inFlightRevision == 0 && fenceWaits == 0,
          "defer failed to harvest or retain latest desire");
    const auto harvestedQueries = fenceQueries;
    for (int i = 0; i < 2; ++i)
        check(!baker.poll(Policy::Defer) && observed->pending && observed->pending->revision == 3 &&
              observed->submitAttempts == 1 && fenceQueries == harvestedQueries && fenceWaits == 0,
              "deferred completion repeated or pending work started");
    check(!baker.poll(Policy::Allow) && observed->inFlight && observed->flight.revision == 3 &&
          observed->flight.recipe == c && !observed->pending && observed->submitAttempts == 2,
          "allow did not resume latest desire");
    const auto final = baker.poll(Policy::Defer);
    check(final && final->revision == 3 && !final->superseded && baker.idle() &&
          baker.status().completedBakes == 2 && !baker.poll(Policy::Defer) && fenceWaits == 0,
          "deferred final harvest did not complete exactly once");
}

void deferredRecoveryAfterSubmitFailure() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    using Policy = MaterialBaker::SubmissionPolicy;
    SurfaceMaterialRecipe a, b; b.seed = 5;
    (void)baker.request(a);
    (void)baker.poll();
    (void)baker.request(b);
    observed->rejectSubmission = true;
    fenceResult = VK_SUCCESS;
    bool failed = false;
    try { (void)baker.poll(Policy::Allow); }
    catch (const mgfx::vk::VulkanError&) { failed = true; }
    check(failed && observed->ready && observed->pending && observed->pending->revision == 2 &&
          observed->submitAttempts == 2 && !observed->inFlight,
          "failed next submit did not retain completion and desire");
    const auto queries = fenceQueries;
    const auto completed = baker.poll(Policy::Defer);
    check(completed && completed->revision == 1 && completed->recipe == a && completed->images &&
          completed->superseded && !observed->ready && observed->pending &&
          observed->pending->revision == 2 && observed->submitAttempts == 2 &&
          fenceQueries == queries && fenceWaits == 0,
          "deferred recovery lost completion or retried work");
    for (int i = 0; i < 2; ++i)
        check(!baker.poll(Policy::Defer) && observed->pending && observed->pending->revision == 2 &&
              observed->submitAttempts == 2 && fenceQueries == queries && fenceWaits == 0,
              "deferred recovery repeated completion or started work");
    observed->rejectSubmission = false;
    check(!baker.poll(Policy::Allow) && observed->flight.revision == 2 &&
          observed->flight.recipe == b && observed->submitAttempts == 3 && !observed->pending,
          "allow did not retry deferred desire");
    const auto final = baker.poll(Policy::Defer);
    check(final && final->revision == 2 && !final->superseded && baker.idle() &&
          baker.status().completedBakes == 2 && !baker.poll(Policy::Defer),
          "retried deferred desire did not complete exactly once");
}

void successfulHarvestStillSubmitsImmediately() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    SurfaceMaterialRecipe a, b; b.seed = 1;
    (void)baker.request(a);
    check(!baker.poll() && observed->inFlight && baker.status().inFlightRevision == 1,
          "initial poll did not submit");
    std::weak_ptr<SurfaceMaterialImages> images = observed->flightImages;
    (void)baker.request(b);
    check(!baker.poll() && observed->submitAttempts == 1 && observed->pending->revision == 2,
          "not-ready poll consumed pending work");
    fenceResult = VK_SUCCESS;
    auto completed = baker.poll();
    check(completed && completed->images && completed->revision == 1 && completed->recipe == a && completed->superseded &&
          completed->images == images.lock() && observed->inFlight && observed->flight.revision == 2 &&
          !observed->pending && !observed->ready && observed->submitAttempts == 2 &&
          baker.status().submittedBakes == 2 && baker.status().completedBakes == 1 &&
          baker.status().completedRevision == 1 && baker.status().inFlightRevision == 2,
          "successful harvest did not preserve immediate next submission");
    completed.reset();
    check(images.expired(), "delivered completion retained an extra owner");
    fenceResult = VK_NOT_READY;
    check(!baker.poll(), "completion returned twice on normal path");
}

void completionSurvivesNextSubmitFailure() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    SurfaceMaterialRecipe a, b; b.corrosion = 0.5f;
    (void)baker.requestIfChanged(a);
    (void)baker.poll();
    std::weak_ptr<SurfaceMaterialImages> images = observed->flightImages;
    (void)baker.requestIfChanged(b);
    observed->rejectSubmission = true;
    fenceResult = VK_SUCCESS;
    bool failed = false;
    try { (void)baker.poll(); }
    catch (const mgfx::vk::VulkanError& error) {
        failed = error.result() == VK_ERROR_OUT_OF_DEVICE_MEMORY &&
                 std::string(error.what()) == "controlled submit failure";
    }
    check(failed && !observed->inFlight && observed->pending && observed->pending->recipe == b &&
          observed->pending->revision == 2 && baker.status().inFlightRevision == 0 &&
          baker.status().completedRevision == 1 && baker.status().completedBakes == 1 &&
          baker.status().submittedBakes == 1 && observed->submitAttempts == 2 && !baker.idle(),
          "failed next submit corrupted pending or completion status");
    check(!images.expired(), "completed generation was lost after next submit failed");
    check(baker.requestIfChanged(b) == 2 && observed->pending->revision == 2,
          "change-aware retry lost its pending desire");
    const auto attempts = observed->submitAttempts, queries = fenceQueries;
    std::optional<MaterialBaker::Generation> recovered;
    try { recovered = baker.poll(); } catch (const mgfx::vk::VulkanError&) {}
    check(recovered && recovered->images && recovered->revision == 1 && recovered->recipe == a && recovered->superseded &&
          recovered->images == images.lock(), "completed generation was lost after next submit failed");
    check(!observed->ready && observed->submitAttempts == attempts && fenceQueries == queries &&
          observed->pending->revision == 2 && baker.status().completedBakes == 1 &&
          baker.status().inFlightRevision == 0,
          "recovering completion retried work or counted it twice");
    recovered.reset();
    check(images.expired(), "recovered completion retained an extra owner");
    // There is no completion left to return: the next call now retries B.
    failed = false;
    try { (void)baker.poll(); } catch (const mgfx::vk::VulkanError&) { failed = true; }
    check(failed && !observed->ready && observed->pending->revision == 2,
          "completion repeated instead of retrying the pending bake");
    observed->rejectSubmission = false;
    check(!baker.poll() && observed->flight.revision == 2 && baker.status().inFlightRevision == 2,
          "pending bake did not recover after submission failure");
    auto completed = baker.poll();
    check(completed && completed->revision == 2 && !completed->superseded &&
          baker.status().completedBakes == 2 && baker.status().submittedBakes == 2 && baker.idle(),
          "retried generation did not complete once");
    check(!baker.poll(), "retried completion returned twice");
}

void newerDesireSurvivesCompletionRecovery() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    SurfaceMaterialRecipe a, b, c; b.seed = 1; c.seed = 2;
    (void)baker.request(a); (void)baker.poll();
    (void)baker.request(b);
    observed->rejectSubmission = true;
    fenceResult = VK_SUCCESS;
    try { (void)baker.poll(); } catch (const mgfx::vk::VulkanError&) {}
    check(baker.requestIfChanged(c) == 3 && observed->pending->recipe == c,
          "new desire did not supersede failed submission");
    const auto attempts = observed->submitAttempts;
    auto completed = baker.poll();
    check(completed && completed->revision == 1 && completed->superseded &&
          observed->pending->revision == 3 && observed->submitAttempts == attempts,
          "completion recovery consumed the newer desire");
    observed->rejectSubmission = false;
    check(!baker.poll() && observed->flight.revision == 3 && observed->flight.recipe == c,
          "recovery retried an obsolete desire");
}

void failedSubmitAndFenceErrorsWithoutCompletion() {
    mgfx::vk::Context context;
    MaterialBaker baker(context);
    SurfaceMaterialRecipe recipe;
    (void)baker.requestIfChanged(recipe);
    observed->rejectSubmission = true;
    bool failed = false;
    try { (void)baker.poll(); } catch (const mgfx::vk::VulkanError&) { failed = true; }
    check(failed && !observed->ready && observed->pending->revision == 1 &&
          baker.status().completedBakes == 0 && baker.status().inFlightRevision == 0,
          "initial submission failure fabricated a completion");
    check(baker.requestIfChanged(recipe) == 1, "failed initial submit lost request identity");
    observed->rejectSubmission = false;
    check(!baker.poll() && observed->flight.revision == 1, "initial submission retry was delayed");
    std::weak_ptr<SurfaceMaterialImages> images = observed->flightImages;
    fenceResult = VK_ERROR_UNKNOWN;
    failed = false;
    try { (void)baker.poll(); }
    catch (const mgfx::vk::VulkanError& error) { failed = error.result() == VK_ERROR_UNKNOWN; }
    check(failed && observed->inFlight && !images.expired() && !observed->ready &&
          baker.status().inFlightRevision == 1 && baker.status().completedBakes == 0,
          "unknown fence result released uncertain work");
    fenceResult = VK_SUCCESS;
    check(baker.poll().has_value(), "known completion did not recover after fence query error");
}

void drainAndDeviceLossStatus() {
    mgfx::vk::Context context;
    SurfaceMaterialRecipe recipe;
    {
        MaterialBaker baker(context);
        (void)baker.request(recipe); (void)baker.poll();
        std::weak_ptr<SurfaceMaterialImages> images = observed->flightImages;
        baker.drain();
        check(fenceWaits == 1 && observed->inFlight && !images.expired() &&
              baker.status().completedBakes == 0,
              "drain fabricated a harvested completion");
        fenceResult = VK_SUCCESS;
        check(baker.poll().has_value(), "poll did not harvest after drain");
    }
    for (const bool throughDrain : {false, true}) {
        MaterialBaker baker(context);
        (void)baker.request(recipe); (void)baker.poll();
        std::weak_ptr<SurfaceMaterialImages> images = observed->flightImages;
        fenceResult = waitResult = VK_ERROR_DEVICE_LOST;
        bool failed = false;
        try {
            if (throughDrain) baker.drain();
            else (void)baker.poll();
        } catch (const mgfx::vk::VulkanError& error) {
            failed = error.result() == VK_ERROR_DEVICE_LOST;
        }
        check(failed && !observed->inFlight && images.expired() && !observed->ready &&
              baker.status().inFlightRevision == 0 && baker.status().completedRevision == 0 &&
              baker.status().completedBakes == 0,
              "device loss left stale in-flight status or fabricated a completion");
    }
}
}

int main() try {
    unchangedWorkAndForcedRefresh();
    everyRecipeFieldMatters();
    rejectedRequestsPreserveDesire();
    revisionExhaustion();
    deferredSubmissionAndHarvest();
    deferredRecoveryAfterSubmitFailure();
    successfulHarvestStillSubmitsImmediately();
    completionSurvivesNextSubmitFailure();
    newerDesireSurvivesCompletionRecovery();
    failedSubmitAndFenceErrorsWithoutCompletion();
    drainAndDeviceLossStatus();
    std::cout << "material bake request and completion recovery checks passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

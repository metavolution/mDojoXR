// Actual baker pool methods, image factory and material bindings against
// native-free Image construction. This checks host ownership, not GPU fences.
#include "mgfx/nature/ProceduralMaterialBake.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "mgfx/vk/Common.h"
#include "ProceduralMaterialBakePlan.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <chrono>
#include <limits>
#include <optional>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
std::uint64_t imageCreates = 0;
bool countAllocations = false;
std::size_t allocations = 0;
VkResult resetResult = VK_SUCCESS, submitResult = VK_SUCCESS, waitResult = VK_SUCCESS;
VkResult fenceResult = VK_NOT_READY;
unsigned queueSubmits = 0, queueWaits = 0;
void (*duringQueueWait)() = nullptr;
}

void* operator new(std::size_t size) {
    if (countAllocations) ++allocations;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }

extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(VkDevice, VkCommandPool, VkCommandPoolResetFlags) { return resetResult; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, std::uint32_t, const VkFence*) { return VK_SUCCESS; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, std::uint32_t, const VkSubmitInfo2*, VkFence) { ++queueSubmits; return submitResult; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) { ++queueWaits; if (duringQueueWait) duringQueueWait(); return waitResult; }
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence) { return fenceResult; }

namespace mgfx::vk {
Image::Image(Context& ctx, const CreateInfo& info)
    : m_ctx(&ctx), m_info(info), m_mipLevels(info.explicitMipLevels) {
    ++imageCreates;
    m_image = reinterpret_cast<VkImage>(this);
    m_view = reinterpret_cast<VkImageView>(this);
    m_sampler = reinterpret_cast<VkSampler>(this);
    m_samplerState.emplace();
    m_samplerState->addressU = info.addressU;
    m_samplerState->addressV = info.addressV;
    m_samplerState->addressW = info.addressW;
}
Image::~Image() = default;
}
namespace mgfx::nature {
using detail::BakePlan;
struct BakeProgram {};
struct Scratch { VkBuffer handle() const { return VK_NULL_HANDLE; } };
const SurfaceMaterialImages* recordedImages = nullptr;
void recordBake(VkCommandBuffer, const BakeProgram&, VkBuffer, const SurfaceMaterialRecipe&,
                const MaterialGeneratePush&, const BakePlan&, const SurfaceMaterialImages& images) {
    recordedImages = &images;
}
#include "material_pool_factory.inc"

struct PoolState {
    using Config = MaterialBaker::Config;
    using Clock = std::chrono::steady_clock;
    struct Desire { std::uint64_t revision; SurfaceMaterialRecipe recipe; };
    mgfx::vk::Context* ctx = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    std::unique_ptr<Scratch> scratch = std::make_unique<Scratch>();
    std::unique_ptr<BakeProgram> program = std::make_unique<BakeProgram>();
    std::optional<Desire> pending;
    std::optional<MaterialBaker::Generation> ready;
    std::optional<SurfaceMaterialRecipe> lastRequestedRecipe;
    bool inFlight = false;
    Desire flight{};
    std::shared_ptr<SurfaceMaterialImages> flightImages;
    Clock::time_point flightStart{};
    Config config;
    BakePlan plan;
    MaterialBaker::Status status{};
    struct PooledTriplet {
        std::shared_ptr<SurfaceMaterialImages> images;
        bool clampToEdge = false;
    };
    std::vector<PooledTriplet> retiredPool;
#include "material_pool_methods.inc"
};
struct MaterialBaker::Impl : PoolState {};
PoolState* observed = nullptr;
MaterialBaker::MaterialBaker(vk::Context& context, const Config& config) : m(std::make_unique<Impl>()) {
    m->ctx = &context;
    m->config = config;
    m->plan.extent = config.extent;
    m->plan.mipCount = config.extent == 1024 ? 11 : 10;
#include "material_pool_reserve.inc"
    observed = m.get();
    resetResult = submitResult = waitResult = VK_SUCCESS;
    fenceResult = VK_NOT_READY;
    queueSubmits = queueWaits = 0;
    duringQueueWait = nullptr;
    recordedImages = nullptr;
}
MaterialBaker::~MaterialBaker() = default;
#include "material_pool_public.inc"
}
namespace {
using namespace mgfx;
using namespace mgfx::nature;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
SurfaceMaterialRecipe ground() { SurfaceMaterialRecipe r{}; r.family = MaterialFamily::Sand; return r; }
SurfaceMaterialRecipe foliage() { SurfaceMaterialRecipe r{}; r.family = MaterialFamily::FoliageCard; return r; }
SurfaceMaterialRecipe bank() { SurfaceMaterialRecipe r{}; r.family = MaterialFamily::BankFoliageCard; return r; }
std::shared_ptr<SurfaceMaterialImages> acquire(const SurfaceMaterialRecipe& recipe) {
    return observed->acquireBakeImages(recipe);
}
void checkFactoryAdvance(std::uint64_t before, std::uint64_t delta) {
    check(imageCreates == before + delta, "pool miss/reuse image factory count differs");
}

void coldCapacity() {
    vk::Context ctx;
    MaterialBaker baker(ctx, {.maxPooledImageTriplets = 2});
    check(observed->retiredPool.capacity() >= 2, "cold reservation missing configured capacity");
    auto a = acquire(ground());
    auto b = acquire(foliage());
    const auto beforeCapacity = observed->retiredPool.capacity();
    const auto* beforeStorage = observed->retiredPool.data();
    allocations = 0;
    countAllocations = true;
    baker.recycle(std::move(a));
    baker.recycle(std::move(b));
    countAllocations = false;
    check(allocations == 0 && observed->retiredPool.size() == 2 &&
          observed->retiredPool.capacity() == beforeCapacity && observed->retiredPool.data() == beforeStorage,
          "recycle allocated after cold reservation");
}

void failedReusedCandidate() {
    for (const VkResult oom : {VK_ERROR_OUT_OF_HOST_MEMORY, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
        vk::Context ctx;
        MaterialBaker baker(ctx, {.maxPooledImageTriplets = 1});
        auto candidate = acquire(ground());
        auto* identity = candidate.get();
        std::weak_ptr<SurfaceMaterialImages> witness = candidate;
        baker.recycle(std::move(candidate));
        const auto initialCreates = imageCreates;
        const auto capacity = observed->retiredPool.capacity();
        const auto* storage = observed->retiredPool.data();
        const auto revision = baker.request(ground());
        resetResult = VK_ERROR_OUT_OF_HOST_MEMORY;
        bool rejected = false;
        try { (void)baker.poll(); } catch (const vk::VulkanError& e) { rejected = e.result() == resetResult; }
        check(rejected && observed->pending && observed->pending->revision == revision &&
              observed->retiredPool.size() == 1 && !witness.expired() &&
              observed->retiredPool[0].images.get() == identity,
              "rejected pooled candidate was not retained");
        check(observed->retiredPool.capacity() == capacity && observed->retiredPool.data() == storage &&
              imageCreates == initialCreates && !observed->inFlight && queueSubmits == 0,
              "pre-submit rejection changed pool capacity or created images");
        resetResult = VK_SUCCESS;
        submitResult = oom;
        rejected = false;
        try { (void)baker.poll(); } catch (const vk::VulkanError& e) { rejected = e.result() == oom; }
        check(rejected && observed->pending && observed->pending->revision == revision &&
              observed->retiredPool.size() == 1 && observed->retiredPool[0].images.get() == identity &&
              imageCreates == initialCreates && queueWaits == 0 &&
              observed->retiredPool.capacity() == capacity && observed->retiredPool.data() == storage,
              "OOM rejection failed to retain pooled candidate");
        submitResult = VK_SUCCESS;
        check(!baker.poll() && observed->inFlight && observed->flightImages.get() == identity &&
              recordedImages == identity && observed->retiredPool.empty() && !observed->pending &&
              observed->status.inFlightRevision == revision && observed->status.submittedBakes == 1 &&
              observed->status.recycledImageTriplets == 3 && imageCreates == initialCreates && queueWaits == 0,
              "accepted retry failed ownership handoff");
    }
}

void failedFreshCandidateCapacity() {
    for (const std::size_t limit : {std::size_t{0}, std::size_t{1}, std::size_t{2}}) {
        vk::Context ctx;
        MaterialBaker baker(ctx, {.maxPooledImageTriplets = limit});
        auto old = acquire(foliage());
        auto* oldIdentity = old.get();
        std::weak_ptr<SurfaceMaterialImages> oldWitness = old;
        if (limit != 0) baker.recycle(std::move(old));
        else old.reset();
        const auto capacity = observed->retiredPool.capacity();
        const auto* storage = observed->retiredPool.data();
        const auto creates = imageCreates;
        const auto revision = baker.request(ground());
        submitResult = VK_ERROR_OUT_OF_DEVICE_MEMORY;
        bool rejected = false;
        try { (void)baker.poll(); } catch (const vk::VulkanError& e) { rejected = e.result() == submitResult; }
        check(rejected && observed->pending && observed->pending->revision == revision &&
              imageCreates == creates + 3 && observed->retiredPool.size() == (limit == 2 ? 2 : limit) &&
              observed->retiredPool.capacity() == capacity && observed->retiredPool.data() == storage,
              "fresh rejection violated pool capacity");
        if (limit != 0) {
            check(!oldWitness.expired() && observed->retiredPool[0].images.get() == oldIdentity &&
                  observed->retiredPool[0].clampToEdge,
                  "fresh rejection evicted existing incompatible pool entry");
        }
        if (limit == 2) {
            check(!observed->retiredPool[1].clampToEdge &&
                  observed->retiredPool[1].images.get() == recordedImages,
                  "fresh rejected candidate lost sampler class or identity");
        }
    }
}

std::weak_ptr<SurfaceMaterialImages> waitWitness;
bool waitObservedSafe = false;
void observeUncertainWait() {
    waitObservedSafe = observed->retiredPool.empty() && !waitWitness.expired() &&
                       observed->status.submittedBakes == 0 && !observed->inFlight;
}
void uncertainSubmissionSettlement() {
    for (const VkResult settlement : {VK_SUCCESS, VK_ERROR_DEVICE_LOST}) {
        vk::Context ctx;
        MaterialBaker baker(ctx, {.maxPooledImageTriplets = 1});
        auto candidate = acquire(ground());
        const auto* identity = candidate.get();
        waitWitness = candidate;
        baker.recycle(std::move(candidate));
        (void)baker.request(ground());
        submitResult = VK_ERROR_UNKNOWN;
        waitResult = settlement;
        waitObservedSafe = false;
        duringQueueWait = observeUncertainWait;
        bool rejected = false;
        try { (void)baker.poll(); } catch (const vk::VulkanError& e) { rejected = e.result() == VK_ERROR_UNKNOWN; }
        check(rejected && queueWaits == 1 && waitObservedSafe && observed->pending &&
              observed->retiredPool.size() == 1 && observed->retiredPool[0].images.get() == identity,
              "uncertain submit pooled candidate before retirement settlement");
        duringQueueWait = nullptr;
        waitWitness.reset();
    }
}

void completedThenRejected() {
    vk::Context ctx;
    MaterialBaker baker(ctx, {.maxPooledImageTriplets = 2});
    const auto first = baker.request(ground());
    check(!baker.poll() && observed->inFlight, "initial flight did not start");
    auto firstIdentity = observed->flightImages.get();
    auto nextRecipe = ground(); nextRecipe.seed = 9;
    const auto second = baker.request(nextRecipe);
    fenceResult = VK_SUCCESS;
    submitResult = VK_ERROR_OUT_OF_HOST_MEMORY;
    bool rejected = false;
    try { (void)baker.poll(); } catch (const vk::VulkanError& e) { rejected = e.result() == submitResult; }
    check(rejected && observed->ready && observed->ready->revision == first &&
          observed->pending && observed->pending->revision == second &&
          observed->retiredPool.size() == 1 && !observed->inFlight &&
          observed->status.completedRevision == first && observed->status.submittedBakes == 1,
          "failed next submit lost completion or pending desire");
    const auto attempts = queueSubmits;
    auto completed = baker.poll();
    check(completed && completed->revision == first && completed->images.get() == firstIdentity &&
          completed->superseded && queueSubmits == attempts && observed->pending && !observed->ready,
          "retained completion was not returned exactly once before retry");
    submitResult = VK_SUCCESS;
    const auto creates = imageCreates;
    auto* failedIdentity = observed->retiredPool[0].images.get();
    check(!baker.poll() && observed->inFlight && observed->flight.revision == second &&
          observed->flight.recipe == nextRecipe && observed->flightImages.get() == failedIdentity &&
          observed->retiredPool.empty() && imageCreates == creates && observed->status.submittedBakes == 2,
          "retry did not reuse failed candidate after returning completion");
    fenceResult = VK_NOT_READY;
    check(!baker.poll() && queueSubmits == attempts + 1, "completion was returned or submitted twice");
}

void outerOwner() {
    vk::Context ctx;
    MaterialBaker baker(ctx);
    auto images = acquire(ground());
    auto* identity = images.get();
    auto witness = images;
    baker.recycle(std::move(images));
    const auto before = imageCreates;
    auto miss = acquire(ground());
    check(miss.get() != identity && observed->status.recycledImageTriplets == 0,
          "pooled triplet reused while outer owner retained");
    checkFactoryAdvance(before, 3);
    miss.reset();
    witness.reset();
    const auto after = imageCreates;
    auto reused = acquire(ground());
    check(reused.get() == identity && observed->status.recycledImageTriplets == 1,
          "released outer owner did not allow same triplet reuse");
    checkFactoryAdvance(after, 0);
}
void childOwners() {
    for (std::size_t held = 0; held < 3; ++held) {
        vk::Context ctx;
        MaterialBaker baker(ctx);
        auto images = acquire(ground());
        auto* identity = images.get();
        auto bindings = materialBindings(*images);
        check(bindings[0].binding == pbr::kAlbedoBinding && bindings[1].binding == pbr::kNormalBinding &&
              bindings[2].binding == pbr::kMraoBinding && bindings[1].normalEncoding == NormalMapEncoding::Rgba8Mean,
              "material bindings lost semantic identity");
        for (std::size_t i = 0; i < bindings.size(); ++i) if (i != held) bindings[i].owner.reset();
        baker.recycle(std::move(images));
        const auto before = imageCreates;
        auto miss = acquire(ground());
        check(miss.get() != identity && observed->status.recycledImageTriplets == 0,
              "pooled image reused while material binding retained child");
        checkFactoryAdvance(before, 3);
        miss.reset();
        bindings[held].owner.reset();
        const auto after = imageCreates;
        auto reused = acquire(ground());
        check(reused.get() == identity && observed->status.recycledImageTriplets == 1,
              "released material binding did not allow same triplet reuse");
        checkFactoryAdvance(after, 0);
    }
}
void samplerClasses() {
    vk::Context ctx;
    MaterialBaker baker(ctx);
    auto repeat = acquire(ground());
    const auto* repeatId = repeat.get();
    check(repeat->albedo->samplerState()->addressU == VK_SAMPLER_ADDRESS_MODE_REPEAT &&
          repeat->normalMean->samplerState()->addressV == VK_SAMPLER_ADDRESS_MODE_REPEAT,
          "factory did not create repeat triplet");
    baker.recycle(std::move(repeat));
    const auto before = imageCreates;
    auto clamp = acquire(foliage());
    check(clamp.get() != repeatId, "foliage request reused repeat images");
    checkFactoryAdvance(before, 3);
    check(clamp->albedo->samplerState()->addressU == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE &&
          clamp->mrao->samplerState()->addressV == VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
          "factory did not create foliage clamp triplet");
    const auto* clampId = clamp.get();
    auto repeatAgain = acquire(ground());
    check(repeatAgain.get() == repeatId, "repeat triplet lost after incompatible request");
    baker.recycle(std::move(clamp));
    auto otherGround = acquire(ground());
    check(otherGround.get() != clampId, "repeat request reused foliage images");
    auto sameClamp = acquire(bank());
    check(sameClamp.get() == clampId && observed->status.recycledImageTriplets == 2,
          "both foliage families did not share compatible pool class");
}
void duplicateAndEviction() {
    vk::Context ctx;
    MaterialBaker baker(ctx, {.maxPooledImageTriplets = 2});
    auto a = acquire(ground());
    auto* aid = a.get();
    auto owner = a;
    std::weak_ptr<SurfaceMaterialImages> alive = a;
    baker.recycle(a);
    baker.recycle(std::move(a));
    check(observed->retiredPool.size() == 1, "duplicate triplet consumed pool capacity");
    auto b = acquire(ground());
    auto* bid = b.get();
    baker.recycle(std::move(b));
    // A is still externally owned and B is exclusive. Full insertion must
    // evict A's pool slot without destroying A and leave B reusable.
    auto c = acquire(foliage());
    auto* cid = c.get();
    baker.recycle(std::move(c));
    check(observed->retiredPool.size() == 2 && !alive.expired() && owner.get() == aid,
          "pool eviction invalidated an external generation owner");
    auto reusedB = acquire(ground());
    auto reusedC = acquire(foliage());
    check(reusedB.get() == bid && reusedC.get() == cid,
          "full pool did not retain eligible compatible entries");
    owner.reset();
    check(alive.expired(), "evicted externally owned generation did not retire");
}
// Recycle is a noexcept, cold-reserved bookkeeping path, including at saturation.
void recycleWithoutAllocation(MaterialBaker& baker, std::shared_ptr<SurfaceMaterialImages> images,
                              std::size_t expectedSize) {
    const auto capacity = observed->retiredPool.capacity();
    const auto* storage = observed->retiredPool.data();
    allocations = 0;
    countAllocations = true;
    baker.recycle(std::move(images));
    countAllocations = false;
    check(allocations == 0 && observed->retiredPool.size() == expectedSize &&
          observed->retiredPool.capacity() == capacity && observed->retiredPool.data() == storage,
          "saturated recycle changed capacity or allocated");
}

void representedClassRetention() {
    for (const bool incomingClamp : {false, true}) {
        vk::Context ctx;
        MaterialBaker baker(ctx, {.maxPooledImageTriplets = 2});
        // Create every candidate before filling the pool. The clamp match is
        // deliberately in the second slot, with an incoming child binding held.
        auto repeat = acquire(ground());
        auto clamp = acquire(foliage());
        auto incoming = acquire(incomingClamp ? foliage() : ground());
        const auto* repeatId = repeat.get();
        const auto* clampId = clamp.get();
        auto bindings = materialBindings(*incoming);
        auto heldChild = bindings[0].owner;
        std::weak_ptr<SurfaceMaterialImages> incomingWitness = incoming;
        recycleWithoutAllocation(baker, std::move(repeat), 1);
        recycleWithoutAllocation(baker, std::move(clamp), 2);
        recycleWithoutAllocation(baker, std::move(incoming), 2);
        check(observed->retiredPool[0].images.get() == repeatId &&
              observed->retiredPool[1].images.get() == clampId && incomingWitness.expired() && heldChild,
              "represented class replaced ready pool entry");
        const auto creates = imageCreates;
        const auto reusedBefore = observed->status.recycledImageTriplets;
        auto reusedRepeat = acquire(ground());
        auto reusedClamp = acquire(bank());
        check(reusedRepeat.get() == repeatId && reusedClamp.get() == clampId &&
              observed->status.recycledImageTriplets == reusedBefore + 2 && imageCreates == creates,
              "represented class lost original reusable identities");
    }
}

void absentClassReplacement() {
    for (const std::size_t limit : {std::size_t{1}, std::size_t{2}}) {
        vk::Context ctx;
        MaterialBaker baker(ctx, {.maxPooledImageTriplets = limit});
        auto oldest = acquire(ground());
        auto survivor = limit == 2 ? acquire(ground()) : nullptr;
        auto incoming = acquire(foliage());
        std::weak_ptr<SurfaceMaterialImages> oldestWitness = oldest;
        const auto* survivorId = survivor.get();
        const auto* incomingId = incoming.get();
        recycleWithoutAllocation(baker, std::move(oldest), 1);
        if (survivor) recycleWithoutAllocation(baker, std::move(survivor), 2);
        recycleWithoutAllocation(baker, std::move(incoming), limit);
        check(oldestWitness.expired() && observed->retiredPool.back().images.get() == incomingId &&
              (limit == 1 || observed->retiredPool.front().images.get() == survivorId),
              "absent class did not replace oldest pool entry");
        const auto creates = imageCreates;
        const auto reusedBefore = observed->status.recycledImageTriplets;
        auto reusedIncoming = acquire(bank());
        auto reusedSurvivor = limit == 2 ? acquire(ground()) : nullptr;
        check(reusedIncoming.get() == incomingId && (limit == 1 || reusedSurvivor.get() == survivorId) &&
              observed->status.recycledImageTriplets == reusedBefore + limit && imageCreates == creates,
              "absent class replacement lost reusable identities");
    }
}

void blockedNewerPriority() {
    vk::Context ctx;
    MaterialBaker baker(ctx, {.maxPooledImageTriplets = 2});
    auto ready = acquire(ground());
    auto blocked = acquire(foliage());
    auto incoming = acquire(ground());
    const auto* readyId = ready.get();
    const auto* blockedId = blocked.get();
    const auto* incomingId = incoming.get();
    auto owner = blocked;
    std::weak_ptr<SurfaceMaterialImages> blockedWitness = blocked;
    recycleWithoutAllocation(baker, std::move(ready), 1);
    recycleWithoutAllocation(baker, std::move(blocked), 2);
    recycleWithoutAllocation(baker, std::move(incoming), 2);
    check(observed->retiredPool[0].images.get() == readyId &&
          observed->retiredPool[1].images.get() == incomingId &&
          !blockedWitness.expired() && owner.get() == blockedId && owner->albedo,
          "blocked newer entry was not preferred eviction victim");
    const auto creates = imageCreates;
    const auto reusedBefore = observed->status.recycledImageTriplets;
    auto reusedReady = acquire(ground());
    auto reusedIncoming = acquire(ground());
    check(reusedReady.get() == readyId && reusedIncoming.get() == incomingId &&
          observed->status.recycledImageTriplets == reusedBefore + 2 && imageCreates == creates,
          "blocked victim replacement lost reusable identities");
    owner.reset();
    check(blockedWitness.expired(), "evicted blocked entry retained after external owner release");
}
void zeroPool() {
    vk::Context ctx;
    MaterialBaker baker(ctx, {.maxPooledImageTriplets = 0});
    auto images = acquire(ground());
    auto external = images;
    baker.recycle(std::move(images));
    check(observed->retiredPool.empty() && external->albedo, "zero pool retained or invalidated generation");
    const auto before = imageCreates;
    auto next = acquire(ground());
    check(next.get() != external.get() && observed->status.recycledImageTriplets == 0,
          "disabled pool reused image triplet");
    checkFactoryAdvance(before, 3);
}
std::shared_ptr<const vk::Image>& child(SurfaceMaterialImages& images, std::size_t i) {
    return i == 0 ? images.albedo : i == 1 ? images.normalMean : images.mrao;
}
void guards() {
    vk::Context ctx, other;
    MaterialBaker baker(ctx);
    baker.recycle({});
    for (std::size_t channel = 0; channel < 3; ++channel) {
        for (unsigned defect = 0; defect < 6; ++defect) {
            auto images = acquire(ground());
            if (defect == 0) child(*images, channel).reset();
            else {
                vk::Image::CreateInfo info{};
                info.width = info.height = 512; info.explicitMipLevels = 10;
                info.format = VK_FORMAT_R8G8B8A8_UNORM;
                if (defect == 1) info.width = 256;
                if (defect == 2) info.height = 256;
                if (defect == 3) info.explicitMipLevels = 9;
                if (defect == 4) info.format = VK_FORMAT_R8G8B8A8_SRGB;
                child(*images, channel) = std::make_shared<vk::Image>(defect == 5 ? other : ctx, info);
            }
            baker.recycle(std::move(images));
            check(observed->retiredPool.empty(), "invalid image triplet entered pool");
        }
    }
}
}
int main(int argc, char** argv) {
    try {
        if (argc > 1 && std::string_view(argv[1]) == "capacity") coldCapacity();
        else if (argc > 1 && std::string_view(argv[1]) == "rollback") failedReusedCandidate();
        else if (argc > 1 && std::string_view(argv[1]) == "child") childOwners();
        else if (argc > 1 && std::string_view(argv[1]) == "sampler") samplerClasses();
        else if (argc > 1 && std::string_view(argv[1]) == "represented") representedClassRetention();
        else if (argc > 1 && std::string_view(argv[1]) == "absent") absentClassReplacement();
        else if (argc > 1 && std::string_view(argv[1]) == "blocked-newer") blockedNewerPriority();
        else { coldCapacity(); failedReusedCandidate(); failedFreshCandidateCapacity();
               uncertainSubmissionSettlement(); completedThenRejected();
               outerOwner(); childOwners(); samplerClasses(); duplicateAndEviction();
               representedClassRetention(); absentClassReplacement(); blockedNewerPriority(); zeroPool(); guards(); }
        std::cout << "material baker pool passed\n";
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

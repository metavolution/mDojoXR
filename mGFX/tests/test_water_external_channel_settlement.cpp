// Actual channel code + actual callback adapter; only native boundaries are supplied.
#include "external_submit_fixture.h"
#include "water/WaterFieldContract.h"
#include "water/WaterChannelHealth.h"
#include "water/WaterSingleStepResult.h"

using VkDevice = std::uint64_t;
constexpr unsigned VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT = 16;
using SlotState = epi_sculpt::SculptureExternalSlotState;
using Ticket = epi_sculpt::SculptureExternalSlotTicket;
using SculptureExternalSlotTicket = epi_sculpt::SculptureExternalSlotTicket;

struct WaterLoop : mgfx::vk::FrameLoop {
    bool m_frameActive = true;
    bool loseRecordingAfterPreflight = false;
    unsigned expectedSignalStage = VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT;
#include "water_loop.inc"
    bool canEnqueueSubmission(mgfx::vk::FrameSubmissionDemand demand) {
        const bool admitted = mgfx::vk::FrameLoop::canEnqueueSubmission(demand);
        // Controlled lifecycle loss after the actual query, before registration.
        if (admitted && loseRecordingAfterPreflight) m_recording = false;
        return admitted;
    }
    bool enqueueExternalSignal(VkSemaphore semaphore, unsigned stage) {
        require(semaphore == 12 && stage == expectedSignalStage, "water release signal identity/stage");
        m_externalSignals.push_back(semaphore); return true;
    }
};

namespace epi_sculpt {
class ExperimentResourceExternalTransport {
public:
    static constexpr std::size_t kSlotCount = kExperimentExternalSlotCount;
    SculptureExternalSlotOwnership<kSlotCount> ownership;
    mgfx::vk::Buffer buffer;
    unsigned acquires = 0, quarantines = 0, staleQuarantines = 0, releaseCalls = 0;
    bool acquireAllowed = true, releaseAllowed = true;
    std::uint32_t allocationSize() const { return 128; }
    bool canScheduleVulkanRelease(std::uint32_t slot) const {
        SculptureExternalSlotSnapshot snapshot;
        return ownership.inspect(slot, &snapshot) && snapshot.state == SlotState::VulkanOwned;
    }
    bool markVulkanReleaseSubmitted(std::uint32_t slot, std::uint64_t generation, Ticket* ticket) {
        ++releaseCalls;
        if (!releaseAllowed) return false;
        std::uint64_t epoch = 0;
        if (!ownership.releaseFromVulkan(slot, &epoch)) return false;
        *ticket = {generation, epoch};
        return ownership.acquireForOpenCl(slot, *ticket);
    }
    bool acquireForVulkanRead(const ExperimentExternalLease& lease, std::uint64_t generation) {
        ++acquires;
        return acquireAllowed && lease.allocationGeneration == 3 &&
            ownership.acquireForVulkan(lease.slotIndex, {generation, lease.readySerial});
    }
    bool recycleVulkanReadSubmitted(const ExperimentExternalLease& lease, std::uint64_t generation,
                                    std::uint64_t nextGeneration, Ticket* ticket) {
        ++releaseCalls;
        return releaseAllowed && lease.allocationGeneration == 3 &&
            ownership.recycleFromVulkanRead(lease.slotIndex, {generation, lease.readySerial}, nextGeneration, ticket);
    }
    bool quarantineTicket(std::uint32_t slot, Ticket ticket) noexcept {
        ++quarantines;
        const bool result = ownership.quarantine(slot, ticket);
        if (!result) ++staleQuarantines;
        return result;
    }
    bool quarantine(const ExperimentExternalLease& lease, std::uint64_t generation) noexcept {
        return quarantineTicket(lease.slotIndex, {generation, lease.readySerial});
    }
    const mgfx::vk::Buffer* bufferFor(const ExperimentExternalLease& lease, std::uint64_t generation) const {
        return lease.allocationGeneration == 3 &&
            ownership.vulkanResident(lease.slotIndex, {generation, lease.readySerial}) ? &buffer : nullptr;
    }
    VkSemaphore openClReadySemaphore(std::uint32_t) const { return 11; }
    VkSemaphore vulkanReleaseSemaphore(std::uint32_t) const { return 12; }
    SlotState state(std::size_t slot) const {
        SculptureExternalSlotSnapshot snapshot;
        require(ownership.inspect(slot, &snapshot), "water slot inspect"); return snapshot.state;
    }
};
}

namespace mgfx {
class Engine {
    WaterLoop& loop_;
public:
    struct Device { VkDevice value = 41; VkDevice logical() const { return value; } };
    struct Context { Device native; Device& device() { return native; } } native;
    bool retainAllowed = true, retainViewAllowed = true, invalidView = false, throwView = false;
    unsigned retainCalls = 0, selections = 0;
    std::uint64_t attempt = 17;
    std::vector<std::shared_ptr<const void>> retained;
    explicit Engine(WaterLoop& loop) : loop_(loop) {}
    WaterLoop& frameLoop() { return loop_; }
    Context& context() { return native; }
    std::uint64_t activeFrameAttempt() const { return attempt; }
    template<class T> bool retainFramePayloadResources(std::shared_ptr<T> owner, std::uint64_t bytes) {
        ++retainCalls;
        require(bytes == 384, "whole water allocation charge");
        if (!retainAllowed) return false;
        retained.push_back(std::move(owner)); return true;
    }
};
class NativeBufferReadView {
public:
    Engine* engine = nullptr;
    std::shared_ptr<epi_sculpt::ExperimentResourceExternalTransport> owner;
    epi_sculpt::ExperimentExternalLease lease;
    std::uint64_t generation = 0, attempt = 0;
    bool validFor(Engine& value) const {
        return engine == &value && owner && value.frameLoop().frameActive() &&
            attempt == value.activeFrameAttempt() && owner->bufferFor(lease, generation);
    }
    bool retain(Engine& value) const {
        return validFor(value) && value.retainViewAllowed && value.retainFramePayloadResources(owner, 384);
    }
};
}

namespace epi_sculpt {
struct ExperimentExternalBufferRead {
    static mgfx::NativeBufferReadView select(mgfx::Engine& engine,
        const std::shared_ptr<ExperimentResourceExternalTransport>& transport,
        const ExperimentExternalLease& lease, std::uint64_t generation) {
        ++engine.selections;
        if (engine.throwView) throw std::runtime_error("view allocation failure");
        if (engine.invalidView || !transport->bufferFor(lease, generation)) return {};
        return {&engine, transport, lease, generation, engine.activeFrameAttempt()};
    }
};
namespace water {
class WaterBodySession {
public:
    unsigned endCalls=0, imports=0;
    void endExternalTransport() noexcept { ++endCalls; }
};
class WaterResourceBudget;
#include "water_setup_guard.inc"
#include "channel_decl.inc"
#include "channel_impl.inc"
}
}

using epi_sculpt::water::WaterExternalChannel;
using epi_sculpt::water::WaterExternalField;
using Transport = epi_sculpt::ExperimentResourceExternalTransport;
struct SettleOnExit { WaterLoop& loop; ~SettleOnExit() { loop.settle(false); } };

// The Methods producer has a distinct handoff from Island's channel. Execute
// its actual extracted submit callback against the same real slot ledger.
struct ExternalTankChannel {
    struct ArmedSlot { std::uint32_t slotIndex; Ticket ticket; };
    bool allowArm = true, hasExternalSurface = false;
    std::uint64_t activeSurfaceGeneration = 0;
    std::optional<ArmedSlot> armed;
    bool pushArmed(ArmedSlot value) noexcept {
        if (!allowArm) return false;
        armed = value; return true;
    }
};

void methodsRecycleCases() {
    for (int mode = 0; mode < 4; ++mode) {
        WaterLoop loop; Transport transport; Ticket old{};
        require(transport.markVulkanReleaseSubmitted(0, 7, &old), "methods initial release");
        require(transport.ownership.releaseFromOpenCl(0, old), "methods CL publication");
        const epi_sculpt::ExperimentExternalLease lease{0, 3, old.epoch};
        require(transport.acquireForVulkanRead(lease, 7), "methods read acquisition");
        ExternalTankChannel channel;
        channel.allowArm = mode != 3;
        auto* channelPtr = &channel;
        auto* transportPtr = &transport;
        const std::uint64_t currentGen = 7, nextGen = mode == 2 ? 0 : 8;
        auto callback =
#include "methods_recycle.inc"
        ;
        require(loop.enqueueSubmitCommit(std::move(callback)), "methods callback queued");
        require(transport.state(0) == SlotState::VulkanReading && !channel.armed,
                "methods recording does not settle read");
        loop.settle(mode != 1); loop.settle(false);
        if (mode == 0) {
            require(transport.state(0) == SlotState::OpenClWriting && channel.armed &&
                    channel.armed->ticket.generation == 8 && channel.armed->ticket.epoch == old.epoch + 1 &&
                    channel.hasExternalSurface && channel.activeSurfaceGeneration == 7 &&
                    transport.quarantines == 0, "methods accepted recycle");
        } else {
            require(transport.state(0) == SlotState::Unavailable && transport.quarantines == 1 &&
                    transport.staleQuarantines == 0 && !channel.armed && !channel.hasExternalSurface,
                    "methods rejected recycle quarantines exactly once");
        }
    }
}

void setupCases() {
    using epi_sculpt::water::WaterBodySession;
    using epi_sculpt::water::WaterTransportSetup;
    for (unsigned completed=0;completed<3;++completed) {
        WaterBodySession body;
        {
            WaterTransportSetup guard(body);
            body.imports=completed; // Exit after zero, one or two successful imports.
        }
        require(body.endCalls==1 && body.imports==completed, "partial setup rolls back once");
    }
    WaterBodySession failed;
    try {
        WaterTransportSetup guard(failed);
        ++failed.imports;
        throw std::runtime_error("partial import failure");
    } catch (const std::runtime_error&) {}
    require(failed.endCalls==1 && failed.imports==1, "throwing setup rolls back once");
    WaterBodySession accepted;
    {
        WaterTransportSetup guard(accepted);
        accepted.imports=3;
        guard.commit();
    }
    require(accepted.endCalls==0 && accepted.imports==3, "complete setup remains active");
}

std::shared_ptr<WaterExternalChannel> channel(mgfx::Engine& engine) {
    auto value = std::shared_ptr<WaterExternalChannel>(new WaterExternalChannel);
    value->transport_ = std::make_shared<Transport>();
    value->engine_ = &engine; value->device_ = engine.context().device().logical();
    value->allocationBytes_ = 384; value->name_ = "WaterExternal.3";
    return value;
}
WaterExternalField ready(const std::shared_ptr<WaterExternalChannel>& value) {
    Ticket ticket;
    require(value->transport_->markVulkanReleaseSubmitted(0, 7, &ticket), "prepare ready release");
    require(value->transport_->ownership.releaseFromOpenCl(0, ticket), "prepare ready publication");
    epi_sculpt::ExperimentExternalLease lease{0, 3, ticket.epoch};
    value->ready_ = WaterExternalChannel::Ready{lease, 7}; value->nextTicket_ = 7;
    return {lease, {16, 32}, 128, value};
}
void noRecords(const WaterLoop& loop) {
    require(loop.m_submitCommits.empty() && loop.m_externalSignals.empty() &&
            loop.m_externalWaits.empty(), "water refusal appended native records");
}
void readCleanup(const WaterExternalChannel& value) {
    require(value.transport_->quarantines == 1 && value.transport_->staleQuarantines == 0,
            "read cleanup once");
    require(!value.ready_ && value.transport_->state(0) == SlotState::Unavailable,
            "read failure invalidates ready epoch");
}

void armCases() {
    for (int mode = 0; mode < 6; ++mode) {
        WaterLoop loop; mgfx::Engine engine(loop); auto value = channel(engine);
        SettleOnExit settle{loop};
        if (mode == 2) loop.occupyStorage();
        if (mode == 3) loop.loseRecordingAfterPreflight = true;
        if (mode == 4) loop.m_submissionBudget.maxCommitCallbacks = 0;
        bool result = false, threw = false;
        try { result = value->arm(engine); }
        catch (const std::logic_error& error) {
            require(std::string(error.what()) == "Submit callbacks require active frame recording",
                    "arm registration diagnostic"); threw = true;
        }
        if (mode == 2 || mode == 3) {
            require(value->scheduledArms_ == 0 && !value->scheduled_[0],
                    mode == 2 ? "arm rollback once" : "arm exception rollback");
            require(!result && threw == (mode == 3) && value->armedCount_ == 0 &&
                    value->transport_->releaseCalls == 0 && value->nextTicket_ == 2 && !value->faulted_,
                    "arm refusal consumes one ticket only");
            noRecords(loop);
        } else if (mode == 4) {
            require(result && !threw && value->scheduledArms_ == 0 && value->nextTicket_ == 1,
                    "arm backpressure is held without ticket consumption"); noRecords(loop);
        } else {
            require(result && !threw && value->scheduledArms_ == 2 && value->armedCount_ == 0 &&
                    value->transport_->releaseCalls == 0 && loop.m_submitCommits.size() == 2 &&
                    loop.m_externalSignals.size() == 2 && value->nextTicket_ == 3,
                    "arm recording is not acceptance");
            if (mode == 5) value->faulted_ = true;
            loop.settle(mode != 1); loop.settle(false);
            require(value->scheduledArms_ == 0 && !value->scheduled_[0] && !value->scheduled_[1],
                    "arm scheduled entries settle once");
            if (mode == 1)
                require(value->armedCount_ == 0 && value->transport_->releaseCalls == 0,
                        "rejected arm no release");
            else if (mode == 5)
                require(value->armedCount_ == 0 && value->transport_->quarantines == 2 &&
                        value->transport_->staleQuarantines == 0 && !value->arm(engine),
                        "faulted arm drains accepted callbacks without rearming");
            else {
                require(value->armedCount_ == 2 && value->transport_->releaseCalls == 2 &&
                        value->transport_->quarantines == 0, "accepted arm releases once per slot");
                require(value->arm(engine) && loop.m_externalSignals.size() == 2,
                        "two-slot pipeline admits no additional arm");
            }
        }
    }
}

void readCases() {
    for (int mode = 0; mode < 12; ++mode) {
        WaterLoop loop; loop.expectedSignalStage = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        mgfx::Engine engine(loop); auto value = channel(engine); auto field = ready(value);
        SettleOnExit settle{loop};
        if (mode == 2) loop.occupyStorage();
        if (mode == 3) loop.loseRecordingAfterPreflight = true;
        if (mode == 4) engine.invalidView = true;
        if (mode == 5) engine.retainViewAllowed = false;
        if (mode == 6) engine.throwView = true;
        if (mode == 7) value->nextTicket_ = std::numeric_limits<std::uint64_t>::max();
        if (mode == 8) loop.m_submissionBudget.maxCommitCallbacks = 0;
        if (mode == 9) engine.retainAllowed = false;
        if (mode == 10) value->transport_->acquireAllowed = false;
        std::optional<epi_sculpt::water::WaterNativeRead> result;
        bool threw = false;
        try { result = value->acquire(engine, field); }
        catch (const std::exception& error) {
            const std::string expected = mode == 3 ? "Submit callbacks require active frame recording"
                                                   : "view allocation failure";
            require(std::string(error.what()) == expected, "read preparation diagnostic"); threw = true;
        }
        if (mode == 0 || mode == 1 || mode == 11) {
            require(result && !threw && value->ready_ && value->transport_->quarantines == 0 &&
                    value->transport_->state(0) == SlotState::VulkanReading,
                    "queued read remains pending");
            require(value->frameAttempt_ == engine.attempt && value->frameView_.validFor(engine) &&
                    value->nextTicket_ == 8 && loop.m_submitCommits.size() == 1 &&
                    loop.m_externalWaits.size() == 1 && loop.m_externalSignals.size() == 1,
                    "queued read publishes frame-local view only");
            auto region = field; region.region = {48, 16};
            const auto same = value->acquire(engine, region);
            require(same && same->graphName == result->graphName && same->regionOffset == 48 &&
                    same->regionBytes == 16 && same->allocationBytes == 128 &&
                    engine.selections == 1 && value->transport_->acquires == 1 &&
                    loop.m_submitCommits.size() == 1 && loop.m_externalWaits.size() == 1 &&
                    loop.m_externalSignals.size() == 1, "same-frame shared read");
            if (mode == 11) value->transport_->releaseAllowed = false;
            loop.settle(mode != 1); loop.settle(false);
            require(!value->ready_ && !value->frameView_.validFor(engine),
                    "settled view has no obsolete read permission");
            if (mode == 0)
                require(value->armedCount_ == 1 && value->armed_[0].ticket.generation == 8 &&
                        value->transport_->state(0) == SlotState::OpenClWriting && !value->faulted_,
                        "accepted read recycles its next ticket once");
            else { readCleanup(*value); require(value->faulted_ == (mode == 11), "release failure fault policy"); }
        } else if (mode >= 8) {
            require(!result && !threw && value->ready_ && value->nextTicket_ == 7 &&
                    value->transport_->quarantines == 0 && value->transport_->state(0) == SlotState::OpenClReleased,
                    "read admission refusal preserves publication"); noRecords(loop);
        } else {
            readCleanup(*value);
            require(!result && threw == (mode == 3 || mode == 6) && value->frameAttempt_ == 0 &&
                    !value->frameView_.validFor(engine), "read refusal publishes no frame view");
            const auto expected = mode == 7 ? std::numeric_limits<std::uint64_t>::max()
                                           : (mode == 2 || mode == 3 ? 8U : 7U);
            require(value->nextTicket_ == expected && value->faulted_ == (mode == 7),
                    "failed read ticket gap and fault policy"); noRecords(loop);
        }
    }
}

void fieldAdmissionAndLifetime() {
    WaterLoop loop; mgfx::Engine engine(loop); auto value = channel(engine); auto field = ready(value);
    SettleOnExit settle{loop};
    for (int mode = 0; mode < 7; ++mode) {
        auto invalid = field;
        if (mode == 0) invalid.owner.reset();
        if (mode == 1) ++invalid.lease.readySerial;
        if (mode == 2) ++invalid.lease.allocationGeneration;
        if (mode == 3) ++invalid.allocationBytes;
        if (mode == 4) invalid.region = {127, 2};
        if (mode == 5) invalid.region.byteSize = 0;
        if (mode == 6) loop.m_frameActive = false;
        require(!value->acquire(engine, invalid) && value->ready_ && value->transport_->acquires == 0 &&
                value->transport_->quarantines == 0 && engine.retainCalls == 0,
                "invalid water field rejected before ownership");
        loop.m_frameActive = true; noRecords(loop);
    }
    // Arm closures retain their channel independently of the application owner.
    auto retained = channel(engine);
    std::weak_ptr<WaterExternalChannel> weak = retained;
    require(retained->arm(engine), "lifetime arm");
    engine.retained.clear(); retained.reset();
    require(!weak.expired(), "queued callback retains channel");
    loop.settle(false);
    require(weak.expired(), "settled callback releases channel");
}

int main() try {
    methodsRecycleCases();
#ifndef METHODS_RECYCLE_ONLY
    setupCases(); armCases(); readCases(); fieldAdmissionAndLifetime();
    std::cout << "PASS water channel and Methods recycle: 6 arm outcomes, 12 read outcomes, field admission, "
                 "same-frame reuse, exact epoch cleanup and retained callback lifetime\n";
#else
    std::cout << "PASS Methods accepted/rejected atomic recycle and exact ticket quarantine\n";
#endif
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}

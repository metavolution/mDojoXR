// Current consumer bodies, actual FrameLoop closure adapter and real slot state.
#include "external_submit_fixture.h"
#include "EpiFeedbackFieldDelivery.h"

using Loop = mgfx::vk::FrameLoop;
using SlotState = epi_sculpt::SculptureExternalSlotState;
using Ticket = epi_sculpt::SculptureExternalSlotTicket;
using epi::FeedbackFieldDelivery;
using epi::FeedbackFieldExternalLease;

namespace mgfx {
class Engine {
    Loop& loop_;
public:
    explicit Engine(Loop& loop) : loop_(loop) {}
    Loop& frameLoop() { return loop_; }
};
class Drawable {
    Engine& engine_;
public:
    explicit Drawable(Engine& engine) : engine_(engine) {}
    Engine& engine() { return engine_; }
};
namespace vk {
struct Semaphore {
    VkSemaphore value;
    explicit Semaphore(VkSemaphore handle) : value(handle) {}
    VkSemaphore handle() const { return value; }
};
}
}

// Transport operations stop at the host boundary; exact epoch invalidation is
// the real shared state machine. These are not Vulkan completion observations.
struct TestTransport {
    enum class VulkanReadState { Rejected, Ready, Resident };
    epi_sculpt::SculptureExternalSlotOwnership<3> ownership;
    FeedbackFieldDelivery field;
    unsigned quarantines = 0, staleQuarantines = 0, begins = 0;
    bool descriptorAvailable = true;
    explicit TestTransport(std::uint64_t generation = 7) {
        std::uint64_t epoch = 0;
        require(ownership.releaseFromVulkan(0, &epoch), "prepare release");
        const Ticket ticket{generation, epoch};
        require(ownership.acquireForOpenCl(0, ticket), "prepare compute");
        require(ownership.releaseFromOpenCl(0, ticket), "prepare publication");
        field.descriptor.generation = generation;
        field.descriptor.resetEpoch = 4;
        field.descriptor.width = field.descriptor.height = 16;
        field.transport = epi::FeedbackFieldTransport::ExternalMemory;
        field.externalLease = FeedbackFieldExternalLease{0, 3, epoch};
    }
    Ticket ticket(const FeedbackFieldDelivery& value) const {
        return {value.descriptor.generation, value.externalLease->readySerial};
    }
    VulkanReadState probeVulkanRead(const FeedbackFieldDelivery& value) const {
        if (!value.externalLease || value.externalLease->slotIndex != 0 ||
            value.externalLease->allocationGeneration != 3 || value.descriptor.resetEpoch != 4)
            return VulkanReadState::Rejected;
        const auto identity = ticket(value);
        if (ownership.readyForVulkan(0, identity)) return VulkanReadState::Ready;
        if (ownership.vulkanResident(0, identity)) return VulkanReadState::Resident;
        return VulkanReadState::Rejected;
    }
    VulkanReadState beginVulkanRead(const FeedbackFieldDelivery& value) {
        ++begins;
        const auto before = probeVulkanRead(value);
        if (before == VulkanReadState::Ready && !ownership.acquireForVulkan(0, ticket(value)))
            return VulkanReadState::Rejected;
        return before;
    }
    std::optional<int> descriptorFor(const FeedbackFieldDelivery& value) const {
        if (!descriptorAvailable || probeVulkanRead(value) != VulkanReadState::Resident) return {};
        return 1;
    }
    bool quarantine(std::uint32_t index, Ticket identity) noexcept {
        ++quarantines;
        const bool result = ownership.quarantine(index, identity);
        if (!result) ++staleQuarantines;
        return result;
    }
    bool quarantine(const FeedbackFieldDelivery& value) noexcept {
        return quarantine(value.externalLease->slotIndex, ticket(value));
    }
    VkSemaphore openClReadySemaphore(std::size_t index) const {
        require(index == 0, "ready slot identity"); return 11;
    }
    SlotState state() const {
        epi_sculpt::SculptureExternalSlotSnapshot snapshot;
        require(ownership.inspect(0, &snapshot), "inspect slot"); return snapshot.state;
    }
};

namespace epi_sculpt {
struct SculptureSnapshotDelivery {
    std::uint32_t slotIndex;
    std::uint64_t generation, ownershipEpoch;
};
struct TestProducer {
    TestTransport& transport;
    unsigned releases = 0;
    bool releaseExternalDelivery(const SculptureSnapshotDelivery& delivery) noexcept {
        ++releases;
        return transport.ownership.releaseFromVulkanRead(delivery.slotIndex,
            {delivery.generation, delivery.ownershipEpoch});
    }
    void cancelExternalDelivery(const SculptureSnapshotDelivery& delivery) noexcept {
        static_cast<void>(transport.quarantine(delivery.slotIndex,
            {delivery.generation, delivery.ownershipEpoch}));
    }
};
struct TestGpu {
    struct Semaphores {
        std::unique_ptr<mgfx::vk::Semaphore> openClRelease = std::make_unique<mgfx::vk::Semaphore>(11);
        std::unique_ptr<mgfx::vk::Semaphore> vulkanRelease = std::make_unique<mgfx::vk::Semaphore>(12);
    };
    std::array<Semaphores, 1> externalSemaphores;
};
#include "sync_helper.inc"
class SculptureRenderBridge {
public:
    TestProducer* externalProducer_;
    std::unique_ptr<TestGpu> gpu_ = std::make_unique<TestGpu>();
    explicit SculptureRenderBridge(TestProducer& producer) : externalProducer_(&producer) {}
    void enqueueAcquiredExternalDeliveryHandoff(mgfx::Drawable&, const SculptureSnapshotDelivery&);
};
#include "compact_handoff.inc"
}

void reliefHandoff(Loop& frameLoop, TestTransport* transport,
                   const FeedbackFieldDelivery& field, bool needsReadyWait = true) {
    const auto ringIndex = field.externalLease->slotIndex;
#include "relief_handoff.inc"
}

using VulkanFeedbackExternalTransport = TestTransport;
struct FlatPresenter {
    enum class ExternalSelection : std::uint8_t { Selected, Invalid, Budget };
    enum class DescriptorSource { None, External };
    struct Slot {
        TestTransport* pendingExternalTransport = nullptr;
        Ticket pendingExternalTicket{};
        std::uint32_t pendingExternalSlot = FeedbackFieldExternalLease::kInvalidSlot;
        bool externalPending = false;
        DescriptorSource descriptorSource = DescriptorSource::None;
    };
    Loop& loop;
    TestTransport* externalTransport;
    std::uint64_t externalAcquisitions = 0;
    unsigned bindings = 0;
    std::function<void()> onBind;
    void bindDescriptor(Slot& slot, int, DescriptorSource source) {
        ++bindings; slot.descriptorSource = source;
        if (onBind) onBind();
    }
#include "flat_select.inc"
};

// Settle while all callback-captured fixture objects still live, including when
// an assertion fails. FrameLoop's real settlement body clears its callback list.
struct SettleOnExit { Loop& loop; ~SettleOnExit() { loop.settle(false); } };
void noRecords(const Loop& loop) {
    require(loop.m_submitCommits.empty() && loop.m_externalWaits.empty() &&
            loop.m_externalSignals.empty(), "refusal appended semaphore/callback records");
}
void singleCleanup(const TestTransport& transport, const char* message) {
    require(transport.quarantines == 1 && transport.staleQuarantines == 0, message);
    require(transport.state() == SlotState::Unavailable, "cleanup invalidates exact epoch");
}
void clearPending(const FlatPresenter::Slot& slot) {
    require(!slot.externalPending && slot.pendingExternalTransport == nullptr &&
            slot.pendingExternalTicket.generation == 0 && slot.pendingExternalTicket.epoch == 0 &&
            slot.pendingExternalSlot == FeedbackFieldExternalLease::kInvalidSlot,
            "flat pending identity cleared");
}

void compactCases() {
    for (int mode = 0; mode < 4; ++mode) {
        TestTransport transport;
        epi_sculpt::TestProducer producer{transport};
        Loop loop; loop.expectedWaitStage = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
        mgfx::Engine engine(loop); mgfx::Drawable draw(engine);
        epi_sculpt::SculptureRenderBridge bridge(producer);
        SettleOnExit settle{loop};
        require(transport.beginVulkanRead(transport.field) == TestTransport::VulkanReadState::Ready,
                "compact acquisition");
        const epi_sculpt::SculptureSnapshotDelivery delivery{0, 7, transport.field.externalLease->readySerial};
        if (mode == 2) loop.occupyStorage();
        if (mode == 3) loop.m_recording = false;
        std::string error;
        try { bridge.enqueueAcquiredExternalDeliveryHandoff(draw, delivery); }
        catch (const std::logic_error& failure) { error = failure.what(); }
        if (mode >= 2) {
            singleCleanup(transport, "compact single cleanup"); noRecords(loop);
            require(error == (mode == 2 ? "compact external commit capacity changed after preflight"
                : "Submit callbacks require active frame recording"), "compact refusal diagnostics");
            require(producer.releases == 0, "refusal released compact delivery");
        } else {
            require(error.empty() && transport.quarantines == 0 && producer.releases == 0 &&
                    transport.state() == SlotState::VulkanReading, "compact queued ownership");
            require(loop.m_submitCommits.size() == 1 && loop.m_externalWaits.size() == 1 &&
                    loop.m_externalSignals.size() == 1, "compact handoff records");
            loop.settle(mode == 0); loop.settle(false);
            if (mode == 0)
                require(producer.releases == 1 && transport.quarantines == 0 &&
                        transport.state() == SlotState::VulkanOwned, "compact accepted release once");
            else singleCleanup(transport, "compact single cleanup");
        }
    }
}

void reliefCases() {
    for (int mode = 0; mode < 5; ++mode) {
        TestTransport transport; Loop loop;
        loop.expectedWaitStage = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT;
        SettleOnExit settle{loop};
        require(transport.beginVulkanRead(transport.field) == TestTransport::VulkanReadState::Ready,
                "relief acquisition");
        if (mode == 2) loop.occupyStorage();
        if (mode == 3) loop.m_recording = false;
        std::string error;
        try { reliefHandoff(loop, &transport, transport.field, mode != 4); }
        catch (const std::logic_error& failure) { error = failure.what(); }
        if (mode >= 2 && mode != 4) {
            singleCleanup(transport, "relief single cleanup"); noRecords(loop);
            require(error == (mode == 2 ? "canonical feedback commit capacity changed after preflight"
                : "Submit callbacks require active frame recording"), "relief refusal diagnostics");
        } else if (mode == 4) {
            noRecords(loop);
            require(error.empty() && transport.quarantines == 0 &&
                    transport.state() == SlotState::VulkanReading, "resident relief adds no handoff");
        } else {
            require(error.empty() && transport.quarantines == 0 &&
                    loop.m_submitCommits.size() == 1 && loop.m_externalWaits.size() == 1 &&
                    loop.m_externalSignals.empty(), "relief queued records");
            loop.settle(mode == 0); loop.settle(false);
            if (mode == 0)
                require(transport.state() == SlotState::VulkanReading && transport.quarantines == 0,
                        "accepted relief remains resident");
            else singleCleanup(transport, "relief single cleanup");
        }
    }
}

void flatCases() {
    using Selection = FlatPresenter::ExternalSelection;
    for (int mode = 0; mode < 4; ++mode) {
        TestTransport transport, replacement(9);
        FlatPresenter::Slot slot;
        Loop loop; loop.expectedWaitStage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        FlatPresenter presenter{loop, &transport, 0, 0, {}};
        SettleOnExit settle{loop};
        if (mode == 2) loop.occupyStorage();
        // The real adapter throws before transfer when recording becomes inactive.
        // Inject after admission/binding so selectExternal reaches that exception.
        if (mode == 3) presenter.onBind = [&] { loop.m_recording = false; };
        Selection result = Selection::Invalid;
        bool threw = false;
        try { result = presenter.selectExternal(slot, transport.field); }
        catch (const std::logic_error& error) {
            require(std::string(error.what()) == "Submit callbacks require active frame recording",
                    "flat registration diagnostic"); threw = true;
        }
        require(presenter.externalAcquisitions == 0, "flat pending acquisition count");
        if (mode >= 2) {
            require(threw == (mode == 3) && (threw || result == Selection::Budget), "flat refusal outcome");
            singleCleanup(transport, "flat single cleanup"); noRecords(loop); clearPending(slot);
            // The same frame slot can subsequently carry another exact identity.
            for (auto& storage : loop.m_inlineSubmitCommitSlots) storage.resolve(false);
            loop.m_recording = true; presenter.onBind = {}; presenter.externalTransport = &replacement;
            require(presenter.selectExternal(slot, replacement.field) == Selection::Selected,
                    "flat frame-slot identity reuse");
            loop.settle(true); clearPending(slot);
            require(presenter.externalAcquisitions == 1 && replacement.quarantines == 0,
                    "flat replacement accepted once");
        } else {
            require(!threw && result == Selection::Selected && slot.externalPending &&
                    slot.pendingExternalTransport == &transport &&
                    slot.pendingExternalTicket.generation == transport.field.descriptor.generation &&
                    slot.pendingExternalTicket.epoch == transport.field.externalLease->readySerial &&
                    slot.pendingExternalSlot == 0 && transport.quarantines == 0,
                    "flat selected pending identity");
            require(loop.m_submitCommits.size() == 1 && loop.m_externalWaits.size() == 1 &&
                    loop.m_externalSignals.empty(), "flat queued records");
            loop.settle(mode == 0); loop.settle(false); clearPending(slot);
            if (mode == 0) {
                require(presenter.externalAcquisitions == 1 && transport.quarantines == 0,
                        "flat accepted acquisition once");
                for (int repeat = 0; repeat < 2; ++repeat)
                    require(presenter.selectExternal(slot, transport.field) == Selection::Selected,
                            "resident reuse selected");
                clearPending(slot);
                require(presenter.externalAcquisitions == 1 && loop.m_submitCommits.empty() &&
                        loop.m_externalWaits.size() == 1 && presenter.bindings == 3,
                        "resident reuse adds no acquisition or wait");
            } else {
                singleCleanup(transport, "flat single cleanup");
                require(presenter.externalAcquisitions == 0, "flat rejected acquisition count");
            }
        }
    }
    TestTransport transport; FlatPresenter::Slot slot; Loop loop;
    FlatPresenter presenter{loop, &transport, 0, 0, {}}; SettleOnExit settle{loop};
    loop.m_submissionBudget.maxCommitCallbacks = 0;
    require(presenter.selectExternal(slot, transport.field) == Selection::Budget &&
            transport.begins == 0 && transport.quarantines == 0, "flat preflight preserves publication");
    noRecords(loop); clearPending(slot);
    loop.m_submissionBudget.maxCommitCallbacks = 8;
    auto stale = transport.field; ++stale.externalLease->readySerial;
    require(presenter.selectExternal(slot, stale) == Selection::Invalid && transport.begins == 0,
            "flat rejects stale epoch before acquisition");
    noRecords(loop); clearPending(slot);
}

int main() try {
    compactCases(); reliefCases(); flatCases();
    std::cout << "PASS compact/relief/flat consumer refusal, exception and queued settlement; "
                 "exact epochs, diagnostics, pending identity and resident reuse\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}

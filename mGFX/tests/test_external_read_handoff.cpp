// Production routing + production callback storage over a host-only device boundary.
#include "external_submit_fixture.h"

namespace epi_sculpt {
// Only the native transport's ring bound is needed by the header's cursor.
struct ExperimentResourceExternalTransport { static constexpr std::size_t kSlotCount = 3; };
}
#include "handoff.inc"

using namespace epi_sculpt;
using Loop = mgfx::vk::FrameLoop;
using State = SculptureExternalSlotState;

struct Lease { std::uint32_t slotIndex = 0; SculptureExternalSlotTicket ticket{}; };
struct Transport {
    SculptureExternalSlotOwnership<3> ownership;
    Lease lease;
    mgfx::vk::Buffer buffer;
    unsigned quarantines = 0, staleQuarantines = 0, releases = 0, recycles = 0;
    bool releaseAllowed = true, recycleAllowed = true, bufferAvailable = true;
    std::function<void()> onAcquire;
    Transport() {
        std::uint64_t epoch = 0;
        require(ownership.releaseFromVulkan(0, &epoch), "initial release");
        lease.ticket = {7, epoch};
        require(ownership.acquireForOpenCl(0, lease.ticket), "initial CL acquisition");
        require(ownership.releaseFromOpenCl(0, lease.ticket), "initial CL publication");
    }
    bool acquireForVulkanRead(const Lease& value, std::uint64_t generation) {
        require(generation == value.ticket.generation, "acquired generation");
        const bool result = ownership.acquireForVulkan(value.slotIndex, value.ticket);
        if (result && onAcquire) onAcquire();
        return result;
    }
    bool quarantine(const Lease& value, std::uint64_t generation) {
        require(generation == value.ticket.generation, "quarantine generation");
        ++quarantines;
        const bool result = ownership.quarantine(value.slotIndex, value.ticket);
        if (!result) ++staleQuarantines;
        return result;
    }
    bool quarantineTicket(std::uint32_t slot, SculptureExternalSlotTicket ticket) {
        ++quarantines;
        const bool result = ownership.quarantine(slot, ticket);
        if (!result) ++staleQuarantines;
        return result;
    }
    bool releaseVulkanReadSubmitted(const Lease& value, std::uint64_t generation) {
        require(generation == value.ticket.generation, "release generation");
        ++releases;
        return releaseAllowed && ownership.releaseFromVulkanRead(value.slotIndex, value.ticket);
    }
    bool markVulkanReleaseSubmitted(std::uint32_t slot, std::uint64_t generation,
                                   SculptureExternalSlotTicket* ticket) {
        ++recycles;
        if (!recycleAllowed) return false;
        std::uint64_t epoch = 0;
        if (!ownership.releaseFromVulkan(slot, &epoch)) return false;
        *ticket = {generation, epoch};
        return ownership.acquireForOpenCl(slot, *ticket);
    }
    bool recycleVulkanReadSubmitted(const Lease& value, std::uint64_t generation,
                                    std::uint64_t nextGeneration, SculptureExternalSlotTicket* ticket) {
        require(generation == value.ticket.generation, "recycled generation");
        ++releases; ++recycles;
        return releaseAllowed && recycleAllowed && ownership.recycleFromVulkanRead(
            value.slotIndex, value.ticket, nextGeneration, ticket);
    }
    const mgfx::vk::Buffer* bufferFor(const Lease&, std::uint64_t) {
        return bufferAvailable ? &buffer : nullptr;
    }
    VkSemaphore openClReadySemaphore(std::uint32_t slot) { require(slot == 0, "wait slot"); return 11; }
    VkSemaphore vulkanReleaseSemaphore(std::uint32_t slot) { require(slot == 0, "signal slot"); return 12; }
    State state() const {
        SculptureExternalSlotSnapshot snapshot;
        require(ownership.inspect(0, &snapshot), "inspect slot"); return snapshot.state;
    }
};
struct Ring {};
struct Producer {
    struct Work { Ring* ring; std::uint32_t slot; SculptureExternalSlotTicket ticket; };
    unsigned binds = 0;
    bool bindAllowed = true;
    std::uint64_t acceptedGeneration = 7;
    double acceptedTime = 1.25;
    bool tryBindExternalWork(Work work) {
        require(work.ring && work.slot == 0 && work.ticket.generation == 8, "future work identity");
        ++binds; return bindAllowed;
    }
};
struct Failure {
    std::unique_ptr<unsigned*> calls;
    explicit Failure(unsigned& target) : calls(std::make_unique<unsigned*>(&target)) {}
    Failure(Failure&&) = default;
    Failure(const Failure&) = delete;
    void operator()() { require(bool(calls), "moved failure callable used"); ++**calls; }
};

void singleQuarantine(const Transport& transport) {
    require(transport.quarantines == 1 && transport.staleQuarantines == 0,
            "single quarantine");
    require(transport.state() == State::Unavailable, "quarantine terminal state");
}
void noRecords(const Loop& loop) {
    require(loop.m_submitCommits.empty() && loop.m_externalWaits.empty() &&
            loop.m_externalSignals.empty(), "refusal appended native records");
}
void recorded(const Loop& loop) {
    require(loop.m_submitCommits.size() == 1 && loop.m_externalWaits.size() == 1 &&
            loop.m_externalSignals.size() == 1, "one callback/wait/signal pair");
}

void frameAdapterContract() {
    for (int mode = 0; mode < 2; ++mode) {
        Loop loop; unsigned calls = 0;
        if (mode == 0) loop.occupyStorage();
        else loop.m_submissionBudget.maxCommitCallbacks = 0;
        require(!loop.enqueueSubmitCommit([&](bool accepted) {
            require(!accepted, "refused callback accepted"); ++calls;
        }), "adapter refused");
        require(calls == 1, "inline refusal settlement");
        noRecords(loop);
    }
    struct ThrowOnMove {
        unsigned* calls;
        explicit ThrowOnMove(unsigned& count) : calls(&count) {}
        ThrowOnMove(ThrowOnMove&&) { throw std::runtime_error("storage construction"); }
        void operator()(bool accepted) { require(!accepted, "storage failure accepted"); ++*calls; }
    };
    Loop loop; unsigned calls = 0;
    ThrowOnMove failure(calls);
    require(!loop.enqueueSubmitCommit(std::move(failure)), "storage construction refusal");
    require(calls == 1, "storage failure settlement");
    noRecords(loop);
    loop.m_recording = false;
    bool threw = false;
    try { static_cast<void>(loop.enqueueSubmitCommit([&](bool) { ++calls; })); }
    catch (const std::logic_error&) { threw = true; }
    require(threw && calls == 1, "pre-transfer throw must not invoke callback");
}

void deferredAndCompletion() {
    for (bool capacity : {false, true}) {
        Loop loop; Transport transport; Ring ring; Producer producer; unsigned failures = 0;
        require(transport.acquireForVulkanRead(transport.lease, 7), "read acquisition");
        Failure failure(failures);
        if (!capacity) loop.m_submissionBudget.maxCommitCallbacks = 0;
        const auto outcome = scheduleExternalVulkanReadRecycle(transport, ring, producer,
            transport.lease, 7, capacity ? 0 : 8, loop, std::move(failure));
        require(outcome == ExperimentExternalReadSchedule::Deferred && failure.calls &&
                failures == 0 && transport.quarantines == 0 &&
                transport.state() == State::VulkanReading, "deferral preserves local ownership/callable");
        noRecords(loop);
        loop.m_submissionBudget.maxCommitCallbacks = 8;
        require(scheduleExternalVulkanReadCompletion(transport, transport.lease, 7,
                loop, std::move(failure)), "deferred completion fallback");
        recorded(loop); loop.settle(true); loop.settle(false);
        require(transport.releases == 1 && transport.quarantines == 0 && failures == 0,
                "completion accepted once");
    }
    for (int mode = 0; mode < 4; ++mode) {
        Loop loop; Transport transport; unsigned failures = 0;
        require(transport.acquireForVulkanRead(transport.lease, 7), "read acquisition");
        if (mode == 0) loop.m_submissionBudget.maxCommitCallbacks = 0;
        if (mode == 1) loop.occupyStorage();
        if (mode == 3) transport.releaseAllowed = false;
        const bool queued = scheduleExternalVulkanReadCompletion(transport, transport.lease,
            7, loop, Failure(failures));
        require(queued == (mode >= 2), "completion queued result");
        if (queued) { recorded(loop); loop.settle(mode == 3); }
        else noRecords(loop);
        singleQuarantine(transport); require(failures == 1, "completion failure once");
    }
}

void queuedRecycle() {
    for (int mode = 0; mode < 5; ++mode) {
        Loop loop; Transport transport; Ring ring; Producer producer; unsigned failures = 0;
        require(transport.acquireForVulkanRead(transport.lease, 7), "read acquisition");
        transport.recycleAllowed = mode != 2; producer.bindAllowed = mode != 3;
        transport.releaseAllowed = mode != 4;
        const auto result = scheduleExternalVulkanReadRecycle(transport, ring, producer,
            transport.lease, 7, 8, loop, Failure(failures));
        require(result == ExperimentExternalReadSchedule::Queued, "recycle queued"); recorded(loop);
        require(producer.binds == 0 && transport.recycles == 0 && transport.quarantines == 0,
                "queued is not accepted");
        loop.settle(mode != 1); loop.settle(false);
        if (mode == 0) {
            require(producer.binds == 1 && failures == 0 && transport.quarantines == 0 &&
                    transport.state() == State::OpenClWriting, "accepted recycle");
            SculptureExternalSlotSnapshot snapshot{};
            require(transport.ownership.inspect(0, &snapshot) && snapshot.ticket.generation == 8 &&
                    snapshot.ticket.epoch == transport.lease.ticket.epoch + 1, "recycle ticket advance");
            require(!transport.ownership.vulkanResident(0, transport.lease.ticket), "old read ticket invalidated");
        } else { singleQuarantine(transport); require(failures == 1, "recycle failure once"); }
        require(producer.acceptedGeneration == 7 && producer.acceptedTime == 1.25,
                "recording cannot advance mathematics");
    }
    // Real slot ledger rejects invalid/stale reservations without mutating the
    // live read; the current ticket remains available for quarantine.
    Transport transport;
    require(transport.acquireForVulkanRead(transport.lease, 7), "ledger read acquisition");
    SculptureExternalSlotTicket next{};
    require(!transport.ownership.recycleFromVulkanRead(0, transport.lease.ticket, 0, &next), "zero generation rejected");
    auto stale = transport.lease.ticket; ++stale.epoch;
    require(!transport.ownership.recycleFromVulkanRead(0, stale, 8, &next), "stale ticket rejected");
    require(transport.state() == State::VulkanReading &&
            transport.ownership.vulkanResident(0, transport.lease.ticket), "failed recycle preserves read");
    require(transport.quarantine(transport.lease, 7), "failed recycle remains quarantinable");
}

enum class Wrapper { Retire, Rebuild, RebuildDefault, Recycle };
bool wrapped(Wrapper which, Transport& transport, Ring& ring, Producer& producer,
             Loop& loop, ExperimentExternalReservationCursor& cursor, unsigned& failures) {
    const auto rebuild = [](const mgfx::vk::Buffer&) { return true; };
    switch (which) {
    case Wrapper::Retire:
        return retireSupersededExternalGeneration(transport, ring, producer,
            transport.lease, 7, loop, cursor);
    case Wrapper::Rebuild:
        return rebuildFromExternalVulkanRead(transport, transport.lease, 7, loop,
            rebuild, Failure(failures));
    case Wrapper::RebuildDefault:
        return rebuildFromExternalVulkanRead(transport, transport.lease, 7, loop, rebuild);
    case Wrapper::Recycle:
        return rebuildFromExternalVulkanReadAndRecycle(transport, ring, producer,
            transport.lease, 7, loop, cursor, rebuild, Failure(failures));
    }
    throw std::runtime_error("unknown wrapper");
}

void wrapperMatrix() {
    for (auto which : {Wrapper::Retire, Wrapper::Rebuild, Wrapper::RebuildDefault, Wrapper::Recycle}) {
        for (int mode = 0; mode < 6; ++mode) {
            Loop loop; Transport transport; Ring ring; Producer producer; unsigned failures = 0;
            ExperimentExternalReservationCursor cursor{8, 1};
            if (mode == 0) loop.occupyStorage(); // Preflight passes, actual closure storage refuses.
            if (mode == 1) transport.onAcquire = [&] { loop.m_submissionBudget.maxExternalSemaphores = 0; };
            if (mode == 2) loop.m_submissionBudget.maxCommitCallbacks = 0; // No acquisition yet.
            if (mode == 5) cursor.remaining = 0; // No-reservation completion fallback.
            const bool result = wrapped(which, transport, ring, producer, loop, cursor, failures);
            const bool recycling = which == Wrapper::Retire || which == Wrapper::Recycle;
            if (mode < 3) {
                require(!result, "wrapper refusal"); noRecords(loop);
                require(cursor.nextGeneration == 8 && cursor.remaining == 1, "reservation rollback");
                if (mode == 2) {
                    require(transport.state() == State::OpenClReleased && transport.quarantines == 0,
                            "preflight refusal keeps publication retryable");
                } else {
                    singleQuarantine(transport);
                    if (which == Wrapper::Rebuild || which == Wrapper::Recycle)
                        require(failures == 1, "wrapper failure callback once");
                }
            } else {
                require(result, "wrapper queued"); recorded(loop);
                require(transport.quarantines == 0 && producer.binds == 0, "wrapper pending");
                require(cursor.remaining == (mode == 5 || recycling ? 0U : 1U), "queued reservation");
                loop.settle(mode != 4); loop.settle(false);
                if (mode == 4) singleQuarantine(transport);
                else require(transport.quarantines == 0 &&
                             transport.state() == (recycling && mode != 5 ? State::OpenClWriting : State::VulkanOwned),
                             "wrapper accepted state");
            }
            require(producer.acceptedGeneration == 7 && producer.acceptedTime == 1.25,
                    "wrapper changed accepted mathematics");
        }
    }
}

void exhaustedGenerationRollback() {
    Loop loop; Transport transport; Ring ring; Producer producer; unsigned failures = 0;
    loop.occupyStorage();
    ExperimentExternalReservationCursor cursor{std::numeric_limits<std::uint64_t>::max(), 1};
    require(!wrapped(Wrapper::Recycle, transport, ring, producer, loop, cursor, failures), "terminal refusal");
    singleQuarantine(transport);
    require(cursor.nextGeneration == std::numeric_limits<std::uint64_t>::max() && cursor.remaining == 1,
            "terminal reservation rollback");
}

int main() try {
    frameAdapterContract();
    deferredAndCompletion();
    queuedRecycle();
    wrapperMatrix();
    exhaustedGenerationRollback();
    std::cout << "PASS external-read routing: actual FrameLoop storage/budget/settlement, "
                 "defer/fallback, 4 wrappers x 6 outcomes, exact lease quarantine and generation rollback\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n'; return 1;
}

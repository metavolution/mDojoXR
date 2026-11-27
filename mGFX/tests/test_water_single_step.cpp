// The runner injects verbatim channel methods and Island host advancement code.
// Real session/producer contracts are linked; only the native transport is fake.
#include "water/WaterBodySession.h"
#include "water/WaterObservationAttempt.h"
#include "water/WaterSingleStepResult.h"
#include "water/WaterChannelHealth.h"
#include "island01/IslandWaterTransportFault.h"
#include "island01/IslandElapsedCredit.h"
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace water = epi_sculpt::water;
using epi_sculpt::ExperimentExternalLease;
using epi_sculpt::SculptureExternalSlotTicket;

namespace epi_sculpt::water {
struct TestTransport {
    bool stale = false, writeFailure = false;
    unsigned quarantines = 0, admissionChecks = 0, writes = 0;
    static constexpr std::uint32_t kSlotCount = epi_sculpt::kExperimentExternalSlotCount;
    struct Config { std::uint64_t allocationGeneration = 7; };
    struct Diagnostics { std::uint32_t unavailableSlotCount() const { return 0; } };
    Config config() const { return {}; }
    Diagnostics diagnostics() const { return {}; }
    bool canDispatchOpenClWrite(std::uint32_t, SculptureExternalSlotTicket) { ++admissionChecks; return !stale; }
    std::optional<ExperimentExternalLease> markOpenClWriteComplete(
        std::uint32_t slot, SculptureExternalSlotTicket) {
        ++writes;
        if (writeFailure) return std::nullopt;
        return ExperimentExternalLease{slot, 7, 10};
    }
    bool quarantine(const ExperimentExternalLease&, std::uint64_t) noexcept { ++quarantines; return true; }
    bool quarantineTicket(std::uint32_t, SculptureExternalSlotTicket) noexcept { ++quarantines; return true; }
};
// Native facts are doubled; the health projection itself is extracted below.
using ExperimentResourceExternalTransport = TestTransport;
class WaterExternalChannel : public WaterExternalResourceOwner,
                             public std::enable_shared_from_this<WaterExternalChannel> {
public:
    struct Armed { std::uint32_t slot = 0; SculptureExternalSlotTicket ticket{}; };
    struct Ready { ExperimentExternalLease lease; std::uint64_t generation = 0; };
    bool matching = true, faulted_ = false;
    std::uint64_t instanceId_ = 0;
    std::shared_ptr<TestTransport> transport_ = std::make_shared<TestTransport>();
    std::array<Armed, 2> armed_{};
    std::uint32_t armedCount_ = 0;
    std::optional<Ready> ready_;
    bool matches(const WaterBodySession&) const { return matching; }
    WaterChannelHealth health() const noexcept;
#include "water_single_step_declarations.inc"
    WaterSingleStepResult stepImpl(WaterBodySession&, double, bool, std::optional<double> = std::nullopt, bool* = nullptr);
};
#include "water_channel_health.inc"
#include "water_single_step_methods.inc"
} // namespace epi_sculpt::water

namespace {
void require(bool condition, const char* reason) { if (!condition) throw std::runtime_error(reason); }
void check(const std::string& error) { if (!error.empty()) throw std::runtime_error(error); }
enum class Fault { None, Step, Advance, Dispatch, Write, Publication };
class Producer final : public water::WaterProducer {
public:
    explicit Producer(water::WaterProducerInit init) : init_(std::move(init)) {}
    Fault fault = Fault::None;
    bool due = true;
    unsigned steps = 0, dispatches = 0, publications = 0, abandons = 0, offers = 0;
    double elapsedOffered = 0;
    water::WaterAcceptedClock clock;
    void advance(double seconds) override {
        ++offers;elapsedOffered+=seconds;
        if (due) { ++clock.steps; clock.timeSeconds += seconds; }
        if (fault == Fault::Advance) throw std::runtime_error("advance failed after mutation");
    }
    void advanceTo(double target) override { advance(target - clock.timeSeconds); }
    void stepOne() override {
        ++steps;
        if (fault == Fault::Step) throw std::runtime_error("single step is waiting for an available external slot");
        ++clock.steps; clock.timeSeconds += .125;
    }
    std::optional<water::WaterAcceptedClock> acceptedClock() const noexcept override { return clock; }
    void requestPublication() override {}
    std::optional<water::WaterPublication> pollPublication() override { return publication(); }
    bool beginExternalTransport(std::uint64_t) override { return true; }
    water::WaterExternalRetirement retireExternalTransport() noexcept override {
        return {water::WaterExternalRetirementStatus::Complete, 0};
    }
    bool externalObservationDue() const override { return due; }
    void dispatchExternalObservation(std::uint32_t) override {
        ++dispatches;
        if (fault == Fault::Dispatch) throw std::runtime_error("single step is waiting for an available external slot");
    }
    void abandonExternalObservation() noexcept override { ++abandons; }
    std::optional<water::WaterPublication> makeExternalPublication(
        const ExperimentExternalLease& lease, std::shared_ptr<const water::WaterExternalResourceOwner> owner) override {
        ++publications;
        if (fault == Fault::Publication) throw std::runtime_error("single step is waiting for an available external slot");
        auto p = publication();
        p.fields[0].bytes.reset();
        p.fields[0].external = water::WaterExternalField{lease, {0,16}, 16, std::move(owner)};
        return p;
    }
private:
    water::WaterPublication publication() const {
        water::WaterPublication p;
        p.domain = init_.body.domain;
        auto& v = p.provenance;
        v.bodyId = init_.body.bodyId; v.implementationId = init_.implementationId;
        v.configurationId = init_.configuration.id; v.instanceId = init_.instanceId;
        v.resetEpoch = init_.resetEpoch; v.domainGeneration = init_.body.domain.generation;
        v.deviceGeneration = init_.deviceGeneration; v.transportGeneration = init_.transportGeneration;
        v.acceptedSteps = clock.steps; v.acceptedTimeSeconds = clock.timeSeconds;
        p.fields.push_back({water::FieldRole::SurfaceDisplacement, water::FieldSchema::RippleHeightF32V1,
                           2, 2, std::make_shared<std::vector<std::uint8_t>>(16, 0)});
        return p;
    }
    water::WaterProducerInit init_;
};

struct Fixture {
    water::WaterMethodRegistry registry;
    std::shared_ptr<Producer> producer;
    std::unique_ptr<water::WaterBodySession> body;
    std::shared_ptr<water::WaterExternalChannel> channel = std::make_shared<water::WaterExternalChannel>();
    Fixture() {
        water::WaterMethodDescriptor method;
        method.id = "test.single";
        method.capabilities.regions = {water::RegionKind::Lake};
        method.capabilities.boundaries = {water::BoundaryKind::Closed};
        method.capabilities.outputs = {water::FieldRole::SurfaceDisplacement};
        method.capabilities.acceptsTimeTarget = true;
        method.validate = [](const auto&) { return std::string{}; };
        method.estimate = [](const auto&) { return water::WaterResourceEstimate{}; };
        method.factory = [&](const auto& init) { producer = std::make_shared<Producer>(init); return producer; };
        require(registry.add(std::move(method)), "register producer");
        water::WaterBodyDefinition definition;
        definition.bodyId = "lake"; definition.region = water::RegionKind::Lake;
        definition.domain.widthMetres = definition.domain.lengthMetres = 2;
        definition.domain.samplesX = definition.domain.samplesZ = 2; definition.domain.generation = 1;
        body = std::make_unique<water::WaterBodySession>(definition, registry);
        check(body->requestSwitch("test.single", {"default"}, 1, 7));
        check(body->pollCandidate());
        require(body->candidateReady(), "candidate readiness");
        (void)body->commitCandidate();
        channel->instanceId_ = body->publication()->provenance.instanceId;
        check(body->beginExternalTransport(7));
    }
    void arm() {
        channel->ready_.reset(); channel->armedCount_ = 1;
        channel->armed_[0].ticket.generation = 11;
        channel->armed_[0].ticket.epoch = 13;
    }
};

// Minimal surrounding host values; the scheduling/control branch itself is real.
namespace island {
enum class IslandComparisonCriterion { AcceptedSteps, CompletedQueueWork };
}
struct Comparison {
    struct Scenario { island::IslandComparisonCriterion criterion = island::IslandComparisonCriterion::AcceptedSteps; };
    Scenario scenario() const { return {}; }
};
struct Host {
    std::optional<std::pair<unsigned, std::uint64_t>> singleStep = std::pair{0u, 1ULL};
    std::string message;
    bool comparing = false;
    bool accrueOceanElapsed = false;
    epi::island01::IslandElapsedCredit oceanElapsedCredit{1.0};
    std::string turn(Fixture& fixture, bool external = true, bool continuous = false) {
        auto& body = *fixture.body;
        std::array<std::shared_ptr<water::WaterExternalChannel>, 1> channels{external ? fixture.channel : nullptr};
        unsigned i = 0, comparisonBody = 0;
        bool oneStep = singleStep.has_value(), shouldAdvance = oneStep || continuous;
        bool comparisonRequested = false;
        (void)comparisonRequested;
        std::array<bool, 1> externalFault{};
        std::optional<double> dependencyTarget;
        Comparison comparison;
        double dt = .125;
        std::string error;
#include "water_single_step_host.inc"
        return error;
    }
};

void tests() {
    {
        Fixture f; Host h; h.singleStep.reset(); h.accrueOceanElapsed=true;
        const auto source=f.body->currentAcceptedProvenance();
        require(bool(source),"missing initial water clock");
        h.oceanElapsedCredit.observe(&*source,1.0,true);
        h.oceanElapsedCredit.observe(&*source,1.05,true);
        check(h.turn(f,true,true));
        require(std::abs(h.oceanElapsedCredit.pendingSeconds()-.05)<1e-12 && f.producer->offers==0,
                "host consumed elapsed credit without a slot");
        f.arm();f.producer->due=false;
        check(h.turn(f,true,true));
        require(h.oceanElapsedCredit.pendingSeconds()==0 && f.producer->offers==1 &&
                std::abs(f.producer->elapsedOffered-.05)<1e-12 && f.producer->clock.steps==0,
                "host did not settle admitted subtick credit");
    }
    {
        Fixture f; Host h; h.singleStep.reset();h.accrueOceanElapsed=true;f.arm();
        const auto source=f.body->currentAcceptedProvenance();
        h.oceanElapsedCredit.observe(&*source,1.0,true);
        h.oceanElapsedCredit.observe(&*source,1.05,true);
        f.producer->fault=Fault::Advance;
        require(!h.turn(f,true,true).empty() && h.oceanElapsedCredit.pendingSeconds()==0 &&
                std::abs(h.oceanElapsedCredit.failedOfferSeconds()-.05)<1e-12 && f.producer->offers==1,
                "host replayed ambiguous failed elapsed offer");
    }
    {
        Fixture f; Host h; h.singleStep.reset();h.accrueOceanElapsed=true;f.arm();
        const auto source=f.body->currentAcceptedProvenance();
        h.oceanElapsedCredit.observe(&*source,1.0,true);
        h.oceanElapsedCredit.observe(&*source,1.05,true);
        f.producer->fault=Fault::Dispatch;
        require(!h.turn(f,true,true).empty() && h.oceanElapsedCredit.pendingSeconds()==0 &&
                h.oceanElapsedCredit.failedOfferSeconds()==0 && f.producer->offers==1,
                "host misclassified admitted elapsed followed by observation failure");
    }
    {
        Fixture f;
        auto receipt=f.channel->stepWithReceipt(*f.body,.05);
        require(receipt.diagnostic.empty() && !receipt.elapsedAdmitted && f.producer->offers==0,
                "no-slot offer must remain with host");
        f.arm();f.channel->ready_.emplace();receipt=f.channel->stepWithReceipt(*f.body,.05);
        require(receipt.diagnostic.empty() && !receipt.elapsedAdmitted && f.producer->offers==0,
                "ready lease must retain host credit");
        f.arm();f.producer->due=false;receipt=f.channel->stepWithReceipt(*f.body,.005);
        require(receipt.diagnostic.empty() && receipt.elapsedAdmitted && f.producer->offers==1 &&
                f.producer->clock.steps==0 && f.producer->dispatches==0,
                "subtick credit must be acknowledged without invented accepted step");
    }
    {
        Fixture f;f.arm();f.producer->fault=Fault::Dispatch;
        const auto generation=f.body->publication()->provenance.publicationGeneration;
        const auto receipt=f.channel->stepWithReceipt(*f.body,.05);
        require(!receipt.diagnostic.empty() && receipt.elapsedAdmitted && f.producer->clock.steps==1 &&
                f.channel->transport_->quarantines==1 && !f.body->publicationPending() &&
                f.body->publication()->provenance.publicationGeneration==generation,
                "post-admission failure must retain receipt and reject publication");
    }
    {
        Fixture f;f.arm();f.producer->fault=Fault::Advance;
        const auto receipt=f.channel->stepWithReceipt(*f.body,.05);
        require(!receipt.diagnostic.empty() && !receipt.elapsedAdmitted && f.producer->clock.steps==1 &&
                f.producer->dispatches==0,
                "throw after mutation is ambiguous error and must not be retried");
    }
    {
        Fixture f; Host h;
        for (int n = 0; n < 3; ++n) check(h.turn(f));
        require(h.singleStep && f.producer->steps == 0 && f.producer->dispatches == 0 &&
                f.producer->publications == 0, "empty ring did not defer without work");
        require(!f.channel->health().requiresRecovery(), "empty ring backpressure became a fault");
        f.arm(); f.channel->ready_.emplace();
        check(h.turn(f));
        require(h.singleStep && f.producer->steps == 0, "ready observation did not defer");
        require(!f.channel->health().requiresRecovery(), "ready observation backpressure became a fault");
        f.arm(); check(h.turn(f));
        require(!h.singleStep && f.producer->steps == 1 && f.producer->dispatches == 1 &&
                f.producer->publications == 1, "available slot did not consume exactly one request");
        check(h.turn(f));
        require(f.producer->steps == 1, "consumed host request stepped again");
    }
    for (int failure = 0; failure < 3; ++failure) {
        Fixture f; Host h; f.arm();
        if (failure == 0) f.channel->matching = false;
        if (failure == 1) f.channel->faulted_ = true;
        if (failure == 2) f.channel->transport_->stale = true;
        require(!h.turn(f).empty() && !h.singleStep && f.producer->steps == 0,
                "pre-invocation error granted retry permission");
    }
    for (int entry = 0; entry < 3; ++entry) {
        Fixture f; f.arm();
        f.channel->transport_->stale = true;
        const auto publication = *f.body->publication();
        const auto armed = f.channel->armed_[0];
        require(!f.channel->health().requiresRecovery(), "fixture started faulted");
        std::string error;
        if (entry == 0) {
            const auto result = f.channel->stepOne(*f.body);
            require(!result.waitingForSlot(), "stale ticket granted retry permission");
            error = result.diagnostic;
        } else if (entry == 1) error = f.channel->step(*f.body, .125);
        else error = f.channel->stepTo(*f.body, .125);
        require(error == "external water release ticket is stale", "stale diagnostic changed");
        const auto health = f.channel->health();
        require(health.failure == water::WaterChannelFailure::Faulted && health.requiresRecovery(),
                "stale ticket was not visible in channel health");
        require(health.instanceId == publication.provenance.instanceId && health.allocationGeneration == 7,
                "stale-ticket health lost producer/allocation identity");

        // Later usable-looking transport facts cannot silently revive this owner.
        f.channel->transport_->stale = false;
        require(!f.channel->step(*f.body, .125).empty() && !f.channel->stepTo(*f.body, .125).empty() &&
                !f.channel->stepOne(*f.body).waitingForSlot(), "faulted channel admitted a retry");
        require(f.channel->transport_->admissionChecks == 1 && f.channel->transport_->writes == 0 &&
                f.channel->transport_->quarantines == 0 && f.channel->armedCount_ == 1 &&
                f.channel->armed_[0].slot == armed.slot &&
                f.channel->armed_[0].ticket.generation == armed.ticket.generation &&
                f.channel->armed_[0].ticket.epoch == armed.ticket.epoch,
                "stale ticket was retried, consumed or used to clean up another identity");

        epi::island01::IslandWaterTransportFault ledger;
        using Action = epi::island01::IslandWaterRecoveryAction;
        unsigned requests = 0;
        const auto request = [&] { ++requests; };
        require(ledger.service(health, false, true, request) == Action::Deferred && requests == 0,
                "fault health overwrote a busy transition");
        require(ledger.service(health, false, false, request) == Action::Requested && requests == 1,
                "health-only observation did not admit host recovery");
        require(ledger.service(f.channel->health(), false, false, request) == Action::AlreadyRequested && requests == 1,
                "stale-ticket health duplicated host recovery");
        require(f.producer->steps == 0 && f.producer->clock.steps == 0 && f.producer->clock.timeSeconds == 0 &&
                f.producer->dispatches == 0 && f.producer->publications == 0 && f.producer->abandons == 0 &&
                !f.body->publicationPending() &&
                f.body->publication()->provenance.publicationGeneration == publication.provenance.publicationGeneration &&
                f.body->publication()->fields[0].bytes == publication.fields[0].bytes,
                "stale-ticket refusal or recovery observation changed accepted/published mathematics");
    }
    for (Fault fault : {Fault::Step, Fault::Dispatch, Fault::Write, Fault::Publication}) {
        Fixture f; Host h; f.arm(); f.producer->fault = fault;
        f.channel->transport_->writeFailure = fault == Fault::Write;
        const auto generation = f.body->publication()->provenance.publicationGeneration;
        require(!h.turn(f).empty() && !h.singleStep && f.producer->steps == 1,
                "producer/transport error retried the queued tick");
        const auto clock = *f.body->currentAcceptedProvenance();
        require(clock.acceptedSteps == (fault == Fault::Step ? 0u : 1u) &&
                clock.acceptedTimeSeconds == (fault == Fault::Step ? 0.0 : .125),
                "failure rewound or fabricated accepted mathematics");
        require(!f.body->publicationPending() && f.body->publication()->provenance.publicationGeneration == generation,
                "failure replaced prior publication or stranded observation");
        require(f.channel->transport_->quarantines == (fault == Fault::Step ? 0u : 1u),
                "observation cleanup ownership changed");
        check(h.turn(f)); require(f.producer->steps == 1, "failure caused a second producer call");
    }
    {
        Fixture f; Host h; f.arm(); f.producer->due = false;
        require(!h.turn(f).empty() && !h.singleStep && f.producer->steps == 1,
                "post-invocation no-observation result was retryable");
    }
    {
        Fixture f; Host h;
        check(f.channel->step(*f.body, .125));
        check(f.channel->stepTo(*f.body, .125));
        require(f.producer->clock.steps == 0, "elapsed/target backpressure semantics changed");
        require(f.body->retireExternalTransport().complete(), "fixture external retirement failed");
        check(h.turn(f, false));
        require(!h.singleStep && f.producer->steps == 1 && f.body->publicationPending(),
                "host-staged tick/publication changed");
    }
}
} // namespace

int main() {
    try { tests(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
    std::cout << "Water single-step production branches passed\n";
}

#include "water/WaterBodySession.h"
#include "water/WaterOwnedVector.h"
#include "water/WaterObservationAttempt.h"
#include "island01/IslandWaterTransportFault.h"
#include "island01/IslandWaterSwitchTransport.h"
#include "island01/IslandEnvironmentSession.h"

#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace water=epi_sculpt::water;

// This CPU-only executable links the value/session library, never the native
// channel. Exercise its friend port without simulating Vulkan slot ownership.
namespace epi_sculpt::water {
class WaterExternalChannel {
public:
    static std::string advanceAdmitted(WaterBodySession& body,double seconds) {
        return body.advanceExternal(seconds);
    }
};
}

namespace {
void require(bool ok,const char* message) { if(!ok)throw std::runtime_error(message); }
void check(const std::string& error) { if(!error.empty())throw std::runtime_error(error); }

class DummyExternalOwner final : public water::WaterExternalResourceOwner {};
enum class ExternalFault { None, Slot, Serial, Generation, Owner, HostOnly };
enum class DispatchFault { None, StandardException, NonstandardException };
struct NonstandardDispatchFailure {};

class ControlledProducer final : public water::WaterProducer {
public:
    explicit ControlledProducer(water::WaterProducerInit init):init_(std::move(init)) {}
    bool ready=false,blocked=true;
    ExternalFault externalFault=ExternalFault::None;
    DispatchFault dispatchFault=DispatchFault::None;
    unsigned dispatchCalls=0;
    std::uint32_t lastDispatchSlot=epi_sculpt::ExperimentExternalLease::kInvalidSlot;
    bool dispatchSideEffect=false;
    unsigned abandoned=0,externalDescriptions=0,advanceCalls=0,publicationRequests=0;
    water::WaterExternalRetirement retirement{water::WaterExternalRetirementStatus::Complete,0};
    unsigned retirementCalls=0;
    bool ownerPresentAtRetirement=false;
    void advance(double seconds) override {
        ++advanceCalls;
        if(!blocked && seconds>0) {++clock_.steps;clock_.timeSeconds+=seconds;}
    }
    std::optional<water::WaterAcceptedClock> acceptedClock() const noexcept override {return clock_;}
    void requestPublication() override {++publicationRequests;pending_=true;}
    std::optional<water::WaterPublication> pollPublication() override {
        if(!pending_ || !ready)return std::nullopt;
        pending_=false;
        if(init_.configuration.id=="publication-failure")throw std::runtime_error("controlled publication failure");
        return makePublication();
    }
    bool beginExternalTransport(std::uint64_t generation) override {
        init_.transportGeneration=generation;return true;
    }
    void endExternalTransport() noexcept override {init_.transportGeneration=0;}
    water::WaterExternalRetirement retireExternalTransport() noexcept override {
        ++retirementCalls;
        if (retirement.complete()) {
            ownerPresentAtRetirement=hasExternalAllocationOwner();
            endExternalTransport();
        }
        return retirement;
    }
    void dispatchExternalObservation(std::uint32_t slot) override {
        ++dispatchCalls;
        lastDispatchSlot=slot;
        dispatchSideEffect=true; // Model partial producer work, not GPU completion.
        if (dispatchFault==DispatchFault::StandardException)
            throw std::runtime_error("controlled external dispatch failure");
        if (dispatchFault==DispatchFault::NonstandardException)
            throw NonstandardDispatchFailure{};
    }
    void abandonExternalObservation() noexcept override {
        ++abandoned;
        dispatchSideEffect=false;
    }
    std::optional<water::WaterPublication> makeExternalPublication(
        const epi_sculpt::ExperimentExternalLease& lease,
        std::shared_ptr<const water::WaterExternalResourceOwner> owner) override {
        ++externalDescriptions;
        auto p=makePublication();
        if(externalFault==ExternalFault::HostOnly)return p;
        auto declared=lease;
        if(externalFault==ExternalFault::Slot)++declared.slotIndex;
        if(externalFault==ExternalFault::Serial)++declared.readySerial;
        if(externalFault==ExternalFault::Generation)++declared.allocationGeneration;
        if(externalFault==ExternalFault::Owner)owner=std::make_shared<DummyExternalOwner>();
        p.fields[0].bytes.reset();
        p.fields[0].external=water::WaterExternalField{declared,{0,16},32,owner};
        p.fields.push_back({water::FieldRole::Bed,water::FieldSchema::TankBedHeightF32V1,2,2,
            {},water::WaterExternalField{declared,{16,16},32,owner}});
        // A valid external bundle can retain host-only auxiliary observations.
        p.fields.push_back({water::FieldRole::BarrierMask,water::FieldSchema::TankBarrierMaskU8V1,2,2,
            std::make_shared<std::vector<std::uint8_t>>(4,0)});
        return p;
    }
private:
    water::WaterPublication makePublication() const {
        water::WaterPublication p;p.domain=init_.body.domain;
        p.provenance.bodyId=init_.body.bodyId;p.provenance.implementationId=init_.implementationId;
        p.provenance.configurationId=init_.configuration.id;p.provenance.instanceId=init_.instanceId;
        p.provenance.resetEpoch=init_.resetEpoch;p.provenance.domainGeneration=init_.body.domain.generation;
        p.provenance.deviceGeneration=init_.deviceGeneration;p.provenance.transportGeneration=init_.transportGeneration;
        p.provenance.acceptedSteps=clock_.steps;p.provenance.acceptedTimeSeconds=clock_.timeSeconds;
        auto bytes=std::make_shared<std::vector<std::uint8_t>>(16,0);
        (*bytes)[0]=42;
        p.fields.push_back({water::FieldRole::SurfaceDisplacement,water::FieldSchema::RippleHeightF32V1,2,2,bytes});
        return p;
    }
    water::WaterProducerInit init_;
    water::WaterAcceptedClock clock_{};
    bool pending_=false;
};

template<class T>
std::uint64_t retainedBytes(const std::vector<T>& value) {
    return sizeof(value) + std::uint64_t(value.capacity()) * sizeof(T);
}

template<class T>
bool sameOwner(const std::shared_ptr<T>& a, const std::shared_ptr<T>& b) {
    return a.get()==b.get() && !a.owner_before(b) && !b.owner_before(a);
}

void requireBodyOwners(const water::WaterBodyDefinition& body,
                       const water::WaterBodyDefinition& original) {
    require(sameOwner(body.bedElevationMetres,original.bedElevationMetres) &&
            sameOwner(body.bodyMask,original.bodyMask) &&
            sameOwner(body.solidObstacleColumns,original.solidObstacleColumns),
            "failed body admission changed a vector address or shared owner");
}

water::WaterBodyDefinition bodyWithFields() {
    water::WaterBodyDefinition body;
    body.bodyId="retention-lake";
    body.region=water::RegionKind::Lake;
    body.domain.widthMetres=body.domain.lengthMetres=2;
    body.domain.samplesX=body.domain.samplesZ=2;
    body.domain.generation=1;
    body.bedElevationMetres=std::make_shared<std::vector<float>>(4,-1.0f);
    body.bodyMask=std::make_shared<std::vector<std::uint8_t>>(4,1);
    body.solidObstacleColumns=std::make_shared<std::vector<std::uint8_t>>(64,0);
    return body;
}

std::uint64_t bodyBytes(const water::WaterBodyDefinition& body) {
    return retainedBytes(*body.bedElevationMetres) + retainedBytes(*body.bodyMask) +
        retainedBytes(*body.solidObstacleColumns);
}

void requireUsage(const water::WaterResourceBudget& budget,
                  std::uint64_t host, std::uint64_t device=0) {
    const auto used=budget.used();
    require(used.hostBytes==host && used.deviceBytes==device,
            "retained water reservation usage differs from live owners");
}

void testBodyRetentionAliases() {
    struct Bundle {
        std::vector<float> bed=std::vector<float>(4,-1.0f);
        std::vector<std::uint8_t> mask=std::vector<std::uint8_t>(4,1);
        std::vector<std::uint8_t> columns=std::vector<std::uint8_t>(64,0);
    };
    auto bundle=std::make_shared<Bundle>();
    water::WaterBodyDefinition body;
    body.bedElevationMetres={bundle,&bundle->bed};
    body.bodyMask={bundle,&bundle->mask};
    body.solidObstacleColumns={bundle,&bundle->columns};
    const auto original=body;
    const auto bytes=bodyBytes(body);
    auto budget=std::make_shared<water::WaterResourceBudget>();
    auto baseline=budget->reserveLocal({7,3});
    require(bool(baseline),"reserve unrelated baseline");

    require(budget->retainBody(body),"shared-bundle body admission failed");
    // Lifetime equality alone cannot identify which vector inside a bundle
    // was charged. Both byte-vector members must get independent reservations.
    requireUsage(*budget,7+bytes,3);
    require(body.bedElevationMetres.get()==&bundle->bed &&
            body.bodyMask.get()==&bundle->mask &&
            body.solidObstacleColumns.get()==&bundle->columns &&
            body.bedElevationMetres->data()==bundle->bed.data() &&
            body.bodyMask->data()==bundle->mask.data() &&
            body.solidObstacleColumns->data()==bundle->columns.data(),
            "retention copied or replaced vector objects/data");

    auto repeated=original;
    require(budget->retainBody(repeated),"original aliases could not reuse retention");
    requireBodyOwners(repeated,body);
    auto retained=body;
    require(budget->retainBody(body),"retained aliases could not reuse retention");
    requireBodyOwners(body,retained);
    requireUsage(*budget,7+bytes,3);
    body={};
    repeated={};
    requireUsage(*budget,7+bytes,3); // The last retained copy still owns the charge.
    retained={};
    requireUsage(*budget,7,3); // Original bundle aliases do not retain budget tokens.
    water::WaterBodyDefinition empty;
    require(budget->retainBody(empty),"optional absent fields required a reservation");
    requireUsage(*budget,7,3);
    baseline.reset();
    requireUsage(*budget,0);
    std::cout<<"Body retention aliases: shared-bundle accounting and reuse passed\n";
}

void testBodyRetentionFailureAtomicity() {
    enum class Fault { LocalLimit, AggregateRefusal, AggregateException };
    struct InjectedAdmissionFailure {};
    for (auto fault : {Fault::LocalLimit,Fault::AggregateRefusal,Fault::AggregateException}) {
        for (unsigned failAt : {2u,3u}) {
            auto body=bodyWithFields();
            const auto original=body;
            const auto bytes=bodyBytes(body);
            const auto prefix=retainedBytes(*body.bedElevationMetres) +
                (failAt==3 ? retainedBytes(*body.bodyMask) : 0);
            const auto baselineBytes=bytes+17;
            auto aggregate=std::make_shared<epi::ResourceMemoryBudget>(1ULL<<20,64);
            auto unrelated=aggregate->reserve(11,2,"unrelated");
            require(bool(unrelated),"reserve aggregate baseline");
            unsigned requests=0;
            unsigned stopAt=failAt;
            auto budget=std::make_shared<water::WaterResourceBudget>(
                water::WaterResourceEstimate{baselineBytes+(fault==Fault::LocalLimit ? prefix : bytes),8},
                [&](std::uint64_t host,std::uint64_t device,const char* category) -> std::shared_ptr<void> {
                    if (++requests==stopAt) {
                        if (fault==Fault::AggregateException) throw InjectedAdmissionFailure{};
                        if (fault==Fault::AggregateRefusal) return {};
                    }
                    return aggregate->reserve(host,device,category);
                });
            auto baseline=budget->reserveLocal({baselineBytes,3});
            require(bool(baseline),"reserve local baseline");
            bool accepted=false,threw=false;
            try { accepted=budget->retainBody(body); }
            catch (const InjectedAdmissionFailure&) { threw=true; }
            require(!accepted && threw==(fault==Fault::AggregateException),
                    "body retention did not expose the injected refusal/exception");
            require(requests==(fault==Fault::LocalLimit ? failAt-1 : failAt),
                    "retention failed before reaching the intended field");
            requireBodyOwners(body,original);
            requireUsage(*budget,baselineBytes,3);
            const auto failed=aggregate->snapshot().total;
            require(failed.hostBytes==11 && failed.deviceBytes==2 && failed.liveReservations==1,
                    "failed body admission leaked aggregate reservations");

            // Free unrelated local capacity and disable the callback fault.
            // The same body/cache must then admit a complete retry normally.
            baseline.reset();
            stopAt=0;
            requests=0;
            require(budget->retainBody(body),"body retention could not retry after failure");
            requireUsage(*budget,bytes);
            require(aggregate->snapshot().total.hostBytes==11+bytes,
                    "retry failed to retain aggregate charges");
            body={};
            requireUsage(*budget,0);
            const auto released=aggregate->snapshot().total;
            require(released.hostBytes==11 && released.deviceBytes==2 && released.liveReservations==1,
                    "last retained body release did not restore aggregate baseline");
        }
    }
    std::cout<<"Body retention failures: six second/third-field cases and retries passed\n";
}

void testPrechargedBodyRetention() {
    for (bool samePool : {true,false}) {
        auto sourcePool=std::make_shared<epi::ResourceMemoryBudget>(1ULL<<20,0);
        auto chargedPool=samePool ? sourcePool : std::make_shared<epi::ResourceMemoryBudget>(1ULL<<20,0);
        water::WaterBodyDefinition original;
        original.bedElevationMetres=water::WaterOwnedVectorFactory::make<float>(4,sourcePool);
        original.bodyMask=water::WaterOwnedVectorFactory::make<std::uint8_t>(4,sourcePool);
        const auto bytes=retainedBytes(*original.bedElevationMetres)+retainedBytes(*original.bodyMask);
        const auto sourceReservations=sourcePool->snapshot().total.liveReservations;
        unsigned requests=0;
        auto budget=std::make_shared<water::WaterResourceBudget>(
            water::WaterResourceEstimate{bytes,0},
            [&](std::uint64_t host,std::uint64_t device,const char* category) -> std::shared_ptr<void> {
                ++requests;
                return chargedPool->reserve(host,device,category);
            },chargedPool);
        auto body=original;
        require(budget->retainBody(body),"precharged field admission failed");
        requireUsage(*budget,bytes);
        require(requests==(samePool ? 0u : 2u),"precharged fields used the wrong aggregate pool");
        require(sourcePool->snapshot().total.hostBytes==bytes &&
                sourcePool->snapshot().total.liveReservations==sourceReservations &&
                chargedPool->snapshot().total.hostBytes==bytes,
                "precharged fields were double-charged or skipped a different pool");
        body={};
        requireUsage(*budget,0);
        require(sourcePool->snapshot().total.hostBytes==bytes,
                "retention released source-owned aggregate capacity prematurely");
        if (!samePool) require(chargedPool->snapshot().total.hostBytes==0,
                               "foreign-pool retention leaked its reservation");
        original={};
        require(sourcePool->snapshot().total.hostBytes==0 &&
                chargedPool->snapshot().total.liveReservations==0,
                "final precharged owner release leaked aggregate capacity");
    }
    std::cout<<"Precharged body retention: same/foreign pool accounting passed\n";
}

void testBodyCapabilityPreflight() {
    for (bool unsupportedRegion : {true,false}) {
        unsigned reservations=0,validations=0,estimates=0,factories=0;
        auto budget=std::make_shared<water::WaterResourceBudget>(water::WaterResourceEstimate{1ULL<<20,0},
            [&](std::uint64_t,std::uint64_t,const char*) -> std::shared_ptr<void> {
                ++reservations;
                return std::make_shared<int>(0);
            });
        water::WaterMethodRegistry registry;
        water::WaterMethodDescriptor descriptor;
        descriptor.id="test.preflight";
        descriptor.capabilities.regions={water::RegionKind::Lake};
        descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
        descriptor.validate=[&](const water::WaterProducerInit&) {++validations;return std::string{};};
        descriptor.estimate=[&](const water::WaterProducerInit&) {++estimates;return water::WaterResourceEstimate{};};
        descriptor.factory=[&](const water::WaterProducerInit& init) {
            ++factories;
            return std::make_shared<ControlledProducer>(init);
        };
        require(registry.add(std::move(descriptor)),"register preflight fixture");
        auto body=bodyWithFields();
        if (unsupportedRegion) body.region=water::RegionKind::Ocean;
        else body.domain.boundary=water::BoundaryKind::Periodic;
        water::WaterBodySession session(body,registry,budget);
        require(session.requestSwitch("test.preflight",{"unsupported"})==
                    "implementation does not support this region or boundary",
                "unsupported body capability did not reject at preflight");
        require(!reservations && !validations && !estimates && !factories,
                "unsupported capability entered resource or producer admission");
        requireBodyOwners(session.body(),body);
        requireUsage(*budget,0);
    }
    std::cout<<"Body capability preflight: region/boundary refusals passed\n";
}

void run() {
    std::vector<std::weak_ptr<ControlledProducer>> created;
    water::WaterMethodRegistry registry;
    water::WaterMethodDescriptor descriptor;
    descriptor.id="test.controlled";descriptor.displayName="Controlled";
    descriptor.capabilities.regions={water::RegionKind::Lake};
    descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
    descriptor.capabilities.outputs={water::FieldRole::SurfaceDisplacement};
    descriptor.validate=[](const water::WaterProducerInit&) {return std::string{};};
    descriptor.estimate=[](const water::WaterProducerInit&) {return water::WaterResourceEstimate{64,0};};
    descriptor.factory=[&](const water::WaterProducerInit& init) -> std::shared_ptr<water::WaterProducer> {
        if(init.configuration.id=="init-failure")throw std::runtime_error("controlled initialization failure");
        auto producer=std::make_shared<ControlledProducer>(init);created.push_back(producer);return producer;
    };
    require(registry.add(std::move(descriptor)),"register fake method");
    water::WaterBodyDefinition body;body.bodyId="lake";body.region=water::RegionKind::Lake;
    body.domain.widthMetres=body.domain.lengthMetres=2;body.domain.generation=1;
    body.domain.samplesX=body.domain.samplesZ=2;
    water::WaterBodySession session(body,registry);
    require(!session.advanceTo(.1).empty(),"absolute target without an active producer must be rejected");

    check(session.requestSwitch("test.controlled",{"initial"},1,1));
    auto initialProducer=created.back().lock();require(bool(initialProducer),"initial producer exists");
    check(session.pollCandidate());require(!session.candidateReady(),"pending candidate must not be ready");
    initialProducer->ready=true;check(session.pollCandidate());require(session.candidateReady(),"initial candidate ready");
    (void)session.commitCandidate();require(session.publication().has_value(),"initial publication committed");
    const auto original=session.publication()->provenance;
    const auto oldBytes=session.publication()->fields.at(0).bytes;
    const auto assertInitial=[&] {
        require(session.publication().has_value(),"active publication lost");
        const auto& p=session.publication()->provenance;
        require(p.instanceId==original.instanceId && p.resetEpoch==original.resetEpoch &&
                p.publicationGeneration==original.publicationGeneration,"active lineage changed before commit");
        require(session.retainExternalProducer().get()==initialProducer.get(),"active producer changed before commit");
    };

    require(!session.requestSwitch("test.controlled",{"init-failure"},1,1).empty(),"initialization failure was accepted");
    assertInitial();
    check(session.requestSwitch("test.controlled",{"publication-failure"},1,1));
    auto failed=created.back().lock();failed->ready=true;
    require(!session.pollCandidate().empty(),"publication failure was accepted");
    assertInitial();

    const auto before=session.currentAcceptedProvenance();require(bool(before),"accepted clock available");
    require(!session.advanceTo(.1).empty(),"producer without absolute-target capability must be rejected");
    const auto afterRefusal=session.currentAcceptedProvenance();
    require(afterRefusal && afterRefusal->acceptedSteps==before->acceptedSteps &&
            afterRefusal->acceptedTimeSeconds==before->acceptedTimeSeconds,"refused target changed accepted clock");
    check(session.advance(7.5));
    const auto blocked=session.currentAcceptedProvenance();require(bool(blocked),"blocked accepted clock available");
    require(blocked->acceptedSteps==before->acceptedSteps && blocked->acceptedTimeSeconds==before->acceptedTimeSeconds,
            "backpressure advanced accepted clock");
    initialProducer->blocked=false;check(session.advance(.25));
    const auto advanced=session.currentAcceptedProvenance();require(bool(advanced),"advanced clock available");
    require(advanced->acceptedSteps>blocked->acceptedSteps && advanced->acceptedTimeSeconds>blocked->acceptedTimeSeconds,
            "unblocked producer failed to advance clock");

    check(session.requestSwitch("test.controlled",{"stale"},1,1));
    auto stale=created.back().lock();
    check(session.requestSwitch("test.controlled",{"winner"},1,1));
    auto winner=created.back().lock();stale->ready=true;
    check(session.pollCandidate());require(!session.candidateReady(),"superseded candidate became ready");
    (void)session.commitCandidate();assertInitial();
    winner->ready=true;check(session.pollCandidate());require(session.candidateReady(),"replacement candidate not ready");
    auto retirement=session.commitCandidate();require(retirement.get()==initialProducer.get(),"retirement lease must own old producer");
    const auto& replacement=session.publication()->provenance;
    require(replacement.configurationId=="winner" && replacement.instanceId!=original.instanceId &&
            replacement.resetEpoch!=original.resetEpoch && replacement.acceptedSteps==0 && replacement.acceptedTimeSeconds==0,
            "successful switch failed to establish fresh identity and reset clock");
    retirement.reset();initialProducer.reset();
    require(oldBytes && oldBytes->size()==16 && oldBytes->at(0)==42,"retained old publication field lost its owner");
}

void testCheckedExternalRetirement() {
    using Status=water::WaterExternalRetirementStatus;
    std::shared_ptr<ControlledProducer> producer;
    water::WaterMethodRegistry registry;
    water::WaterMethodDescriptor descriptor;
    descriptor.id="test.retirement";
    descriptor.capabilities.regions={water::RegionKind::Lake};
    descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
    descriptor.capabilities.outputs={water::FieldRole::SurfaceDisplacement};
    descriptor.validate=[](const water::WaterProducerInit&) {return std::string{};};
    descriptor.estimate=[](const water::WaterProducerInit&) {return water::WaterResourceEstimate{64,0};};
    descriptor.factory=[&](const water::WaterProducerInit& init) {
        producer=std::make_shared<ControlledProducer>(init);return producer;
    };
    require(registry.add(std::move(descriptor)),"register retirement fixture");
    auto budget=std::make_shared<water::WaterResourceBudget>();
    water::WaterBodySession session(bodyWithFields(),registry,budget);
    require(session.retireExternalTransport().complete(),"inactive retirement was not complete");
    check(session.requestSwitch("test.retirement",{"initial"},1,0));
    producer->ready=true;producer->blocked=false;
    check(session.pollCandidate());(void)session.commitCandidate();
    require(producer->water::WaterProducer::retireExternalTransport().status==Status::Unsupported,
            "default producer retirement must not infer success from void cleanup");
    auto owner=std::make_shared<DummyExternalOwner>();
    std::weak_ptr<const water::WaterExternalResourceOwner> lifetime=owner;
    require(producer->attachExternalAllocationOwner(owner),"attach retirement backing");
    owner.reset();
    check(session.beginExternalTransport(7));
    const auto accepted=*session.currentAcceptedProvenance();
    const auto advances=producer->advanceCalls;
    const auto stillExternal=[&] {
        require(producer->hasExternalAllocationOwner() && !lifetime.expired(),
                "incomplete retirement released backing");
        require(!session.advance(.125).empty() && producer->advanceCalls==advances,
                "incomplete retirement admitted host advancement");
        const auto clock=*session.currentAcceptedProvenance();
        require(clock.acceptedSteps==accepted.acceptedSteps && clock.acceptedTimeSeconds==accepted.acceptedTimeSeconds,
                "retirement refusal changed accepted science");
    };
    check(session.dispatchExternalObservation(0));
    require(session.retireExternalTransport().status==Status::Busy && producer->retirementCalls==0,
            "pending observation reached producer retirement");
    stillExternal();
    session.abandonExternalObservation();
    producer->retirement={Status::Busy,0};
    require(session.retireExternalTransport().status==Status::Busy && producer->retirementCalls==1,
            "busy backend retirement not propagated");
    stillExternal();
    producer->retirement={Status::Unsupported,0};
    require(session.retireExternalTransport().status==Status::Unsupported && producer->retirementCalls==2,
            "unsupported backend retirement not propagated");
    stillExternal();
    producer->retirement={Status::Failed,-7};
    const auto failed=session.retireExternalTransport();
    require(failed.status==Status::Failed && failed.nativeStatus==-7 && producer->retirementCalls==3,
            "backend retirement failure or native status lost");
    stillExternal();
    session.endExternalTransport(); // Legacy entry point also must retain on failure.
    require(producer->retirementCalls==4,"legacy end did not invoke checked retirement");
    stillExternal();
    producer->retirement={Status::Complete,0};
    require(session.retireExternalTransport().complete() && producer->retirementCalls==5 &&
            producer->ownerPresentAtRetirement && !producer->hasExternalAllocationOwner() && lifetime.expired(),
            "successful retry did not clean imports before releasing backing");
    require(session.retireExternalTransport().complete() && producer->retirementCalls==5,
            "retiring inactive transport invoked backend again");
    check(session.advance(.125));
    require(producer->advanceCalls==advances+1 &&
            session.currentAcceptedProvenance()->acceptedSteps==accepted.acceptedSteps+1,
            "successful retirement did not restore host advancement");
    std::cout<<"Checked external retirement: busy, unsupported, failed and retry passed\n";
}

void testExternalPublicationAdmission() {
    std::shared_ptr<ControlledProducer> producer;
    water::WaterMethodRegistry registry;
    water::WaterMethodDescriptor descriptor;
    descriptor.id="test.external";descriptor.displayName="External contract";
    descriptor.capabilities.regions={water::RegionKind::Lake};
    descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
    descriptor.capabilities.outputs={water::FieldRole::SurfaceDisplacement};
    descriptor.validate=[](const water::WaterProducerInit&) {return std::string{};};
    descriptor.estimate=[](const water::WaterProducerInit&) {return water::WaterResourceEstimate{64,0};};
    descriptor.factory=[&](const water::WaterProducerInit& init) {
        producer=std::make_shared<ControlledProducer>(init);return producer;
    };
    require(registry.add(std::move(descriptor)),"register external fixture");
    water::WaterBodyDefinition body;body.bodyId="external-lake";body.region=water::RegionKind::Lake;
    body.domain.widthMetres=body.domain.lengthMetres=2;body.domain.generation=1;
    body.domain.samplesX=body.domain.samplesZ=2;
    auto budget=std::make_shared<water::WaterResourceBudget>();
    water::WaterBodySession session(body,registry,budget);
    check(session.requestSwitch("test.external",{"initial"},1,0));
    producer->ready=true;check(session.pollCandidate());(void)session.commitCandidate();
    const auto original=session.publication()->provenance;
    const auto originalBytes=session.publication()->fields[0].bytes;
    producer->blocked=false;check(session.advance(.25));
    const auto accepted=*session.currentAcceptedProvenance();
    check(session.beginExternalTransport(7));
    const auto callsBeforeBypass=producer->advanceCalls;
    require(!session.advance(.125).empty() && producer->advanceCalls==callsBeforeBypass,
            "public elapsed advance bypassed external transport admission");
    auto owner=std::make_shared<DummyExternalOwner>();
    std::weak_ptr<const water::WaterExternalResourceOwner> ownerLifetime=owner;
    epi_sculpt::ExperimentExternalLease lease{0,7,10};

    for(auto fault:{ExternalFault::Slot,ExternalFault::Serial,ExternalFault::Generation,
                    ExternalFault::Owner,ExternalFault::HostOnly}) {
        producer->externalFault=fault;
        check(session.dispatchExternalObservation(lease.slotIndex));
        const auto usage=budget->used();
        const auto identity=budget->allocateIdentity();
        require(!session.publishExternalObservation(lease,owner).empty(),
                "mismatched external handoff was published");
        require(session.publicationPending(),"refusal silently settled pending external work");
        require(session.publication()->provenance.publicationGeneration==original.publicationGeneration &&
                session.publication()->provenance.instanceId==original.instanceId &&
                session.publication()->provenance.resetEpoch==original.resetEpoch &&
                session.publication()->fields[0].bytes==originalBytes,
                "refusal replaced the retained publication");
        const auto clock=*session.currentAcceptedProvenance();
        require(clock.acceptedSteps==accepted.acceptedSteps && clock.acceptedTimeSeconds==accepted.acceptedTimeSeconds,
                "refusal changed accepted mathematics");
        require(budget->used().hostBytes==usage.hostBytes && budget->used().deviceBytes==usage.deviceBytes,
                "refusal retained candidate storage");
        require(budget->allocateIdentity()==identity+1,"refusal consumed a publication identity");
        const auto abandonBefore=producer->abandoned;
        session.abandonExternalObservation();
        require(!session.publicationPending() && producer->abandoned==abandonBefore+1,
                "caller could not explicitly abandon refused work");
        require(session.currentAcceptedProvenance()->acceptedTimeSeconds==accepted.acceptedTimeSeconds,
                "abandonment changed the accepted clock");
        ++lease.readySerial;
    }

    producer->externalFault=ExternalFault::None;
    check(session.dispatchExternalObservation(lease.slotIndex));
    const auto identity=budget->allocateIdentity();
    check(session.publishExternalObservation(lease,owner));
    require(!session.publicationPending() && session.publication()->fields.size()==3,
            "valid external bundle with host auxiliary was not settled");
    require(session.publication()->provenance.publicationGeneration==identity+1 &&
            budget->allocateIdentity()==identity+2,"valid publication did not allocate exactly one identity");
    for(std::size_t i=0;i<2;++i) {
        const auto& field=*session.publication()->fields[i].external;
        require(field.lease.slotIndex==lease.slotIndex && field.lease.allocationGeneration==lease.allocationGeneration &&
                field.lease.readySerial==lease.readySerial && field.owner.get()==owner.get(),
                "valid publication lost the admitted handoff");
    }
    require(session.publication()->fields[2].bytes && !session.publication()->fields[2].external,
            "host auxiliary was lost");
    const auto descriptions=producer->externalDescriptions;
    require(!session.publishExternalObservation(lease,owner).empty() && producer->externalDescriptions==descriptions,
            "settled handoff was published twice");
    const auto retained=*session.publication();
    owner.reset();require(!ownerLifetime.expired(),"published external fields lost their resource owner");
    require(retained.fields[0].external->owner && originalBytes->at(0)==42,
            "retained publications lost their owners");
    std::cout<<"External publication admission: five refusal cases and hybrid continuation passed\n";
}

void testExternalDispatchFailureSettlement() {
    std::shared_ptr<ControlledProducer> producer;
    water::WaterMethodRegistry registry;
    water::WaterMethodDescriptor descriptor;
    descriptor.id="test.dispatch";
    descriptor.capabilities.regions={water::RegionKind::Lake};
    descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
    descriptor.capabilities.outputs={water::FieldRole::SurfaceDisplacement};
    descriptor.validate=[](const water::WaterProducerInit&) {return std::string{};};
    descriptor.estimate=[](const water::WaterProducerInit&) {return water::WaterResourceEstimate{64,0};};
    descriptor.factory=[&](const water::WaterProducerInit& init) {
        producer=std::make_shared<ControlledProducer>(init);
        return producer;
    };
    require(registry.add(std::move(descriptor)),"register dispatch fixture");
    auto body=bodyWithFields();
    auto budget=std::make_shared<water::WaterResourceBudget>();
    water::WaterBodySession session(body,registry,budget);
    require(!session.dispatchExternalObservation(0).empty() && !session.publicationPending(),
            "external dispatch without an active producer was admitted");
    check(session.requestSwitch("test.dispatch",{"initial"},1,0));
    producer->ready=true;
    producer->blocked=false;
    check(session.pollCandidate());
    (void)session.commitCandidate();
    check(session.advance(.25));
    require(!session.dispatchExternalObservation(0).empty() && !producer->dispatchCalls &&
            !session.publicationPending(),"host mode admitted external dispatch");
    check(session.beginExternalTransport(7));
    const auto accepted=*session.currentAcceptedProvenance();
    const auto original=*session.publication();
    const auto usage=budget->used();
    const auto advances=producer->advanceCalls;
    const auto assertPreserved=[&] {
        const auto clock=session.currentAcceptedProvenance();
        require(clock && clock->acceptedSteps==accepted.acceptedSteps &&
                clock->acceptedTimeSeconds==accepted.acceptedTimeSeconds &&
                clock->transportGeneration==accepted.transportGeneration &&
                producer->advanceCalls==advances,"observation failure/cleanup changed accepted science");
        require(session.publication().has_value(),"dispatch failure lost the prior publication");
        const auto& current=*session.publication();
        require(current.provenance.publicationGeneration==original.provenance.publicationGeneration &&
                current.provenance.instanceId==original.provenance.instanceId &&
                current.provenance.resetEpoch==original.provenance.resetEpoch &&
                current.provenance.transportGeneration==original.provenance.transportGeneration &&
                sameOwner(current.fields[0].bytes,original.fields[0].bytes),
                "dispatch failure replaced or relabeled the prior publication");
        requireUsage(*budget,usage.hostBytes,usage.deviceBytes);
    };
    const auto slotCount=static_cast<std::uint32_t>(epi_sculpt::kExperimentExternalSlotCount);
    for (auto slot : {slotCount,std::numeric_limits<std::uint32_t>::max()}) {
        const auto identity=budget->allocateIdentity();
        require(!session.dispatchExternalObservation(slot).empty(),"out-of-range external slot was accepted");
        require(!producer->dispatchCalls && !producer->dispatchSideEffect && !producer->abandoned &&
                !session.publicationPending(),"invalid external slot reached producer or changed pending state");
        assertPreserved();
        require(budget->allocateIdentity()==identity+1,"invalid dispatch spent a publication identity");
    }

    auto owner=std::make_shared<DummyExternalOwner>();
    unsigned failures=0;
    for (auto fault : {DispatchFault::StandardException,DispatchFault::NonstandardException}) {
        for (std::uint32_t slot=0;slot<slotCount;++slot) {
            producer->dispatchFault=fault;
            const auto calls=producer->dispatchCalls;
            const auto abandoned=producer->abandoned;
            const auto identity=budget->allocateIdentity();
            if (fault==DispatchFault::StandardException) {
                require(session.dispatchExternalObservation(slot)=="controlled external dispatch failure",
                        "standard dispatch exception was not reported");
            } else {
                bool propagated=false;
                try { static_cast<void>(session.dispatchExternalObservation(slot)); }
                catch (const NonstandardDispatchFailure&) { propagated=true; }
                require(propagated,"nonstandard dispatch exception was silently normalized");
            }
            require(session.publicationPending() && producer->dispatchSideEffect &&
                    producer->dispatchCalls==calls+1 && producer->lastDispatchSlot==slot &&
                    producer->abandoned==abandoned,"partial external dispatch lost its pending attempt");
            const auto otherSlot=(slot+1)%slotCount;
            require(!session.dispatchExternalObservation(otherSlot).empty() &&
                    producer->dispatchCalls==calls+1,"pending dispatch was admitted twice");
            const auto descriptions=producer->externalDescriptions;
            epi_sculpt::ExperimentExternalLease wrongSlot{otherSlot,7,100+slot};
            require(!session.publishExternalObservation(wrongSlot,owner).empty() &&
                    producer->externalDescriptions==descriptions && session.publicationPending(),
                    "duplicate dispatch changed its admitted slot");
            assertPreserved();

            session.abandonExternalObservation();
            require(!session.publicationPending() && !producer->dispatchSideEffect &&
                    producer->abandoned==abandoned+1,"failed dispatch could not be explicitly abandoned");
            session.abandonExternalObservation();
            require(producer->abandoned==abandoned+1,"settled observation was abandoned twice");
            epi_sculpt::ExperimentExternalLease stale{slot,7,100+slot};
            require(!session.publishExternalObservation(stale,owner).empty() &&
                    producer->externalDescriptions==descriptions && !session.publicationPending(),
                    "abandoned dispatch admitted a stale publication");
            assertPreserved();
            require(budget->allocateIdentity()==identity+1,"dispatch failure/cleanup spent a publication identity");
            ++failures;
        }
    }

    producer->dispatchFault=DispatchFault::None;
    const auto calls=producer->dispatchCalls;
    const auto descriptions=producer->externalDescriptions;
    epi_sculpt::ExperimentExternalLease lease{slotCount-1,7,200};
    check(session.dispatchExternalObservation(lease.slotIndex));
    require(session.publicationPending() && producer->dispatchCalls==calls+1,
            "valid continuation was not admitted exactly once");
    const auto identity=budget->allocateIdentity();
    check(session.publishExternalObservation(lease,owner));
    require(!session.publicationPending() && producer->externalDescriptions==descriptions+1 &&
            session.publication()->provenance.publicationGeneration==identity+1 &&
            budget->allocateIdentity()==identity+2,"continuation did not publish exactly one generation");
    require(session.publication()->provenance.acceptedSteps==accepted.acceptedSteps &&
            session.publication()->provenance.acceptedTimeSeconds==accepted.acceptedTimeSeconds &&
            session.currentAcceptedProvenance()->acceptedSteps==accepted.acceptedSteps &&
            session.currentAcceptedProvenance()->acceptedTimeSeconds==accepted.acceptedTimeSeconds &&
            producer->advanceCalls==advances,"continuation repeated accepted scientific work");
    require(!session.publishExternalObservation(lease,owner).empty() &&
            producer->externalDescriptions==descriptions+1,"continuation published the same observation twice");
    const auto abandoned=producer->abandoned;
    session.abandonExternalObservation();
    require(producer->abandoned==abandoned,"successful publication was abandoned afterward");
    std::cout<<"External dispatch settlement: two invalid slots, "<<failures
             <<" partial failures, cleanup and single-publication continuation passed\n";
}

// Replace only native quarantine operations. The guard, body session and slot
// ownership transitions below are production code; no GPU completion is modeled.
class ObservationTransport {
public:
    explicit ObservationTransport(const water::WaterBodySession& body) : body_(body) {}
    epi_sculpt::SculptureExternalSlotOwnership<3> ownership;
    epi_sculpt::SculptureExternalSlotTicket ticket{};
    epi_sculpt::ExperimentExternalLease lease{1,7,100};
    epi_sculpt::SculptureExternalSlotTicket lastTicket{};
    epi_sculpt::ExperimentExternalLease lastLease{};
    std::uint64_t lastGeneration=0;
    std::uint32_t lastSlot=~0u;
    unsigned leaseCalls=0,ticketCalls=0;
    bool refuse=false,sawPending=false;

    void begin(std::uint64_t generation=501) {
        std::uint64_t epoch=0;
        require(ownership.releaseFromVulkan(lease.slotIndex,&epoch),"fixture release failed");
        ticket={generation,epoch};
        require(ownership.acquireForOpenCl(lease.slotIndex,ticket),"fixture write admission failed");
    }
    bool quarantineTicket(std::uint32_t slot,epi_sculpt::SculptureExternalSlotTicket value) noexcept {
        ++ticketCalls;lastSlot=slot;lastTicket=value;sawPending=body_.publicationPending();
        return !refuse && ownership.quarantine(slot,value);
    }
    bool quarantine(const epi_sculpt::ExperimentExternalLease& value,std::uint64_t generation) noexcept {
        ++leaseCalls;lastLease=value;lastGeneration=generation;sawPending=body_.publicationPending();
        return !refuse && value.slotIndex==lease.slotIndex &&
            value.allocationGeneration==lease.allocationGeneration && value.readySerial==lease.readySerial &&
            generation==ticket.generation && ownership.quarantine(value.slotIndex,ticket);
    }
private:
    const water::WaterBodySession& body_;
};

void testRecoverySwitchTransport() {
    namespace island=epi::island01;
    using Purpose=island::IslandWaterSwitchPurpose;
    island::IslandWaterSwitchTransport candidate;
    bool externalDisabled=false;
    candidate.prepare(Purpose::TransportRecovery);
    require(!externalDisabled,"preparing recovery changed active transport before publication");
    candidate.cancel();candidate.publish(externalDisabled);
    require(!externalDisabled,"rejected recovery candidate changed active transport");

    candidate.prepare(Purpose::TransportRecovery);
    candidate.publish(externalDisabled);
    require(externalDisabled,"published recovery silently reenabled external transport");
    unsigned attachAttempts=0;
    for(unsigned turn=0;turn<8;++turn) {
        if(!externalDisabled)++attachAttempts; // Same flag consulted by the native host's attachment gate.
        candidate.publish(externalDisabled); // No new candidate: cannot reenable transport.
    }
    require(!attachAttempts && externalDisabled,"recovery fallback retried external attachment on later turns");

    candidate.prepare(Purpose::Selection);
    require(externalDisabled,"preparing user selection reenabled transport before first submitted draw");
    candidate.cancel();candidate.publish(externalDisabled);
    require(externalDisabled,"failed user selection discarded the active host fallback");
    candidate.prepare(Purpose::Selection);
    require(externalDisabled,"held user candidate changed active transport");
    candidate.publish(externalDisabled);
    require(!externalDisabled,"successful user selection could not restore automatic attachment");
    candidate.prepare(Purpose::TransportRecovery);
    candidate.prepare(Purpose::Selection);
    candidate.publish(externalDisabled);
    require(!externalDisabled,"superseded recovery intent leaked into ordinary selection");
    candidate.prepare(Purpose::TransportRecovery);candidate.cancel();
    candidate.prepare(Purpose::Selection);candidate.publish(externalDisabled);
    require(!externalDisabled,"cancelled recovery intent leaked into a later candidate");

    std::array<island::IslandWaterSwitchTransport,2> pair;
    std::array<bool,2> disabled{true,false};
    for(auto& entry:pair)entry.prepare(Purpose::TransportRecovery);
    require(disabled[0] && !disabled[1],"preparing coupled recovery changed active policy");
    for(auto& entry:pair)entry.cancel(); // One first-draw refusal discards both private intents.
    for(unsigned i=0;i<2;++i)pair[i].publish(disabled[i]);
    require(disabled[0] && !disabled[1],"rejected coastal pair changed active transport");
    for(auto& entry:pair)entry.prepare(Purpose::TransportRecovery);
    for(unsigned i=0;i<2;++i)pair[i].publish(disabled[i]); // Both first draws submitted.
    require(disabled[0] && disabled[1],"coupled recovery did not retain host transport for both bodies");
    for(auto& entry:pair)entry.prepare(Purpose::Selection);
    require(disabled[0] && disabled[1],"private paired selection changed admitted transport");
    for(unsigned i=0;i<2;++i)pair[i].publish(disabled[i]);
    require(!disabled[0] && !disabled[1],"published ordinary pair retained stale recovery policy");
    std::cout<<"Recovery transport: prepare/cancel/publish, retained fallback, ordinary retry and coupled policy passed\n";
}

void testLazyChannelFaultAdmission() {
    namespace island=epi::island01;
    using Action=island::IslandWaterRecoveryAction;
    const auto healthy=water::observeWaterChannelHealth(31,71,false,0,3);
    const auto fatal=water::observeWaterChannelHealth(31,71,true,0,3);
    island::IslandWaterTransportFault fault;
    bool busy=true;
    unsigned gates=0,requests=0;
    // Noncopyable gate proves that the ledger borrows the host's operation.
    struct Gate {
        unsigned& calls;bool& busy;
        Gate(unsigned& calls,bool& busy):calls(calls),busy(busy) {}
        Gate(const Gate&)=delete;
        bool operator()() {++calls;return busy;}
    } gate(gates,busy);
    const auto request=[&] {++requests;};
    for(unsigned turn=0;turn<100;++turn)
        require(fault.serviceWhenReady(healthy,false,gate,request)==Action::None,
                "healthy channel acquired a recovery action");
    require(!gates && !requests,"healthy recovery service evaluated host admission");
    for(unsigned turn=0;turn<3;++turn)
        require(fault.serviceWhenReady(fatal,false,gate,request)==Action::Deferred,
                "busy transition did not defer lazy recovery");
    require(gates==3 && !requests,"deferred service did not evaluate admission once per turn");
    busy=false;
    require(fault.serviceWhenReady(fatal,false,gate,request)==Action::Requested && gates==4 && requests==1,
            "clear lazy admission failed to issue one recovery request");
    for(unsigned turn=0;turn<8;++turn)
        require(fault.serviceWhenReady(fatal,true,gate,request)==Action::AlreadyRequested,
                "issued lazy recovery lost its identity");
    require(gates==4 && requests==1,"handled channel reevaluated admission or retried recovery");
    const auto poison=[]()->bool {throw std::runtime_error("unnecessary admission evaluation");};
    require(fault.serviceWhenReady(fatal,false,poison,request)==Action::AlreadyRequested,
            "handled channel did not skip a fallible host gate");
    const auto replacement=water::observeWaterChannelHealth(31,72,true,0,3);
    require(fault.serviceWhenReady(replacement,false,gate,request)==Action::Requested && gates==5 && requests==2,
            "new allocation did not independently evaluate admission");
    const auto fresh=water::observeWaterChannelHealth(32,72,false,0,3);
    require(fault.serviceWhenReady(fresh,false,poison,request)==Action::None,
            "healthy producer replacement inherited recovery admission");

    island::IslandWaterTransportFault gateFailure;
    bool propagated=false;
    try {
        (void)gateFailure.serviceWhenReady(healthy,true,[]()->bool {throw 17;},request);
    } catch(int value) {propagated=value==17;}
    require(propagated && requests==2,"gate exception issued recovery or lost classification");
    require(gateFailure.serviceWhenReady(healthy,false,gate,request)==Action::Requested && requests==3,
            "gate exception falsely marked recovery requested or lost its observed fault");
    require(gateFailure.serviceWhenReady(healthy,false,poison,request)==Action::AlreadyRequested && requests==3,
            "gate-failure continuation retried its recovery request");
    std::cout<<"Lazy recovery admission: healthy/handled gates skipped; deferred, identity and exception checks passed\n";
}

void testChannelFaultVisibility(water::WaterBodySession& session,const ControlledProducer& producer,
                                const water::WaterResourceBudget& budget) {
    namespace island=epi::island01;
    using Action=island::IslandWaterRecoveryAction;
    using Failure=water::WaterChannelFailure;
    const auto accepted=*session.currentAcceptedProvenance();
    const auto publication=*session.publication();
    const auto advances=producer.advanceCalls,requests=producer.publicationRequests,abandoned=producer.abandoned;
    const auto usage=budget.used();
    testRecoverySwitchTransport();
    testLazyChannelFaultAdmission();
    island::IslandEnvironmentSession environment;environment.setPaused(true);
    const auto pausedTime=environment.snapshot().authoredTimeSeconds;
    island::IslandWaterTransportFault fault;
    unsigned recoveryRequests=0;
    bool candidatePending=true;
    const auto request=[&] {require(!candidatePending,"fault overwrote a pending candidate");++recoveryRequests;};
    for (std::uint32_t unavailable=0;unavailable<3;++unavailable) {
        const auto health=water::observeWaterChannelHealth(accepted.instanceId,71,false,unavailable,3);
        require(health.instanceId==accepted.instanceId && health.allocationGeneration==71 &&
                health.failure==Failure::None,"held/partially unavailable channel classified as fatal");
        require(fault.service(health,false,false,request)==Action::None && !recoveryRequests,
                "healthy backpressure requested recovery");
    }
    const auto exhausted=water::observeWaterChannelHealth(accepted.instanceId,71,false,3,3);
    const auto fatal=water::observeWaterChannelHealth(accepted.instanceId,71,true,0,3);
    require(exhausted.failure==Failure::NoSafeSlots && fatal.failure==Failure::Faulted &&
            exhausted.requiresRecovery() && fatal.requiresRecovery(),"fatal channel facts were not exposed");
    require(water::observeWaterChannelHealth(1,1,true,3,3).failure==Failure::Faulted,
            "latched channel fault lost precedence");
    for (unsigned turn=0;turn<4;++turn)
        require(fault.service(fatal,false,candidatePending,request)==Action::Deferred && !recoveryRequests && candidatePending,
                "paused fault did not defer without disturbing the active transaction");
    candidatePending=false;
    require(fault.service(fatal,false,false,request)==Action::Requested && recoveryRequests==1,
            "paused fault failed to request recovery on the next admissible service turn");
    for (unsigned turn=0;turn<4;++turn)
        require(fault.service(fatal,true,false,request)==Action::AlreadyRequested && recoveryRequests==1,
                "repeated health/step errors duplicated recovery");
    const auto newAllocation=water::observeWaterChannelHealth(accepted.instanceId,72,false,3,3);
    require(fault.service(newAllocation,false,false,request)==Action::Requested && recoveryRequests==2,
            "new allocation did not get independent recovery admission");
    const auto newProducer=water::observeWaterChannelHealth(accepted.instanceId+1,72,true,0,3);
    require(fault.service(newProducer,false,false,request)==Action::Requested && recoveryRequests==3,
            "new producer did not get independent recovery admission");

    island::IslandWaterTransportFault stepFault;
    const auto healthy=water::observeWaterChannelHealth(accepted.instanceId,73,false,0,3);
    require(stepFault.service(healthy,true,true,request)==Action::Deferred,
            "stepping error bypassed transition admission");
    require(stepFault.service(healthy,false,false,request)==Action::Requested && recoveryRequests==4 &&
            stepFault.service(healthy,true,false,request)==Action::AlreadyRequested,
            "deferred stepping error was lost or retried");

    island::IslandWaterTransportFault throwingRequest;
    unsigned failedRequests=0;
    try {
        (void)throwingRequest.service(fatal,false,false,[&] {++failedRequests;throw 17;});
        require(false,"recovery callback exception was swallowed");
    } catch(int value) {require(value==17,"unexpected recovery exception");}
    require(throwingRequest.service(fatal,false,false,[&] {++failedRequests;})==Action::AlreadyRequested && failedRequests==1,
            "failed recovery callback was implicitly retried");
    require(fault.service(water::observeWaterChannelHealth(accepted.instanceId+2,74,false,0,3),false,false,request)==Action::None &&
            recoveryRequests==4,"healthy replacement inherited another channel's recovery state");

    const auto after=*session.currentAcceptedProvenance();
    require(after.acceptedSteps==accepted.acceptedSteps && after.acceptedTimeSeconds==accepted.acceptedTimeSeconds &&
            after.instanceId==accepted.instanceId && after.resetEpoch==accepted.resetEpoch &&
            after.transportGeneration==accepted.transportGeneration && producer.advanceCalls==advances &&
            producer.publicationRequests==requests && producer.abandoned==abandoned,
            "host fault observation advanced or abandoned accepted science");
    require(session.publication()->provenance.publicationGeneration==publication.provenance.publicationGeneration &&
            session.publication()->fields[0].external->owner==publication.fields[0].external->owner &&
            environment.snapshot().paused && environment.snapshot().authoredTimeSeconds==pausedTime,
            "host fault observation replaced retained resources or changed pause/time");
    requireUsage(budget,usage.hostBytes,usage.deviceBytes);
    std::cout<<"Channel fault visibility: paused/deferred/once-only/new-identity/error contracts passed\n";
}

void testObservationAttemptSettlement() {
    std::shared_ptr<ControlledProducer> producer;
    water::WaterMethodRegistry registry;
    water::WaterMethodDescriptor descriptor;
    descriptor.id="test.settlement";
    descriptor.capabilities.regions={water::RegionKind::Lake};
    descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
    descriptor.capabilities.outputs={water::FieldRole::SurfaceDisplacement};
    descriptor.validate=[](const water::WaterProducerInit&) {return std::string{};};
    descriptor.estimate=[](const water::WaterProducerInit&) {return water::WaterResourceEstimate{64,0};};
    descriptor.factory=[&](const water::WaterProducerInit& init) {
        producer=std::make_shared<ControlledProducer>(init);return producer;
    };
    require(registry.add(std::move(descriptor)),"register settlement fixture");
    auto budget=std::make_shared<water::WaterResourceBudget>();
    water::WaterBodySession session(bodyWithFields(),registry,budget);
    check(session.requestSwitch("test.settlement",{"initial"},1,0));
    producer->ready=true;producer->blocked=false;
    check(session.pollCandidate());(void)session.commitCandidate();
    check(session.advance(.25));check(session.beginExternalTransport(7));
    const auto accepted=*session.currentAcceptedProvenance();
    const auto original=*session.publication();
    const auto advances=producer->advanceCalls;
    const auto usage=budget->used();
    const auto preserved=[&] {
        const auto clock=*session.currentAcceptedProvenance();
        require(clock.acceptedSteps==accepted.acceptedSteps && clock.acceptedTimeSeconds==accepted.acceptedTimeSeconds &&
                clock.instanceId==accepted.instanceId && clock.resetEpoch==accepted.resetEpoch &&
                clock.transportGeneration==accepted.transportGeneration && producer->advanceCalls==advances,
                "observation cleanup changed accepted science or identity");
        require(session.publication()->provenance.publicationGeneration==original.provenance.publicationGeneration &&
                sameOwner(session.publication()->fields[0].bytes,original.fields[0].bytes),
                "observation cleanup replaced the last publication");
        requireUsage(*budget,usage.hostBytes,usage.deviceBytes);
    };

    unsigned cases=0;
    for (bool hasLease : {false,true}) for (bool refuse : {false,true})
    for (bool unwind : {false,true}) for (bool alreadyFaulted : {false,true}) {
        ObservationTransport transport(session);transport.begin();transport.refuse=refuse;
        bool faulted=alreadyFaulted;
        const auto abandoned=producer->abandoned;
        const auto identity=budget->allocateIdentity();
        const auto fail=[&] {
            water::detail::WaterObservationAttempt attempt(session,transport,faulted,transport.lease.slotIndex,transport.ticket);
            check(session.dispatchExternalObservation(transport.lease.slotIndex));
            if (hasLease) {
                require(transport.ownership.releaseFromOpenCl(transport.lease.slotIndex,transport.ticket),"fixture ready failed");
                attempt.recordLease(transport.lease);
            }
            if (unwind) throw 42; // Nonstandard exception must settle just like an ordinary refusal.
        };
        try {fail();} catch (int value) {require(unwind && value==42,"unexpected unwind");}
        require(faulted==(alreadyFaulted || refuse),"rejected observation quarantine did not latch the channel fault");
        require(producer->abandoned==abandoned+1 && !session.publicationPending() && !transport.sawPending,
                "observation was not abandoned exactly once before quarantine");
        require(transport.leaseCalls==unsigned(hasLease) && transport.ticketCalls==unsigned(!hasLease),
                "cleanup retried or selected the wrong handoff kind");
        if (hasLease)
            require(transport.lastLease.slotIndex==transport.lease.slotIndex &&
                    transport.lastLease.allocationGeneration==transport.lease.allocationGeneration &&
                    transport.lastLease.readySerial==transport.lease.readySerial &&
                    transport.lastGeneration==transport.ticket.generation,"lease cleanup changed identity");
        else
            require(transport.lastSlot==transport.lease.slotIndex && transport.lastTicket.epoch==transport.ticket.epoch &&
                    transport.lastTicket.generation==transport.ticket.generation,"ticket cleanup changed identity");
        preserved();
        require(budget->allocateIdentity()==identity+1,"cleanup spent a publication identity");
        ++cases;
    }

    for (bool hasLease : {false,true}) {
        ObservationTransport transport(session);transport.begin();bool faulted=false;
        const auto abandoned=producer->abandoned;
        {
            water::detail::WaterObservationAttempt attempt(session,transport,faulted,transport.lease.slotIndex,transport.ticket);
            check(session.dispatchExternalObservation(transport.lease.slotIndex));
            if (hasLease) attempt.recordLease(transport.lease);
            // Simulate a delayed cleanup after the transport has moved on. The
            // old guard must not quarantine or retry against this newer ticket.
            require(transport.ownership.quarantine(transport.lease.slotIndex,transport.ticket),"fixture quarantine failed");
            require(transport.ownership.recoverQuarantined(transport.lease.slotIndex),"fixture recovery failed");
            transport.begin(602);++transport.lease.readySerial;
        }
        require(faulted && producer->abandoned==abandoned+1 &&
                transport.ownership.state(transport.lease.slotIndex)==epi_sculpt::SculptureExternalSlotState::OpenClWriting &&
                transport.ticketCalls+transport.leaseCalls==1,"stale cleanup changed newer ownership or retried");
        epi_sculpt::SculptureExternalSlotSnapshot current;
        require(transport.ownership.inspect(transport.lease.slotIndex,&current) &&
                current.ticket.generation==602 && current.ticket.epoch==transport.ticket.epoch,
                "stale cleanup rewrote the live ticket");
        preserved();++cases;
    }

    ObservationTransport transport(session);transport.begin();bool faulted=false;
    const auto abandoned=producer->abandoned;
    {
        water::detail::WaterObservationAttempt attempt(session,transport,faulted,transport.lease.slotIndex,transport.ticket);
        check(session.dispatchExternalObservation(transport.lease.slotIndex));
        require(transport.ownership.releaseFromOpenCl(transport.lease.slotIndex,transport.ticket),"fixture ready failed");
        attempt.recordLease(transport.lease);
        check(session.publishExternalObservation(transport.lease,std::make_shared<DummyExternalOwner>()));
        attempt.commit();
    }
    require(!faulted && !session.publicationPending() && producer->abandoned==abandoned &&
            !transport.leaseCalls && !transport.ticketCalls,"committed publication was cleaned up as failure");
    require(session.publication()->provenance.publicationGeneration>original.provenance.publicationGeneration &&
            session.currentAcceptedProvenance()->acceptedSteps==accepted.acceptedSteps &&
            session.currentAcceptedProvenance()->acceptedTimeSeconds==accepted.acceptedTimeSeconds &&
            producer->advanceCalls==advances,"committed observation replayed accepted science");
    std::cout<<"Observation attempt settlement: "<<cases<<" failure/unwind/stale cases and committed publication passed\n";
    testChannelFaultVisibility(session,*producer,*budget);
}

void testElapsedTransportAdmission() {
    std::shared_ptr<ControlledProducer> producer;
    water::WaterMethodRegistry registry;
    water::WaterMethodDescriptor descriptor;
    descriptor.id="test.elapsed";descriptor.displayName="Elapsed admission";
    descriptor.capabilities.regions={water::RegionKind::Lake};
    descriptor.capabilities.boundaries={water::BoundaryKind::Closed};
    descriptor.capabilities.outputs={water::FieldRole::SurfaceDisplacement};
    descriptor.validate=[](const water::WaterProducerInit&) {return std::string{};};
    descriptor.estimate=[](const water::WaterProducerInit&) {return water::WaterResourceEstimate{64,0};};
    descriptor.factory=[&](const water::WaterProducerInit& init) {
        producer=std::make_shared<ControlledProducer>(init);return producer;
    };
    require(registry.add(std::move(descriptor)),"register elapsed fixture");
    water::WaterBodyDefinition body;body.bodyId="elapsed-lake";body.region=water::RegionKind::Lake;
    body.domain.widthMetres=body.domain.lengthMetres=2;body.domain.generation=1;
    body.domain.samplesX=body.domain.samplesZ=2;
    auto budget=std::make_shared<water::WaterResourceBudget>();
    water::WaterBodySession session(body,registry,budget);
    const auto externalAdvance=[&](double seconds) {
        return water::WaterExternalChannel::advanceAdmitted(session,seconds);
    };
    require(!session.advance(.125).empty() && !externalAdvance(.125).empty() && !session.requestPublication().empty(),
            "elapsed request without active producer accepted");
    // A host publication can carry a transport epoch without enabling interop.
    check(session.requestSwitch("test.elapsed",{"initial"},1,7));
    producer->ready=true;producer->blocked=false;
    check(session.pollCandidate());(void)session.commitCandidate();
    unsigned refusals=0,publicationRefusals=0;
    const auto refused=[&](auto&& request,bool elapsed=true) {
        const auto calls=producer->advanceCalls;
        const auto requests=producer->publicationRequests;
        const auto clock=*session.currentAcceptedProvenance();
        const auto generation=session.publication()->provenance.publicationGeneration;
        const auto bytes=session.publication()->fields[0].bytes;
        const bool pending=session.publicationPending();
        const auto used=budget->used();
        require(!request().empty(),"invalid water transport admission accepted");
        if(elapsed)++refusals;else ++publicationRefusals;
        const auto after=*session.currentAcceptedProvenance();
        require(producer->advanceCalls==calls && producer->publicationRequests==requests && after.acceptedSteps==clock.acceptedSteps &&
                after.acceptedTimeSeconds==clock.acceptedTimeSeconds,
                "refused transport request reached producer or changed accepted clock");
        require(session.publication()->provenance.publicationGeneration==generation &&
                session.publication()->fields[0].bytes==bytes && session.publicationPending()==pending &&
                budget->used().hostBytes==used.hostBytes && budget->used().deviceBytes==used.deviceBytes,
                "refused transport request changed publication, pending state or budget");
    };
    const double invalid[]={std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity(),-.125};
    refused([&]{return externalAdvance(.125);});
    for(double seconds:invalid)refused([&]{return session.advance(seconds);});
    auto calls=producer->advanceCalls;
    const auto initialClock=*session.currentAcceptedProvenance();
    check(session.advance(0));
    require(producer->advanceCalls==calls+1 && session.currentAcceptedProvenance()->acceptedSteps==initialClock.acceptedSteps,
            "host zero-delta semantics changed");
    const auto requestsBeforeHost=producer->publicationRequests;
    check(session.requestPublication());
    require(producer->publicationRequests==requestsBeforeHost+1 && session.publicationPending(),
            "host snapshot with a nonzero transport epoch was not requested once");
    refused([&]{return session.requestPublication();},false);
    producer->ready=false;
    check(session.pollPublication());
    require(session.publicationPending() && producer->publicationRequests==requestsBeforeHost+1,
            "asynchronous host polling repeated or discarded its request");
    calls=producer->advanceCalls;
    check(session.advance(.125));
    require(session.publicationPending() && producer->advanceCalls==calls+1 &&
            session.currentAcceptedProvenance()->acceptedTimeSeconds==initialClock.acceptedTimeSeconds+.125,
            "host asynchronous observation incorrectly blocked elapsed advance");
    producer->ready=true;check(session.pollPublication());
    producer->blocked=true;calls=producer->advanceCalls;
    const auto held=*session.currentAcceptedProvenance();
    check(session.advance(.125));
    require(producer->advanceCalls==calls+1 && session.currentAcceptedProvenance()->acceptedSteps==held.acceptedSteps,
            "blocked producer changed accepted time");
    producer->blocked=false;
    check(session.beginExternalTransport(17));
    refused([&]{return session.requestPublication();},false);
    refused([&]{return session.advance(.125);});
    refused([&]{return session.advance(0);});
    for(double seconds:invalid) {
        refused([&]{return session.advance(seconds);});
        refused([&]{return externalAdvance(seconds);});
    }
    calls=producer->advanceCalls;
    check(externalAdvance(0));
    require(producer->advanceCalls==calls+1 && session.currentAcceptedProvenance()->acceptedSteps==held.acceptedSteps,
            "external zero-delta semantics changed");
    check(externalAdvance(.125));
    require(session.currentAcceptedProvenance()->acceptedSteps==held.acceptedSteps+1 &&
            session.currentAcceptedProvenance()->acceptedTimeSeconds==held.acceptedTimeSeconds+.125,
            "admitted external elapsed opportunity did not advance once");
    check(session.dispatchExternalObservation(0));
    refused([&]{return session.requestPublication();},false);
    for(double seconds:invalid) {
        refused([&]{return session.advance(seconds);});
        refused([&]{return externalAdvance(seconds);});
    }
    for(double seconds:{0.0,.125}) {
        refused([&]{return session.advance(seconds);});
        refused([&]{return externalAdvance(seconds);});
    }
    session.abandonExternalObservation();
    refused([&]{return session.requestPublication();},false);
    check(externalAdvance(.125));
    require(session.currentAcceptedProvenance()->acceptedSteps==held.acceptedSteps+2,
            "external continuation after abandonment changed accepted step count");
    session.endExternalTransport();
    refused([&]{return externalAdvance(.125);});
    check(session.advance(.125));
    require(session.currentAcceptedProvenance()->acceptedSteps==held.acceptedSteps+3,
            "host continuation after transport settlement failed");
    const auto requestsAfterTeardown=producer->publicationRequests;
    const auto clockBeforeSnapshot=*session.currentAcceptedProvenance();
    check(session.requestPublication());check(session.pollPublication());
    require(producer->publicationRequests==requestsAfterTeardown+1 && !session.publicationPending() &&
            session.publication()->provenance.transportGeneration==0 &&
            session.publication()->provenance.acceptedSteps==clockBeforeSnapshot.acceptedSteps &&
            session.publication()->provenance.acceptedTimeSeconds==clockBeforeSnapshot.acceptedTimeSeconds &&
            session.currentAcceptedProvenance()->acceptedSteps==clockBeforeSnapshot.acceptedSteps &&
            session.currentAcceptedProvenance()->acceptedTimeSeconds==clockBeforeSnapshot.acceptedTimeSeconds,
            "host snapshot after external teardown failed or advanced mathematics");
    std::cout<<"Elapsed transport admission: "<<refusals<<" refusals and host/external continuation passed\n";
    std::cout<<"Host publication admission: "<<publicationRefusals<<" refusals and asynchronous host recovery passed\n";
}
}

int main() {
    try {
        testBodyRetentionAliases();
        testBodyRetentionFailureAtomicity();
        testPrechargedBodyRetention();
        testBodyCapabilityPreflight();
        run();
        testCheckedExternalRetirement();
        testExternalPublicationAdmission();
        testExternalDispatchFailureSettlement();
        testObservationAttemptSettlement();
        testElapsedTransportAdmission();
    } catch(const std::exception& e) {
        std::cerr<<"WaterBodySession contract failure: "<<e.what()<<'\n';
        return 1;
    }
    std::cout<<"WaterBodySession contracts passed\n";
}

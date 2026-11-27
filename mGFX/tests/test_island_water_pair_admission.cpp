// Execute actual pair admission/recording/publication branches with real sessions.
// Terrain, coverage and native draw effects are controlled; no GPU work runs.
#include "water/WaterBodySession.h"
#include "mgfx/DrawSelection.h"
#include "island01/IslandWaterSwitchIdentity.h"
#include "island01/IslandWaterSwitchTransport.h"
#include <array>
#include <functional>
#include <iostream>
#include <stdexcept>

namespace water = epi_sculpt::water;
namespace island = epi::island01;
using mgfx::DrawSelectionScope;

void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void check(const std::string& error) { if (!error.empty()) throw std::runtime_error(error); }
struct NativeLoss : std::runtime_error { using std::runtime_error::runtime_error; };
void rethrowNativeLoss(const std::exception& error) {
    if (dynamic_cast<const NativeLoss*>(&error)) throw NativeLoss(error.what());
}

struct FrameInputs {
    bool submitted = false, fallback = true, surface = true, horizon = true, active = true;
};
struct FixtureEngine {
    struct FrameLoop { bool active = true; bool frameActive() const { return active; } } loop;
    FrameInputs inputs;
    std::function<void()> observeCandidate;
    unsigned surfaceCalls = 0, horizonCalls = 0;
    FrameLoop& frameLoop() { return loop; }
};
struct FixtureDrawQueue {
    std::vector<int> m_items;
    void rollbackItems(std::size_t first) { m_items.resize(first); }
    void eraseItems(std::size_t first,std::size_t last) {
        m_items.erase(m_items.begin()+first,m_items.begin()+last);
    }
};
struct FixtureDrawable {
    FixtureEngine* m_engine;
    FixtureDrawQueue* m_dq;
    DrawSelectionScope* m_drawSelectionScope=nullptr;
    bool tryOwnedAlternatives(const std::function<bool()>& fallback,
                              const std::function<bool()>& candidate, bool& candidateSelected);
};
namespace vk { bool frameOutcomeSubmitted(bool submitted) { return submitted; } }
namespace epi_sculpt {
unsigned waterSurfaceLookFeatureFlags(int) { return 0; }
namespace water {
enum class WaterInspectionMode { Off };
// Only renderer effects are substituted; the production selection body and
// submitted promotion execute verbatim against real candidate publications.
struct WaterSurfaceRenderer {
    int identity;
    explicit WaterSurfaceRenderer(int id) : identity(id) {}
    std::optional<int> presentationObservation() const { return identity; }
    double inspectionAgeSeconds() const { return 0; }
    bool inspectionDataAvailable() const { return true; }
    static bool drawSeamPair(FixtureEngine& engine, FixtureDrawable& draw,
        WaterSurfaceRenderer&, const WaterPublication&, WaterSurfaceRenderer&,
        const WaterPublication&, int, unsigned) {
        engine.observeCandidate(); ++engine.surfaceCalls;
        draw.m_dq->m_items.push_back(101); draw.m_dq->m_items.push_back(102);
        return engine.inputs.surface;
    }
};
} // namespace water
} // namespace epi_sculpt
water::WaterInspectionMode waterInspection(int) { return water::WaterInspectionMode::Off; }
void configureWaterInspection(water::WaterSurfaceRenderer&, int, water::WaterBodySession*) {}

struct FrameResult {
    bool staged = true, unchangedDuringRecording = true;
    std::array<bool,2> selected{}, attempted{};
    unsigned surfaceCalls = 0, horizonCalls = 0;
    std::vector<int> items;
};

namespace epi::island01 {
struct IslandOceanHorizon {
    int identity = 17;
    bool draw(FixtureDrawable& draw, const water::WaterPublication&,
              const std::optional<int>&, int, unsigned) const {
        auto& engine = *draw.m_engine;
        engine.observeCandidate(); ++engine.horizonCalls;
        draw.m_dq->m_items.push_back(103);
        return engine.inputs.horizon;
    }
};
enum class IslandWaterRegion { Ocean, Coast, Lake };
struct IslandWorldPublication { bool refuseCoverage = false; };
struct IslandWaterBodyRequest {
    IslandWaterRegion region = IslandWaterRegion::Ocean;
    std::uint32_t samplesX = 5, samplesZ = 5;
    bool refuseCoverage = false;
    bool operator==(const IslandWaterBodyRequest&) const = default;
};
struct IslandWaterCoverage {
    IslandWaterBodyRequest coastRequest;
    std::uint64_t identity = 0;
    bool operator==(const IslandWaterCoverage&) const = default;
};
struct Preparation {
    std::optional<IslandWaterRegion> refuseRegion, nativeLossRegion;
};
IslandWaterBodyRequest defaultIslandWaterRequest(const IslandWorldPublication& world,
    IslandWaterRegion region, std::string_view method, const water::WaterMethodRegistry& registry) {
    const auto* descriptor = registry.find(method);
    if (!descriptor || !descriptor->islandDomain) throw std::runtime_error("unknown paired method");
    return {region, descriptor->islandDomain->samplesX, descriptor->islandDomain->samplesZ, world.refuseCoverage};
}
water::WaterBodyDefinition makeIslandWaterBody(const IslandWorldPublication&,
    const IslandWaterBodyRequest& request, const std::shared_ptr<Preparation>& preparation) {
    if (preparation->nativeLossRegion == request.region) throw NativeLoss("paired native loss");
    if (preparation->refuseRegion == request.region) throw std::runtime_error("paired terrain refused");
    water::WaterBodyDefinition body;
    body.bodyId = request.region == IslandWaterRegion::Ocean ? "ocean" : "coast";
    body.region = water::RegionKind::Ocean;
    body.domain.widthMetres = body.domain.lengthMetres = 2;
    body.domain.samplesX = request.samplesX; body.domain.samplesZ = request.samplesZ;
    body.domain.generation = 11; body.domain.boundary = water::BoundaryKind::Open;
    return body;
}
bool planIslandWaterCoverage(const water::WaterDomain& ocean,
    const IslandWaterBodyRequest& coast, IslandWaterCoverage& coverage, std::string& error) {
    if (coast.refuseCoverage) { error = "paired coverage refused"; return false; }
    coverage.coastRequest = coast; coverage.identity = ocean.generation;
    return true;
}
} // namespace epi::island01

struct ProducerObservation {
    unsigned created = 0, live = 0, advances = 0, polls = 0;
};
class Producer final : public water::WaterProducer {
public:
    Producer(water::WaterProducerInit init, std::shared_ptr<ProducerObservation> observation)
        : init_(std::move(init)), observation_(std::move(observation)) {
        ++observation_->created; ++observation_->live;
    }
    ~Producer() override { --observation_->live; }
    void advance(double) override { ++observation_->advances; throw std::runtime_error("request advanced mathematics"); }
    std::optional<water::WaterAcceptedClock> acceptedClock() const noexcept override { return water::WaterAcceptedClock{}; }
    void requestPublication() override {}
    std::optional<water::WaterPublication> pollPublication() override {
        ++observation_->polls;
        water::WaterPublication p; p.domain = init_.body.domain;
        auto& v = p.provenance;
        v.bodyId = init_.body.bodyId; v.implementationId = init_.implementationId;
        v.configurationId = init_.configuration.id; v.instanceId = init_.instanceId;
        v.resetEpoch = init_.resetEpoch; v.domainGeneration = init_.body.domain.generation;
        v.deviceGeneration = init_.deviceGeneration; v.transportGeneration = init_.transportGeneration;
        p.fields.push_back({water::FieldRole::SurfaceDisplacement, water::FieldSchema::RippleHeightF32V1,
            p.domain.samplesX, p.domain.samplesZ,
            std::make_shared<std::vector<std::uint8_t>>(std::size_t(p.domain.samplesX) * p.domain.samplesZ * 4, 0)});
        return p;
    }
private:
    water::WaterProducerInit init_;
    std::shared_ptr<ProducerObservation> observation_;
};

struct PairHost {
    struct State {
        std::array<std::string,4> methodIds, configurationIds, requestedMethodIds, requestedConfigurationIds;
        std::uint32_t lakeSamples = 129, requestedLakeSamples = 129;
    } state;
    struct Environment {
        struct Snapshot { struct Forcing { double oceanTideOffsetMetres = 0; } forcing; } value;
        Snapshot snapshot() const { return value; }
    } environment;
    std::optional<island::IslandWorldPublication> applied{std::in_place};
    water::WaterMethodRegistry registry;
    std::shared_ptr<ProducerObservation> observation = std::make_shared<ProducerObservation>();
    std::shared_ptr<water::WaterResourceBudget> waterBudget = std::make_shared<water::WaterResourceBudget>();
    std::shared_ptr<island::Preparation> aggregateBudget = std::make_shared<island::Preparation>();
    std::array<std::unique_ptr<water::WaterBodySession>,4> bodies, pendingSwitch;
    std::array<std::uint64_t,4> pendingSwitchIdentity{};
    bool runtimePendingIs(const char*) const { throw std::logic_error("pair fixture unexpectedly accessed lake runtime"); }
    void runtimeRejectPending(const std::string&) { throw std::logic_error("pair fixture unexpectedly rejected lake runtime"); }
    // Sentinels model already-owned presentation state, never native execution.
    std::array<std::unique_ptr<water::WaterSurfaceRenderer>,4> activeSwitchRenderers, switchRenderers;
    std::array<std::shared_ptr<int>,4> channels;
    std::unique_ptr<island::IslandOceanHorizon> switchHorizon;
    std::shared_ptr<int> switchPairProfile;
    std::array<island::IslandWaterSwitchTransport,4> switchTransport;
    std::array<bool,4> switchPrepared{}, externalDisabled{};
    std::optional<island::IslandWaterCoverage> pendingPairCoverage;
    unsigned switchPairProbeStage = 0;
    bool switchPairCoastPublication = false, switchPairReady = false;
    bool pendingPairCommitted = false, pendingPairTideStarted = false, pairSwitchPending = false;
    std::uint64_t deviceEpoch = 7;
    // Surrounding native state is represented by owned values. Its production
    // promotion/reset statements still run, without simulating GPU completion.
    island::IslandOceanHorizon horizon;
    std::optional<island::IslandWaterCoverage> activeCoverage;
    std::vector<int> offshoreHistory{1}, seamHistory{2};
    std::optional<int> fullOceanFallback{3}, pairedOcean{4}, pairedCoast{5};
    std::shared_ptr<int> pairedProfile = std::make_shared<int>(6);
    std::uint64_t probeOceanInstance = 31, probeCoastInstance = 32;
    std::array<std::optional<int>,4> fallbackWater{}, fallbackObservation{};
    std::array<bool,4> fallbackFromBaseline{}, externalFault{}, restoreWaterRequest{};
    std::array<std::uint64_t,4> externalAttempted{};
    std::array<int,4> lastForcing{};
    std::array<std::string,4> transportStatus;
    std::string message;

    struct PresentationFacts {
        int horizon;
        std::optional<island::IslandWaterCoverage> coverage;
        std::vector<int> offshore, seam;
        std::optional<int> fullOcean, pairedOcean, pairedCoast;
        int* profile;
        std::uint64_t oceanInstance, coastInstance;
        std::array<std::optional<int>,4> fallback, observation;
        std::array<bool,4> baseline, faults;
        std::array<std::uint64_t,4> attempted;
        std::array<int,4> forcing;
        bool operator==(const PresentationFacts&) const = default;
    };
    PresentationFacts presentationFacts() const {
        return {horizon.identity,activeCoverage,offshoreHistory,seamHistory,fullOceanFallback,pairedOcean,pairedCoast,
            pairedProfile.get(),probeOceanInstance,probeCoastInstance,fallbackWater,fallbackObservation,
            fallbackFromBaseline,externalFault,externalAttempted,lastForcing};
    }

    PairHost();
    void preparePending(island::IslandWaterSwitchPurpose purpose = island::IslandWaterSwitchPurpose::TransportRecovery);
    FrameResult frame(const FrameInputs& inputs);
    std::string request(unsigned index, const std::string& method, const std::string& configuration,
                        island::IslandWaterSwitchPurpose purpose = island::IslandWaterSwitchPurpose::Selection);
    std::string requestPair(const std::string& oceanMethod, const std::string& oceanConfiguration,
        const std::string& coastMethod, const std::string& coastConfiguration,
        std::uint64_t oceanGeneration, std::uint64_t coastGeneration);
    water::WaterConfiguration configurationFromId(const std::string& id) {
        if (id == "parse-failure") throw std::runtime_error("paired configuration refused");
        return {id};
    }
    template<class... Args> water::WaterBodyDefinition makeLaboratoryBody(Args&&...) {
        throw std::runtime_error("laboratory is outside the paired fixture");
    }
    std::array<bool,2> policy(unsigned index) const {
        auto a = switchTransport[index], b = switchTransport[index];
        bool first = false, second = true; a.publish(first); b.publish(second);
        return {first, second};
    }
};
#include "island_water_pair_branches.inc"

PairHost::PairHost() {
    for (const char* name : {"test.ocean", "test.coast", "test.ocean-next", "test.coast-next", "gallery.clearwater"}) {
        water::WaterMethodDescriptor method; method.id = name;
        method.capabilities.regions = {water::RegionKind::Ocean};
        method.capabilities.boundaries = {water::BoundaryKind::Open};
        method.capabilities.outputs = {water::FieldRole::SurfaceDisplacement};
        method.capabilities.acceptsTide = method.id == "gallery.clearwater";
        method.islandDomain.emplace(); method.islandDomain->ocean = true;
        method.islandDomain->samplesX = method.islandDomain->samplesZ = 5;
        method.validate = [](const auto& init) {
            return init.configuration.id == "denied" ? std::string("paired producer refused") : std::string{};
        };
        method.estimate = [](const auto&) { return water::WaterResourceEstimate{32,16}; };
        method.factory = [seen = observation](const auto& init) { return std::make_shared<Producer>(init, seen); };
        require(registry.add(std::move(method), true), "fixture method registration failed");
    }
    check(requestPair("test.ocean", "active-ocean", "test.coast", "active-coast", 0, 0));
    // Establish the active pair as fixture input. Only subsequent replacement
    // frames execute the production recording/submitted publication branches.
    for (unsigned i : {0u,2u}) {
        check(pendingSwitch[i]->pollCandidate()); (void)pendingSwitch[i]->commitCandidate();
        bodies[i] = std::move(pendingSwitch[i]);
        const auto& p = bodies[i]->publication()->provenance;
        state.methodIds[i] = state.requestedMethodIds[i] = p.implementationId;
        state.configurationIds[i] = state.requestedConfigurationIds[i] = p.configurationId;
        activeSwitchRenderers[i] = std::make_unique<water::WaterSurfaceRenderer>(i); channels[i] = std::make_shared<int>(i);
        switchTransport[i].cancel();
    }
    activeCoverage = pendingPairCoverage; pendingPairCoverage.reset(); pairSwitchPending = false;
}

void PairHost::preparePending(island::IslandWaterSwitchPurpose purpose) {
    check(request(0, "test.ocean-next", "pending-ocean", purpose));
    check(request(2, "test.coast-next", "pending-coast", purpose));
    for (unsigned i : {0u,2u}) {
        check(pendingSwitch[i]->pollCandidate()); (void)pendingSwitch[i]->commitCandidate();
        const auto& p = pendingSwitch[i]->publication()->provenance;
        require(p.implementationId == state.requestedMethodIds[i] && p.configurationId == state.requestedConfigurationIds[i],
                "one-member edit lost partner requested identity");
        switchRenderers[i] = std::make_unique<water::WaterSurfaceRenderer>(i + 100);
    }
    switchHorizon = std::make_unique<island::IslandOceanHorizon>(); switchHorizon->identity = 201;
    switchPairProfile = std::make_shared<int>(202);
    switchPairProbeStage = 2; switchPairCoastPublication = true; switchPairReady = true;
    pendingPairCommitted = true; pendingPairTideStarted = true;
}

struct Snapshot {
    PairHost::State state;
    std::array<water::WaterBodySession*,2> active{}, pending{};
    std::array<const water::WaterPublication*,2> activePublications{}, pendingPublications{};
    std::array<water::WaterSurfaceRenderer*,2> activeSwitchRenderers{}, renderers{};
    std::array<int*,2> channels{};
    std::array<bool,2> disabled{};
    std::array<std::array<bool,2>,2> policies{};
    island::IslandOceanHorizon* horizon; int* profile;
    std::optional<island::IslandWaterCoverage> coverage;
    unsigned stage, live, polls;
    bool coastPublication, ready, committed, tideStarted, pairPending;
    water::WaterResourceEstimate bytes;
    PairHost::PresentationFacts presentation;
    explicit Snapshot(const PairHost& h) : state(h.state), horizon(h.switchHorizon.get()), profile(h.switchPairProfile.get()),
        coverage(h.pendingPairCoverage),
        stage(h.switchPairProbeStage), live(h.observation->live), polls(h.observation->polls),
        coastPublication(h.switchPairCoastPublication), ready(h.switchPairReady), committed(h.pendingPairCommitted),
        tideStarted(h.pendingPairTideStarted), pairPending(h.pairSwitchPending), bytes(h.waterBudget->used()),
        presentation(h.presentationFacts()) {
        for (unsigned n=0; n<2; ++n) {
            const unsigned i = n*2;
            active[n] = h.bodies[i].get(); pending[n] = h.pendingSwitch[i].get();
            activePublications[n] = active[n] && active[n]->publication() ? &*active[n]->publication() : nullptr;
            pendingPublications[n] = pending[n] && pending[n]->publication() ? &*pending[n]->publication() : nullptr;
            activeSwitchRenderers[n] = h.activeSwitchRenderers[i].get(); renderers[n] = h.switchRenderers[i].get();
            channels[n] = h.channels[i].get(); disabled[n] = h.externalDisabled[i]; policies[n] = h.policy(i);
        }
    }
    void requireActivePreserved(const PairHost& h) const {
        for (unsigned n=0; n<2; ++n) {
            const unsigned i=n*2;
            require(h.bodies[i].get()==active[n] && &*h.bodies[i]->publication()==activePublications[n] &&
                h.activeSwitchRenderers[i].get()==activeSwitchRenderers[n] && h.channels[i].get()==channels[n] &&
                h.externalDisabled[i]==disabled[n], "request changed active pair owners or transport");
            const auto& p=h.bodies[i]->publication()->provenance;
            require(p.acceptedSteps==0 && p.acceptedTimeSeconds==0, "request changed accepted pair clocks");
        }
        require(h.state.methodIds==state.methodIds && h.state.configurationIds==state.configurationIds,
                "request published active pair identity");
        require(h.presentationFacts()==presentation, "request changed active pair presentation history");
        require(h.observation->advances==0 && h.observation->polls==polls, "request ran mathematical or observation work");
    }
    void requirePreserved(const PairHost& h) const {
        requireActivePreserved(h);
        for (unsigned n=0; n<2; ++n) {
            const unsigned i=n*2;
            require(h.pendingSwitch[i].get()==pending[n], "refusal changed pending pair owners");
            require((pending[n] ? &*h.pendingSwitch[i]->publication() : nullptr)==pendingPublications[n] &&
                h.switchRenderers[i].get()==renderers[n] && h.policy(i)==policies[n],
                "refusal changed pending pair publication, renderer or transport intent");
        }
        require(h.state.requestedMethodIds==state.requestedMethodIds &&
            h.state.requestedConfigurationIds==state.requestedConfigurationIds &&
            h.state.requestedLakeSamples==state.requestedLakeSamples, "refusal changed requested pair metadata");
        require(h.switchHorizon.get()==horizon && h.switchPairProfile.get()==profile &&
            h.pendingPairCoverage==coverage &&
            h.switchPairProbeStage==stage && h.switchPairCoastPublication==coastPublication && h.switchPairReady==ready &&
            h.pendingPairCommitted==committed && h.pendingPairTideStarted==tideStarted && h.pairSwitchPending==pairPending,
            "refusal changed prepared pair seam state");
        const auto used=h.waterBudget->used();
        require(used.hostBytes==bytes.hostBytes && used.deviceBytes==bytes.deviceBytes && h.observation->live==live,
                "refusal leaked or released pair reservations or producers");
    }
};

enum class Fault { NoWorld, Coverage, OceanTerrain, CoastTerrain, OceanParse, CoastParse,
                   OceanDenied, CoastDenied, CoastBudget, NativeOcean, NativeCoast, Tide, UnknownMethod };

void requireRecording(const FrameResult& frame) {
    require(frame.staged, "both pair identities were not staged before candidate draws");
    require(frame.unchangedDuringRecording, "pair identity published during recording");
}

void publicationContracts() {
    for (auto purpose : {island::IslandWaterSwitchPurpose::Selection, island::IslandWaterSwitchPurpose::TransportRecovery}) {
        PairHost h;
        const auto activeBytes=h.waterBudget->used();
        h.preparePending(purpose);
        h.externalDisabled[0]=true; h.externalDisabled[2]=false;
        h.externalFault[0]=h.externalFault[2]=true;
        h.externalAttempted[0]=11; h.externalAttempted[2]=12;
        h.lastForcing[0]=21; h.lastForcing[2]=22;
        h.fallbackWater[0]=41; h.fallbackWater[2]=42;
        h.fallbackObservation[0]=51; h.fallbackObservation[2]=52;
        h.fallbackFromBaseline[0]=h.fallbackFromBaseline[2]=true;
        for (unsigned i : {0u,2u}) {
            h.state.requestedMethodIds[i]="unrelated requested method";
            h.state.requestedConfigurationIds[i]="unrelated requested configuration";
        }
        Snapshot prepared(h);
        const int horizonIdentity=h.switchHorizon->identity;
        const auto held=h.frame({});
        requireRecording(held);
        require(held.selected==std::array{true,true} && held.attempted==std::array{true,true} &&
            held.surfaceCalls==1 && held.horizonCalls==1 && held.items==std::vector<int>{7,101,102,103},
            "complete candidate did not replace only the fallback draw suffix");
        prepared.requirePreserved(h);
        // A second frame owns fresh prepared values; no previous frame's bundle
        // may publish these later mutable labels as selected scientific identity.
        h.state.requestedMethodIds[0]="later request";
        h.state.requestedConfigurationIds[2]="later configuration";
        const auto submitted=h.frame({.submitted=true});
        requireRecording(submitted);
        require(submitted.selected==std::array{true,true} && submitted.surfaceCalls==1 && submitted.horizonCalls==1 &&
            submitted.items==std::vector<int>{7,101,102,103}, "submitted pair selection or draw suffix changed");
        for (unsigned n=0; n<2; ++n) {
            const unsigned i=n*2;
            require(h.bodies[i].get()==prepared.pending[n] && h.activeSwitchRenderers[i].get()==prepared.renderers[n] &&
                !h.pendingSwitch[i] && !h.switchRenderers[i] && !h.channels[i],
                "submitted pair did not promote both selected resource owners");
            const auto& chosen=h.bodies[i]->publication()->provenance;
            require(h.state.methodIds[i]==chosen.implementationId && h.state.configurationIds[i]==chosen.configurationId &&
                h.state.requestedMethodIds[i]==chosen.implementationId && h.state.requestedConfigurationIds[i]==chosen.configurationId,
                "submitted pair identity did not match selected publications");
            require(h.externalDisabled[i]==(purpose==island::IslandWaterSwitchPurpose::TransportRecovery) &&
                !h.externalFault[i] && h.externalAttempted[i]==0 && h.lastForcing[i]==0 &&
                h.policy(i)==std::array{false,true}, "submitted pair did not consume matching transport intent");
            require(chosen.acceptedSteps==0 && chosen.acceptedTimeSeconds==0, "pair activation changed scientific clocks");
        }
        require(h.horizon.identity==horizonIdentity && !h.switchHorizon && h.activeCoverage==prepared.coverage &&
            !h.pairSwitchPending && !h.switchPairReady && !h.switchPairProfile && h.offshoreHistory.empty() &&
            h.seamHistory.empty() && !h.fullOceanFallback && !h.pairedOcean && !h.pairedCoast && !h.pairedProfile &&
            h.probeOceanInstance==0 && h.probeCoastInstance==0 && !h.fallbackWater[0] && !h.fallbackObservation[0] &&
            !h.fallbackFromBaseline[0] && h.fallbackWater[2]==42 && h.fallbackObservation[2]==52 && h.fallbackFromBaseline[2],
            "submitted pair did not publish coverage/horizon and retire the intended history");
        const auto used=h.waterBudget->used();
        require(h.observation->live==2 && h.observation->advances==0 && h.observation->polls==prepared.polls &&
            used.hostBytes==activeBytes.hostBytes && used.deviceBytes==activeBytes.deviceBytes,
            "pair promotion leaked old owners or advanced producers");
        Snapshot active(h);
        const auto empty=h.frame({.submitted=true});
        require(empty.selected==std::array{false,false} && empty.surfaceCalls==0 && empty.horizonCalls==0,
                "completed pair was selected a second time");
        active.requirePreserved(h);
    }
    for (const FrameInputs inputs : {
        FrameInputs{.surface=false}, FrameInputs{.horizon=false},
        FrameInputs{.fallback=false}, FrameInputs{.active=false}}) {
        PairHost h; const auto activeBytes=h.waterBudget->used(); h.preparePending(); Snapshot prepared(h);
        const auto held=h.frame(inputs);
        requireRecording(held); prepared.requirePreserved(h);
        auto submit=inputs; submit.submitted=true;
        const auto settled=h.frame(submit);
        requireRecording(settled);
        require(settled.selected==std::array{false,false}, "refused pair was marked selected");
        if (!inputs.fallback || !inputs.active) {
            require(settled.attempted==std::array{false,false} && settled.surfaceCalls==0 && settled.horizonCalls==0 &&
                settled.items==std::vector<int>{7}, "unadmitted fallback did not defer candidate recording");
            prepared.requirePreserved(h);
        } else {
            require(settled.attempted==std::array{true,true} && settled.surfaceCalls==1 &&
                settled.horizonCalls==unsigned(inputs.surface) && settled.items==std::vector<int>{7,100},
                "candidate refusal did not roll back to the admitted fallback suffix");
            prepared.requireActivePreserved(h);
            for (unsigned i : {0u,2u}) {
                require(!h.pendingSwitch[i] && !h.switchRenderers[i] && h.policy(i)==std::array{false,true} &&
                    h.state.requestedMethodIds[i]==h.state.methodIds[i] &&
                    h.state.requestedConfigurationIds[i]==h.state.configurationIds[i],
                    "submitted pair refusal did not discard both candidates and restore requested identity");
            }
            const auto used=h.waterBudget->used();
            require(!h.switchHorizon && !h.switchPairProfile && !h.pendingPairCoverage && !h.switchPairReady &&
                !h.pairSwitchPending && h.observation->live==2 && used.hostBytes==activeBytes.hostBytes &&
                used.deviceBytes==activeBytes.deviceBytes, "pair refusal leaked private owners or preparation");
        }
    }
}

void tests() {
    publicationContracts();
    for (auto fault : {Fault::NoWorld, Fault::Coverage, Fault::OceanTerrain, Fault::CoastTerrain,
                      Fault::OceanParse, Fault::CoastParse, Fault::OceanDenied, Fault::CoastDenied,
                      Fault::CoastBudget, Fault::NativeOcean, Fault::NativeCoast, Fault::Tide, Fault::UnknownMethod}) {
        PairHost h; h.preparePending();
        unsigned index=2; std::string method="test.coast", configuration="replacement";
        std::shared_ptr<void> occupied;
        switch (fault) {
        case Fault::NoWorld: h.applied.reset(); break;
        case Fault::Coverage: h.applied->refuseCoverage=true; break;
        case Fault::OceanTerrain: h.aggregateBudget->refuseRegion=island::IslandWaterRegion::Ocean; break;
        case Fault::CoastTerrain: h.aggregateBudget->refuseRegion=island::IslandWaterRegion::Coast; break;
        case Fault::OceanParse: index=0; method="test.ocean"; configuration="parse-failure"; break;
        case Fault::CoastParse: configuration="parse-failure"; break;
        case Fault::OceanDenied: index=0; method="test.ocean"; configuration="denied"; break;
        case Fault::CoastDenied: configuration="denied"; break;
        case Fault::CoastBudget: {
            const auto limits=h.waterBudget->limits(), used=h.waterBudget->used();
            occupied=h.waterBudget->reserve({limits.hostBytes-used.hostBytes-32, limits.deviceBytes-used.deviceBytes-16});
            require(bool(occupied), "pair budget setup failed"); break;
        }
        case Fault::NativeOcean: h.aggregateBudget->nativeLossRegion=island::IslandWaterRegion::Ocean; break;
        case Fault::NativeCoast: h.aggregateBudget->nativeLossRegion=island::IslandWaterRegion::Coast; break;
        case Fault::Tide: h.environment.value.forcing.oceanTideOffsetMetres=1; break;
        case Fault::UnknownMethod: method="missing.method"; break;
        }
        Snapshot before(h); const auto created=h.observation->created;
        bool nativeLoss=false; std::string error;
        try { error=h.request(index,method,configuration); }
        catch (const NativeLoss&) { nativeLoss=true; }
        require(nativeLoss==(fault==Fault::NativeOcean || fault==Fault::NativeCoast),
                "native pair preparation loss was flattened");
        require(nativeLoss || !error.empty(), "paired refusal was accepted");
        before.requirePreserved(h);
        if (fault==Fault::CoastParse || fault==Fault::CoastDenied || fault==Fault::CoastBudget)
            require(h.observation->created==created+1, "coast refusal did not follow real ocean producer admission");
    }
    for (unsigned index : {0u,2u}) {
        for (auto purpose : {island::IslandWaterSwitchPurpose::Selection, island::IslandWaterSwitchPurpose::TransportRecovery}) {
            PairHost h; h.preparePending(); Snapshot before(h);
            const unsigned partner=index==0 ? 2 : 0;
            const auto partnerMethod=h.state.requestedMethodIds[partner], partnerConfiguration=h.state.requestedConfigurationIds[partner];
            const std::string method=index==0 ? "test.ocean" : "test.coast";
            check(h.request(index,method,"replacement",purpose)); before.requireActivePreserved(h);
            for (unsigned n=0; n<2; ++n) {
                const unsigned i=n*2;
                require(h.pendingSwitch[i] && h.pendingSwitch[i].get()!=before.pending[n] && !h.pendingSwitch[i]->publication(),
                        "success did not replace both private pending owners");
                require(!h.switchRenderers[i] && h.policy(i)==(purpose==island::IslandWaterSwitchPurpose::Selection ?
                    std::array{false,false} : std::array{true,true}), "success retained stale renderer or wrong pair purpose");
                check(h.pendingSwitch[i]->pollCandidate()); (void)h.pendingSwitch[i]->commitCandidate();
                const auto& p=h.pendingSwitch[i]->publication()->provenance;
                require(p.implementationId==h.state.requestedMethodIds[i] && p.configurationId==h.state.requestedConfigurationIds[i],
                        "one-member edit lost partner requested identity");
            }
            require(h.state.requestedMethodIds[partner]==partnerMethod && h.state.requestedConfigurationIds[partner]==partnerConfiguration &&
                h.state.requestedMethodIds[index]==method && h.state.requestedConfigurationIds[index]=="replacement",
                "one-member edit changed unrelated requested identity");
            require(h.pairSwitchPending && h.pendingPairCoverage && !h.switchHorizon && !h.switchPairProfile &&
                h.switchPairProbeStage==0 && !h.switchPairCoastPublication && !h.switchPairReady &&
                !h.pendingPairCommitted && !h.pendingPairTideStarted, "success retained stale pair preparation");
        }
    }
    {
        PairHost h; Snapshot before(h);
        h.environment.value.forcing.oceanTideOffsetMetres=1;
        check(h.requestPair("gallery.clearwater","tide","test.coast","coast",41,42));
        before.requireActivePreserved(h);
        require(h.pendingSwitch[0]->body().domain.generation==41 && h.pendingSwitch[2]->body().domain.generation==42,
                "explicit paired domain generations were lost");
    }
    std::cout << "Paired admission/publication: refusal, frame-local identity, fallback selection and submitted promotion passed\n";
}
int main() {
    try { tests(); }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

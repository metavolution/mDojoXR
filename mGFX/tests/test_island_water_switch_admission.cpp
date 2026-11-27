// Execute the application's actual lake transaction branches with real sessions.
// Terrain creation and native renderer/submission effects are controlled boundaries.
#include "water/WaterBodySession.h"
#include "island01/IslandWaterSwitchTransport.h"
#include "island01/IslandWaterSwitchIdentity.h"
#include <nlohmann/json.hpp>
#include <array>
#include <iostream>
#include <stdexcept>

namespace water = epi_sculpt::water;
namespace island = epi::island01;

struct NativeLoss : std::runtime_error { using std::runtime_error::runtime_error; };
void rethrowNativeLoss(const std::exception& error) {
    if (dynamic_cast<const NativeLoss*>(&error)) throw NativeLoss(error.what());
}
void require(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void check(const std::string& error) { if (!error.empty()) throw std::runtime_error(error); }
struct Preparation {
    bool refuse = false, nativeLoss = false;
    std::optional<std::uint32_t> effectiveSamples;
};
namespace epi::island01 {
struct IslandWorldPublication {};
enum class IslandWaterRegion { Lake };
struct IslandWaterBodyRequest { std::uint32_t samplesX = 0, samplesZ = 0; };
IslandWaterBodyRequest defaultIslandWaterRequest(const IslandWorldPublication&, IslandWaterRegion,
    std::string_view method, const water::WaterMethodRegistry& registry) {
    const auto* descriptor = registry.find(method);
    if (!descriptor || !descriptor->islandDomain) throw std::runtime_error("unknown lake method");
    return {descriptor->islandDomain->samplesX, descriptor->islandDomain->samplesZ};
}
water::WaterBodyDefinition makeIslandWaterBody(const IslandWorldPublication&,
    const IslandWaterBodyRequest& request, const std::shared_ptr<Preparation>& preparation) {
    if (preparation->nativeLoss) throw NativeLoss("native device lost");
    if (preparation->refuse) throw std::runtime_error("terrain preparation refused");
    water::WaterBodyDefinition body;
    body.bodyId = "lake"; body.region = water::RegionKind::Lake;
    body.domain.widthMetres = body.domain.lengthMetres = 2;
    body.domain.samplesX = preparation->effectiveSamples.value_or(request.samplesX);
    body.domain.samplesZ = preparation->effectiveSamples.value_or(request.samplesZ);
    body.domain.generation = 1;
    return body;
}
} // namespace epi::island01

enum class PreparationFailure { None, Ordinary, Native, Unknown };
struct UnknownPreparationFailure {};
void failPreparation(PreparationFailure failure, const char* message) {
    switch (failure) {
    case PreparationFailure::None: return;
    case PreparationFailure::Ordinary: throw std::runtime_error(message);
    case PreparationFailure::Native: throw NativeLoss(message);
    case PreparationFailure::Unknown: throw UnknownPreparationFailure{};
    }
}

// Only the native renderer boundary is controlled. Observe the real pending
// session so a commit-before-preparation regression cannot hide behind a stub.
struct RendererPreparation {
    water::WaterBodySession* candidate = nullptr;
    PreparationFailure construction = PreparationFailure::None;
    PreparationFailure configuration = PreparationFailure::None;
    unsigned constructionAttempts = 0, configurationAttempts = 0, live = 0, destroyed = 0;
    bool beforeCommit = true;
    void observe() { beforeCommit &= candidate && !candidate->publication(); }
};
namespace epi_sculpt::water {
struct WaterSurfaceRenderer {
    inline static RendererPreparation* preparing = nullptr;
    RendererPreparation* observation = nullptr;
    WaterSurfaceRenderer() {
        if (!preparing) return;
        ++preparing->constructionAttempts;
        preparing->observe();
        failPreparation(preparing->construction, "renderer construction refused");
        observation = preparing;
        ++observation->live;
    }
    ~WaterSurfaceRenderer() {
        if (observation) { --observation->live; ++observation->destroyed; }
    }
    void setParticleRepresentation(int) {
        if (!observation) return;
        ++observation->configurationAttempts;
        observation->observe();
        failPreparation(observation->configuration, "renderer configuration refused");
    }
};
} // namespace epi_sculpt::water
struct RendererPreparationScope {
    explicit RendererPreparationScope(RendererPreparation& observation) {
        require(!water::WaterSurfaceRenderer::preparing, "nested renderer preparation probe");
        water::WaterSurfaceRenderer::preparing = &observation;
    }
    ~RendererPreparationScope() { water::WaterSurfaceRenderer::preparing = nullptr; }
    RendererPreparationScope(const RendererPreparationScope&) = delete;
    RendererPreparationScope& operator=(const RendererPreparationScope&) = delete;
};
namespace vk { bool frameOutcomeSubmitted(bool submitted) { return submitted; } }

struct ProducerObservation {
    unsigned advanceCalls = 0, pollCalls = 0;
    bool throwOnPoll = false, malformedPublication = false;
};
class Producer final : public water::WaterProducer {
public:
    Producer(water::WaterProducerInit init, std::shared_ptr<ProducerObservation> observation)
        : init_(std::move(init)), observation_(std::move(observation)) {}
    void advance(double) override {
        ++observation_->advanceCalls;
        throw std::runtime_error("admission must not advance science");
    }
    std::optional<water::WaterAcceptedClock> acceptedClock() const noexcept override { return water::WaterAcceptedClock{}; }
    void requestPublication() override {}
    std::optional<water::WaterPublication> pollPublication() override {
        ++observation_->pollCalls;
        if (observation_->throwOnPoll) throw std::runtime_error("candidate publication poll refused");
        water::WaterPublication p; p.domain = init_.body.domain;
        auto& v = p.provenance;
        v.bodyId = init_.body.bodyId; v.implementationId = init_.implementationId;
        v.configurationId = init_.configuration.id; v.instanceId = init_.instanceId;
        v.resetEpoch = init_.resetEpoch; v.domainGeneration = init_.body.domain.generation;
        v.deviceGeneration = init_.deviceGeneration; v.transportGeneration = init_.transportGeneration;
        p.fields.push_back({water::FieldRole::SurfaceDisplacement, water::FieldSchema::RippleHeightF32V1,
            p.domain.samplesX, p.domain.samplesZ,
            std::make_shared<std::vector<std::uint8_t>>(std::size_t(p.domain.samplesX) * p.domain.samplesZ * 4, 0)});
        if (observation_->malformedPublication) v.bodyId = "wrong-body";
        return p;
    }
private:
    water::WaterProducerInit init_;
    std::shared_ptr<ProducerObservation> observation_;
};

constexpr int GLFW_KEY_BACKSPACE = 259;
struct Host {
    struct State {
        std::array<std::string,4> methodIds, configurationIds, requestedMethodIds, requestedConfigurationIds;
        std::uint32_t lakeSamples = 129, requestedLakeSamples = 129;
        std::uint64_t runtimePendingLakeSwitchIdentity = 0;
        std::optional<std::size_t> runtimePendingEvent;
        std::vector<nlohmann::json> runtimeEvents;
        bool runtimeFailed = false;
    } state;
    std::optional<island::IslandWorldPublication> applied{std::in_place};
    bool pending = false, comparing = false, comparisonRequested = false, presetPending = false;
    struct Worlds { struct Status { bool pending = false; }; Status value; Status status() const { return value; } } worlds;
    water::WaterMethodRegistry registry;
    std::shared_ptr<ProducerObservation> producerObservation = std::make_shared<ProducerObservation>();
    std::shared_ptr<water::WaterResourceBudget> waterBudget = std::make_shared<water::WaterResourceBudget>();
    std::shared_ptr<Preparation> aggregateBudget = std::make_shared<Preparation>();
    std::array<std::unique_ptr<water::WaterBodySession>,4> bodies, pendingSwitch;
    std::array<std::uint64_t,4> pendingSwitchIdentity{};
    std::array<std::unique_ptr<water::WaterSurfaceRenderer>,4> switchRenderers, activeSwitchRenderers;
    std::array<island::IslandWaterSwitchTransport,4> switchTransport;
    std::array<bool,4> switchPrepared{}, restoreWaterRequest{}, externalFault{}, externalDisabled{},
        fallbackFromBaseline{}, switchDrawSelected{}, switchDrawAttempted{};
    std::array<std::shared_ptr<int>,4> channels;
    std::array<std::uint64_t,4> externalAttempted{};
    struct Forcing {};
    std::array<Forcing,4> lastForcing;
    std::array<std::string,4> transportStatus, switchDrawError;
    std::uint64_t deviceEpoch = 1;
    unsigned selectedBody = 1;
    int particleMode = 0;
    bool pairSwitchPending = false;
    std::string message;

    bool runtimePendingIs(const char* action) const {
        return state.runtimePendingEvent && state.runtimeEvents.at(*state.runtimePendingEvent).at("action")==action;
    }
    void runtimeRejectPending(const std::string& diagnostic) {
        if (!state.runtimePendingEvent) return;
        auto& event=state.runtimeEvents.at(*state.runtimePendingEvent);
        event["status"]="refused";event["diagnostic"]=diagnostic;
        state.runtimeFailed=true;state.runtimePendingEvent.reset();state.runtimePendingLakeSwitchIdentity=0;
    }

    Host() {
        for (const char* name : {"test.adjustable", "test.other", "test.fixed"}) {
            water::WaterMethodDescriptor method; method.id = name;
            method.capabilities.regions = {water::RegionKind::Lake};
            method.capabilities.boundaries = {water::BoundaryKind::Closed};
            method.capabilities.outputs = {water::FieldRole::SurfaceDisplacement};
            method.islandDomain.emplace(); method.islandDomain->lake = true;
            method.islandDomain->lakeGridAdjustable = method.id != "test.fixed";
            method.islandDomain->samplesX = method.islandDomain->samplesZ = method.id == "test.fixed" ? 17 : 129;
            method.validate = [](const auto& init) {
                return init.configuration.id == "denied" ? std::string("producer admission refused") : std::string{};
            };
            method.estimate = [](const auto&) { return water::WaterResourceEstimate{32,16}; };
            method.factory = [observation = producerObservation](const auto& init) {
                return std::make_shared<Producer>(init, observation);
            };
            require(registry.add(std::move(method)), "fixture registry admission failed");
        }
        check(request("test.adjustable", "active", 129)); poll();
        switchDrawSelected[1] = true; submit(true); switchDrawSelected[1] = false;
        require(bodies[1] && !pendingSwitch[1], "fixture initial publication failed");
    }
    water::WaterConfiguration configurationFromId(const std::string& id) {
        if (id == "parse-failure") throw std::runtime_error("configuration preparation refused");
        return {id};
    }
    template<class... Args> std::string prepareCoastalPair(Args&&...) {
        throw std::runtime_error("paired transaction outside lake fixture");
    }
    template<class... Args> water::WaterBodyDefinition makeLaboratoryBody(Args&&...) {
        throw std::runtime_error("laboratory outside lake fixture");
    }
    bool pressed(int key) const { return key == GLFW_KEY_BACKSPACE; }
    std::string request(const std::string& method, const std::string& configuration,
        std::optional<std::uint32_t> lakeSamples = std::nullopt,
        island::IslandWaterSwitchPurpose purpose = island::IslandWaterSwitchPurpose::Selection,
        bool resetRequest = false);
    void poll();
    void submit(bool outcome);
    std::array<bool,2> pendingPolicy() const {
        auto a = switchTransport[1], b = switchTransport[1];
        bool first = false, second = true;
        a.publish(first); b.publish(second);
        return {first, second};
    }
};
#include "island_water_switch_branches.inc"

struct Snapshot {
    water::WaterBodySession* active;
    water::WaterBodySession* candidate;
    water::WaterSurfaceRenderer* renderer;
    water::WaterSurfaceRenderer* activeRenderer;
    std::shared_ptr<int> channel;
    Host::State state;
    bool prepared, disabled;
    std::array<bool,2> policy;
    water::WaterResourceEstimate bytes;
    explicit Snapshot(const Host& host) : active(host.bodies[1].get()), candidate(host.pendingSwitch[1].get()),
        renderer(host.switchRenderers[1].get()), activeRenderer(host.activeSwitchRenderers[1].get()),
        channel(host.channels[1]), state(host.state), prepared(host.switchPrepared[1]),
        disabled(host.externalDisabled[1]), policy(host.pendingPolicy()), bytes(host.waterBudget->used()) {}
    void requirePreserved(const Host& host) const {
        require(host.bodies[1].get() == active && host.pendingSwitch[1].get() == candidate &&
            host.switchRenderers[1].get() == renderer && host.activeSwitchRenderers[1].get() == activeRenderer &&
            host.channels[1] == channel && host.switchPrepared[1] == prepared,
            "refusal lost pending owner or renderer preparation");
        require(host.state.methodIds == state.methodIds && host.state.configurationIds == state.configurationIds &&
            host.state.requestedMethodIds == state.requestedMethodIds &&
            host.state.requestedConfigurationIds == state.requestedConfigurationIds &&
            host.state.lakeSamples == state.lakeSamples && host.state.requestedLakeSamples == state.requestedLakeSamples,
            "refusal changed admitted/requested metadata");
        const auto usage = host.waterBudget->used();
        require(usage.hostBytes == bytes.hostBytes && usage.deviceBytes == bytes.deviceBytes,
            "refusal leaked or released retained reservations");
        require(host.externalDisabled[1] == disabled && host.pendingPolicy() == policy,
            "refusal changed active or pending transport intent");
        const auto clock = host.bodies[1]->currentAcceptedProvenance();
        require(clock && clock->acceptedSteps == 0 && clock->acceptedTimeSeconds == 0,
            "request spent accepted mathematical time");
        require(host.producerObservation->advanceCalls == 0, "request attempted a mathematical step");
    }
    void requireActivePreserved(const Host& host) const {
        require(host.bodies[1].get() == active && host.activeSwitchRenderers[1].get() == activeRenderer &&
            host.channels[1] == channel, "preparation replaced active owners");
        require(host.state.methodIds == state.methodIds && host.state.configurationIds == state.configurationIds &&
            host.state.lakeSamples == state.lakeSamples && host.externalDisabled[1] == disabled,
            "preparation published active metadata or transport policy");
        const auto clock = host.bodies[1]->currentAcceptedProvenance();
        require(clock && clock->acceptedSteps == 0 && clock->acceptedTimeSeconds == 0 &&
            host.producerObservation->advanceCalls == 0, "preparation attempted mathematical advancement");
    }
};

void identityContracts() {
    std::string method="selected method with owned storage";
    std::string configuration="selected configuration with owned storage";
    const auto selectedMethod=method, selectedConfiguration=configuration;
    island::IslandWaterSwitchIdentity identity(method,configuration);
    method="later method edit";configuration="later configuration edit";
    std::string activeMethod="old active method", activeConfiguration="old active configuration";
    std::string requestedMethod="old requested method", requestedConfiguration="old requested configuration";
    static_assert(noexcept(identity.publish(activeMethod,activeConfiguration,requestedMethod,requestedConfiguration)));
    require(activeMethod=="old active method" && requestedMethod=="old requested method",
        "identity preparation published destination state");
    identity.publish(activeMethod,activeConfiguration,requestedMethod,requestedConfiguration);
    require(activeMethod==selectedMethod && requestedMethod==selectedMethod &&
        activeConfiguration==selectedConfiguration && requestedConfiguration==selectedConfiguration,
        "identity publication borrowed mutable source strings or omitted destinations");
    activeMethod="subsequent active edit";requestedConfiguration="subsequent requested edit";
    identity.publish(activeMethod,activeConfiguration,requestedMethod,requestedConfiguration);
    require(activeMethod=="subsequent active edit" && activeConfiguration==selectedConfiguration &&
        requestedMethod==selectedMethod && requestedConfiguration=="subsequent requested edit",
        "repeated identity publication changed current destinations");
    {
        island::IslandWaterSwitchIdentity discarded("unselected method","unselected configuration");
        (void)discarded;
    }
    require(activeMethod=="subsequent active edit" && requestedConfiguration=="subsequent requested edit",
        "discarded identity published destination state");
}

void preparationContracts() {
    for (bool configure : {false, true}) {
        for (auto failure : {PreparationFailure::Ordinary, PreparationFailure::Native, PreparationFailure::Unknown}) {
            // The probe outlives all renderer owners, including exceptional exits.
            RendererPreparation observation;
            Host h;
            h.channels[1] = std::make_shared<int>(7);
            Snapshot active(h);
            check(h.request("test.other", "preparation-failure", 257,
                            island::IslandWaterSwitchPurpose::TransportRecovery));
            auto* candidate = h.pendingSwitch[1].get();
            observation.candidate = candidate;
            (configure ? observation.configuration : observation.construction) = failure;
            bool nativeLoss = false, unknownFailure = false, ordinaryEscaped = false;
            {
                RendererPreparationScope scope(observation);
                try { h.poll(); }
                catch (const NativeLoss&) { nativeLoss = true; }
                catch (const UnknownPreparationFailure&) { unknownFailure = true; }
                catch (const std::exception&) { ordinaryEscaped = true; }
            }
            require(!ordinaryEscaped, "ordinary preparation failure escaped host containment");
            require(observation.beforeCommit, "renderer preparation followed private commit");
            require(nativeLoss == (failure == PreparationFailure::Native), "native preparation loss was flattened");
            require(unknownFailure == (failure == PreparationFailure::Unknown), "unknown preparation failure was flattened");
            require(observation.constructionAttempts == 1 && observation.configurationAttempts == unsigned(configure),
                    "preparation failure injection missed its boundary");
            require(observation.live == 0 && observation.destroyed == unsigned(configure),
                    "failed local renderer leaked or was destroyed twice");
            active.requireActivePreserved(h);
            if (failure == PreparationFailure::Ordinary) {
                active.requirePreserved(h);
                require(h.message == (configure ? "renderer configuration refused" : "renderer construction refused"),
                        "ordinary preparation failure lost its diagnostic");
            } else {
                require(h.pendingSwitch[1].get() == candidate && !candidate->publication() &&
                    !h.switchPrepared[1] && !h.switchRenderers[1] &&
                    h.state.requestedConfigurationIds[1] == "preparation-failure" &&
                    h.pendingPolicy() == std::array{true, true},
                    "propagated preparation failure took ordinary rollback");
            }
        }
    }
    for (bool malformed : {false, true}) {
        RendererPreparation observation;
        Host h;
        Snapshot active(h);
        check(h.request("test.other", "poll-failure", 257));
        observation.candidate = h.pendingSwitch[1].get();
        h.producerObservation->throwOnPoll = !malformed;
        h.producerObservation->malformedPublication = malformed;
        const auto polls = h.producerObservation->pollCalls;
        {
            RendererPreparationScope scope(observation);
            h.poll(); // Real session converts producer exceptions/invalid fields to refusal.
        }
        require(h.producerObservation->pollCalls == polls + 1 && observation.constructionAttempts == 0,
                "poll refusal constructed a renderer or did not exercise the producer");
        active.requirePreserved(h);
        if (!malformed) require(h.message == "candidate publication poll refused", "poll diagnostic was lost");
    }
    RendererPreparation observation;
    {
        Host h;
        h.channels[1] = std::make_shared<int>(9);
        Snapshot active(h);
        check(h.request("test.other", "prepared-success", 257,
                        island::IslandWaterSwitchPurpose::TransportRecovery));
        auto* candidate = h.pendingSwitch[1].get();
        observation.candidate = candidate;
        {
            RendererPreparationScope scope(observation);
            h.poll();
            const auto polls = h.producerObservation->pollCalls;
            h.poll();
            require(h.producerObservation->pollCalls == polls, "prepared candidate was polled twice");
        }
        require(observation.beforeCommit, "renderer preparation followed private commit");
        require(observation.constructionAttempts == 1 && observation.configurationAttempts == 1 &&
            observation.live == 1 && h.switchPrepared[1] && candidate->publication(),
            "successful preparation was repeated or did not commit its private session");
        active.requireActivePreserved(h);
        Snapshot prepared(h);
        h.switchDrawSelected[1] = true;
        h.submit(false); prepared.requirePreserved(h);
        h.submit(true);
        require(h.bodies[1].get() == candidate && !h.pendingSwitch[1] && h.activeSwitchRenderers[1] &&
            h.state.methodIds[1] == "test.other" && h.state.requestedMethodIds[1] == "test.other" &&
            h.state.configurationIds[1] == "prepared-success" &&
            h.state.requestedConfigurationIds[1] == "prepared-success" && h.state.lakeSamples == 257 &&
            h.externalDisabled[1] && !h.channels[1] && observation.live == 1 && observation.destroyed == 0 &&
            h.producerObservation->advanceCalls == 0,
            "submitted preparation did not publish matching owners, identity and transport");
    }
    require(observation.live == 0 && observation.destroyed == 1, "published renderer lifetime did not settle once");
}

void tests() {
    identityContracts();
    preparationContracts();
    for (int fault = 0; fault < 5; ++fault) {
        Host h;
        check(h.request("test.other", "pending", 257, island::IslandWaterSwitchPurpose::TransportRecovery));
        h.poll();
        require(h.switchPrepared[1] && h.pendingPolicy() == std::array{true,true}, "pending fixture not prepared");
        Snapshot before(h);
        if (fault == 0) h.aggregateBudget->refuse = true;
        if (fault == 1) h.aggregateBudget->nativeLoss = true;
        const auto config = fault == 2 ? "parse-failure" : fault == 3 ? "denied" : "replacement";
        bool nativeLost = false;
        std::shared_ptr<void> occupied;
        if (fault == 4) {
            const auto used = h.waterBudget->used();
            const auto limits = h.waterBudget->limits();
            occupied = h.waterBudget->reserve({limits.hostBytes - used.hostBytes, limits.deviceBytes - used.deviceBytes});
            require(bool(occupied), "budget fault setup failed");
            before = Snapshot(h);
        }
        try { require(!h.request("test.adjustable", config, 513).empty(), "fault was not refused"); }
        catch (const NativeLoss&) { nativeLost = true; }
        require(nativeLost == (fault == 1), "native loss classification changed");
        before.requirePreserved(h);
    }
    for (bool refuse : {false,true}) {
        Host h;
        check(h.request("test.other", "pending", 257, island::IslandWaterSwitchPurpose::TransportRecovery));
        h.poll(); Snapshot before(h); h.aggregateBudget->refuse = refuse;
        const auto message = h.request("unused", "unused", std::nullopt,
            island::IslandWaterSwitchPurpose::Selection, true);
        if (refuse) { require(message == "terrain preparation refused", "reset refusal not reported"); before.requirePreserved(h); }
        else {
            require(message == "Preparing water reset" && h.pendingSwitch[1].get() != before.candidate &&
                h.state.requestedMethodIds[1] == "test.adjustable" && h.state.requestedConfigurationIds[1] == "active" &&
                h.state.requestedLakeSamples == 129 && h.pendingSwitch[1]->body().domain.samplesX == 129,
                "Backspace reset used pending grid/identity instead of active grid/identity");
            require(h.bodies[1].get() == before.active && h.state.lakeSamples == 129 &&
                !h.switchPrepared[1] && !h.switchRenderers[1], "reset published active state or retained stale preparation");
        }
    }
    {
        Host h; auto* active = h.bodies[1].get();
        h.aggregateBudget->effectiveSamples = 65;
        check(h.request("test.other", "normalized", 257, island::IslandWaterSwitchPurpose::TransportRecovery));
        require(h.state.requestedLakeSamples == 65 && h.state.lakeSamples == 129 && h.bodies[1].get() == active,
            "requested grid did not come from admitted domain");
        h.poll(); Snapshot prepared(h); h.switchDrawSelected[1] = true;
        h.submit(false); prepared.requirePreserved(h);
        auto* candidate = h.pendingSwitch[1].get();
        h.submit(true);
        require(h.bodies[1].get() == candidate && !h.pendingSwitch[1] && h.state.lakeSamples == 65 &&
            h.state.methodIds[1] == "test.other" && h.state.configurationIds[1] == "normalized" && h.externalDisabled[1],
            "submitted draw did not publish matching identity/grid/transport");
    }
    {
        Host h; auto* active = h.bodies[1].get();
        check(h.request("test.other", "rejected-draw", 257, island::IslandWaterSwitchPurpose::TransportRecovery));
        h.poll(); h.switchDrawAttempted[1] = true; h.submit(true);
        require(h.bodies[1].get() == active && !h.pendingSwitch[1] && !h.switchRenderers[1] && !h.switchPrepared[1] &&
            h.state.requestedMethodIds[1] == h.state.methodIds[1] && h.state.requestedLakeSamples == 129 &&
            !h.externalDisabled[1] && h.pendingPolicy() == std::array{false,true},
            "draw refusal did not retain active lake and retire candidate intent");
    }
    {
        Host h; h.state.requestedLakeSamples = 257;
        check(h.request("test.fixed", "fixed", 513));
        require(h.pendingSwitch[1]->body().domain.samplesX == 17 && h.state.requestedLakeSamples == 257,
            "fixed-grid admission changed native layout or adjustable preference");
        h.poll(); h.switchDrawSelected[1] = true; h.submit(true);
        check(h.request("test.adjustable", "remembered"));
        require(h.pendingSwitch[1]->body().domain.samplesX == 257 && h.state.requestedLakeSamples == 257,
            "adjustable preference was lost across fixed-grid presentation");
    }
    {
        Host h;
        check(h.request("test.other","selected-publication",257));h.poll();
        auto* candidate=h.pendingSwitch[1].get();
        // Publication must use the selected immutable source, not later labels.
        h.state.requestedMethodIds[1]="unrelated mutable method";
        h.state.requestedConfigurationIds[1]="unrelated mutable configuration";
        Snapshot before(h);h.switchDrawSelected[1]=true;
        h.submit(false);before.requirePreserved(h);
        h.submit(true);
        require(h.bodies[1].get()==candidate && h.state.methodIds[1]=="test.other" &&
            h.state.requestedMethodIds[1]=="test.other" &&
            h.state.configurationIds[1]=="selected-publication" &&
            h.state.requestedConfigurationIds[1]=="selected-publication",
            "submitted identity did not come from the selected publication");
    }
    {
        Host h;Snapshot before(h);
        h.submit(false);before.requirePreserved(h);
        h.submit(true);before.requirePreserved(h);
    }
    for (bool matching : {false,true}) {
        Host h;
        check(h.request("test.other","runtime-selected",257));h.poll();
        const auto identity=h.pendingSwitchIdentity[1];
        require(identity!=0,"runtime lake candidate has no unique identity");
        const auto chosen=h.pendingSwitch[1]->publication()->provenance;
        h.state.runtimeEvents.push_back({{"action","next-lake-method"},{"status","admitted"}});
        h.state.runtimePendingEvent=0;
        h.state.runtimePendingLakeSwitchIdentity=matching?identity:identity+1;
        h.switchDrawSelected[1]=true;
        h.submit(false);
        require(h.state.runtimePendingEvent && !h.state.runtimeFailed,
                "unsubmitted candidate resolved runtime event");
        h.submit(true);
        const auto& event=h.state.runtimeEvents.at(0);
        require(!h.state.runtimePendingEvent && h.state.runtimePendingLakeSwitchIdentity==0 &&
                h.pendingSwitchIdentity[1]==0,"submitted runtime switch did not settle its identity");
        if (matching) {
            require(!h.state.runtimeFailed && event.at("status")=="admitted" &&
                    event.at("completion")=="matching lake candidate submitted; presentation not implied" &&
                    event.at("waterInstanceId")==chosen.instanceId &&
                    event.at("waterResetEpoch")==chosen.resetEpoch &&
                    event.at("waterPublicationGeneration")==chosen.publicationGeneration,
                    "matching runtime switch did not report submitted provenance");
        } else {
            require(h.state.runtimeFailed && event.at("status")=="refused" &&
                    event.at("diagnostic")=="submitted lake candidate does not match the runtime switch identity",
                    "mismatched runtime switch was not refused");
        }
    }
    {
        Host h;check(h.request("test.other","runtime-old",257));
        h.state.runtimeEvents.push_back({{"action","next-lake-method"},{"status","admitted"}});
        h.state.runtimePendingEvent=0;h.state.runtimePendingLakeSwitchIdentity=h.pendingSwitchIdentity[1];
        check(h.request("test.adjustable","newer",129));
        require(h.state.runtimeFailed && !h.state.runtimePendingEvent &&
                h.state.runtimeEvents[0].at("status")=="refused" && h.pendingSwitchIdentity[1]!=0,
                "superseded runtime lake switch was not refused");
    }
    std::cout << "Lake switch admission: preparation failure/ordering, identity, reset and publication contracts passed\n";
}

int main() {
    try { tests(); }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

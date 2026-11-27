#include "../../3dEpiSculpTMorph/ExperimentCaptureProvenance.h"
#include "../../3dEpiSculpTMorph/ExperimentSprinklerProducer.h"

#include <cassert>
#include <limits>

using namespace epi_sculpt;

int main() {
    ExperimentSprinklerProducer::Config config{};
    const std::uint64_t identity = ExperimentSprinklerProducer::configurationIdentity(config);
    assert(identity != 0U);
    assert(identity == ExperimentSprinklerProducer::configurationIdentity(config));
    ++config.emissionRatePerSecond;
    assert(identity != ExperimentSprinklerProducer::configurationIdentity(config));

    ExperimentCaptureProvenance provenance{};
    provenance.experimentId = "sprinkler-rainbow";
    provenance.generation = 7U;
    provenance.resetEpoch = 3U;
    provenance.sourceStateIdentity = 11U;
    provenance.simulationTime = 0.25f;
    provenance.palette = ExperimentScientificPalette{};
    provenance.resourceCount = 1U;
    assert(provenance.valid());

    const ExperimentSprinklerReplayIdentity replay{
        ExperimentSprinklerReplayIdentity::kVersion, identity, 19U, 42U};
    const auto attached = attachSprinklerReplayIdentity(provenance, replay);
    assert(attached.valid());
    assert(attached.hasSprinklerReplayIdentity);
    assert(attached.sprinklerReplay.configurationIdentity == identity);
    assert(attached.sprinklerReplay.acceptedSimulationStep == 42U);
    assert(attached.sprinklerReplay.nextSimulationStep() == 43U);

    ExperimentSprinklerProducer producer{};
    const auto scenario = ExperimentSprinklerProducer::makeScenario(
        producer.configuration(), 42U);
    assert(scenario.has_value());
    assert(scenario->valid());
    assert(scenario->nextSimulationStep() == 43U);

    auto invalidScenarioConfig = producer.configuration();
    invalidScenarioConfig.particleCapacity = 0U;
    assert(!ExperimentSprinklerProducer::makeScenario(
        invalidScenarioConfig, 42U));

    const auto producerReplay = ExperimentSprinklerReplayIdentity{
        ExperimentSprinklerReplayIdentity::kVersion,
        ExperimentSprinklerProducer::configurationIdentity(producer.configuration()),
        sprinklerCanopyLayoutIdentity(producer.woodlandLayout()), 42U};
    assert(producer.matchesReplayIdentity(producerReplay));
    assert(producer.replayNextSimulationStep(producerReplay) == 43U);

    auto differentLayout = producerReplay;
    ++differentLayout.canopyLayoutIdentity;
    assert(!producer.matchesReplayIdentity(differentLayout));
    assert(!producer.replayNextSimulationStep(differentLayout));

    auto terminalStep = producerReplay;
    terminalStep.acceptedSimulationStep = std::numeric_limits<std::uint64_t>::max();
    assert(producer.matchesReplayIdentity(terminalStep));
    assert(!producer.replayNextSimulationStep(terminalStep));

    auto malformed = replay;
    malformed.configurationIdentity = 0U;
    assert(!attachSprinklerReplayIdentity(provenance, malformed).valid());
    provenance.experimentId = "lenia";
    assert(!attachSprinklerReplayIdentity(provenance, replay).valid());
    return 0;
}

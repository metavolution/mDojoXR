#include "ExperimentSprinklerScenarioSerializer.h"

#include <cassert>
#include <filesystem>

using namespace epi_sculpt;

int main() {
    auto scenario = ExperimentSprinklerProducer::makeScenario({}, 37U);
    assert(scenario);
    const std::string saved = ExperimentSprinklerScenarioSerializer::serialize(*scenario);
    const auto restored = ExperimentSprinklerScenarioSerializer::deserialize(saved);
    assert(restored && restored->acceptedSimulationStep == 37U);
    assert(restored->nextSimulationStep() && *restored->nextSimulationStep() == 38U);
    assert(ExperimentSprinklerProducer::configurationIdentity(restored->configuration)
        == ExperimentSprinklerProducer::configurationIdentity(scenario->configuration));
    const auto path = std::filesystem::temp_directory_path() / "epi-sprinkler-scenario-test.episcenario";
    assert(ExperimentSprinklerScenarioSerializer::saveToFile(path.string(), *scenario));
    assert(!std::filesystem::exists(path.string() + ".tmp"));
    const auto loaded = ExperimentSprinklerScenarioSerializer::loadFromFile(path.string());
    std::filesystem::remove(path);
    assert(loaded && loaded->acceptedSimulationStep == scenario->acceptedSimulationStep);
    assert(!ExperimentSprinklerScenarioSerializer::deserialize("epi-sprinkler-scenario 9\n"));
    assert(!ExperimentSprinklerScenarioSerializer::deserialize("epi-sprinkler-scenario 1 nan"));
    return 0;
}

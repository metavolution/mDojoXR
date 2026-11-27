#include "../../3dEpiSculpTMorph/ExperimentSprinklerDiagnostics.h"

#include <cassert>
#include <cmath>

using namespace epi_sculpt;

int main() {
    const auto trees = makeSprinklerWoodlandLayout({42U, 3.0f, 7.0f, 5.0f});
    const auto replay = makeSprinklerWoodlandLayout({42U, 3.0f, 7.0f, 5.0f});
    const auto different = makeSprinklerWoodlandLayout({43U, 3.0f, 7.0f, 5.0f});
    assert(sprinklerCanopyLayoutIdentity(trees) == sprinklerCanopyLayoutIdentity(replay));
    assert(sprinklerCanopyLayoutIdentity(trees) != sprinklerCanopyLayoutIdentity(different));

    ExperimentGenerationMetrics metrics{};
    metrics.generation = 7U;
    metrics.simulationStep = 19U;
    metrics.requestedEmissionCount = 20U;
    metrics.admittedEmissionCount = 10U;
    metrics.activeWaterMassKilograms = 0.02f;
    metrics.mistWaterMassKilograms = 0.01f;
    metrics.groundWaterMassKilograms = 0.03f;
    metrics.canopyStoredWaterMassKilograms = 0.01f;
    metrics.groundRunoffLossKilograms = 0.04f;
    metrics.mistStatisticsAvailable = true;
    metrics.wetnessStatisticsAvailable = true;

    ImpactSprinklerConfig sprinkler{};
    const auto diagnostic = measureSprinklerDiagnostics(
        sprinkler, 1.0f / 120.0f, metrics, 3U, trees, 0.5f);
    assert(diagnostic.valid());
    assert(diagnostic.completeAccountingAvailable);
    assert(diagnostic.emittedWaterMassKilograms > 0.0f);
    assert(diagnostic.cumulativeEmittedWaterMassKilograms > 0.5f);
    assert(std::isfinite(diagnostic.accountingResidualKilograms));
    assert(diagnostic.admittedEmissionCount == 10U);

    metrics.mistStatisticsAvailable = false;
    const auto externalMist = measureSprinklerDiagnostics(
        sprinkler, 1.0f / 120.0f, metrics, 3U, trees, 0.5f);
    assert(externalMist.valid());
    assert(!externalMist.completeAccountingAvailable);

    metrics.generation = 0U;
    assert(!measureSprinklerDiagnostics(sprinkler, 1.0f / 120.0f, metrics, 0U, trees, 0.0f).valid());
    return 0;
}

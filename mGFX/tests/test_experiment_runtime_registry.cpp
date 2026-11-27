#include "ExperimentCatalog.h"
#include "ExperimentRouteFactory.h"
#include "ExperimentRuntimeCoordinator.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <unordered_set>

// Keep assertions effective in Release builds; this test never creates a
// producer, window, Engine or OpenCL context. Linking the real factory still
// proves that its concrete constructors have an explicit dependency closure.
#define CHECK(x) do { if (!(x)) { std::cerr << "failed " << __LINE__ << ": " #x "\n"; std::abort(); } } while (false)

int main() {
    using namespace epi_sculpt;
    // Force coordinator linkage too, without constructing a native Engine.
    // Volatile keeps the reference observable even in optimized test builds.
    volatile auto coordinatorDetach = &ExperimentRuntimeCoordinator::detachPresentationDevice;
    CHECK(coordinatorDetach != nullptr);
    const auto validation = ExperimentRouteFactory::validateRegistry();
    if (!validation.valid) std::cerr << validation.diagnostic << '\n';
    CHECK(validation.valid);
    const int count = ExperimentRouteFactory::routeCount();
    CHECK(count > 0);
    CHECK(ExperimentRouteFactory::getCatalogId(-1).empty());
    CHECK(ExperimentRouteFactory::getCatalogId(count).empty());
    CHECK(ExperimentRouteFactory::indexOf("not-a-route") == -1);
    const int woven = ExperimentRouteFactory::indexOf("woven");
    CHECK(woven >= 0);
    CHECK(ExperimentRouteFactory::indexOf("Woven") == woven);
    CHECK(ExperimentRouteFactory::indexOf("woven-field") == woven);
    const int woven2 = ExperimentRouteFactory::indexOf("woven-2");
    CHECK(woven2 >= 0 && woven2 != woven);
    CHECK(ExperimentRouteFactory::indexOf("Woven 2") == woven2);
    CHECK(ExperimentRouteFactory::indexOf("woven2") == woven2);
    const int disco = ExperimentRouteFactory::indexOf("spiralDiscoBall");
    CHECK(disco >= 0);
    CHECK(ExperimentRouteFactory::indexOf("spiral-disco-ball") == disco);
    CHECK(ExperimentRouteFactory::indexOf("disco-ball") == disco);
    const int fold = ExperimentRouteFactory::indexOf("fractalFold");
    CHECK(fold >= 0 && ExperimentRouteFactory::indexOf("fractal-fold") == fold);
    CHECK(ExperimentRouteFactory::indexOf("Fractal Fold") == fold);
    std::unordered_set<std::string> seen;
    for (int index = 0; index < count; ++index) {
        const auto id = ExperimentRouteFactory::getCatalogId(index);
        CHECK(!id.empty() && seen.emplace(id).second);
        CHECK(ExperimentRouteFactory::indexOf(id) == index);
        const auto* entry = findAvailableExperimentCatalogEntry(id);
        CHECK(entry && entry->hasCompleteRoute() && !entry->kernelSource.empty());
    }
    std::size_t available = 0;
    for (const auto& entry : experimentCatalog()) {
        if (!entry.hasCompleteRoute()) continue;
        ++available;
        CHECK(ExperimentRouteFactory::indexOf(entry.id) >= 0);
    }
    CHECK(available == static_cast<std::size_t>(count));
    std::cout << "Experiment runtime factory linkage/registry checks passed (" << count << " routes)\n";
}

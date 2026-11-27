// Cross-language reader fixture: actual production serializers, no native device.
#include "RecursiveHopfTorusPersistence.h"

#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace epi_sculpt::recursive_hopf;

int main(int argc, char** argv) try {
    if (argc != 3) return 2;
    const std::filesystem::path directory(argv[1]);
    const std::string mode(argv[2]);
    Recipe recipe{};
    if (mode == "large") { recipe.fibersPerFamily = 8; recipe.logicalDepth = 8; }
    if (mode == "root") recipe.logicalDepth = 0;
    if (mode == "woven") {
        recipe.weaveAmplitude = 0.12;
        recipe.placementMode = PlacementMode::StrictLocalClearance;
    }
    const auto grammar = Grammar::prepare(recipe, 1234.5678901234567);
    TraversalBudget budget{};
    budget.maxNodes = mode == "empty" ? 0 : 16;
    budget.maxFibers = 256;
    budget.enableViewCulling = mode == "woven";
    budget.eyeCount = mode == "woven" ? 2 : 0;
    const auto traversal = grammar.traverse(budget);
    CaptureObservationMetadata metadata{
        .generation = 23, .producerDevice = "CPU-reference", .producedByOpenCl = false,
        .evaluationMilliseconds = 0.125f, .stereoSideBySide = mode == "woven",
        .presentationConfirmed = true, .submissionSerial = std::numeric_limits<std::uint64_t>::max(),
        .presetName = "Contract \"Hopf\"", .paletteName = "Night / Blue"};
    // Fixture setup intentionally materializes the serializer outputs directly;
    // atomic publication is a separate contract, already tested independently.
    std::filesystem::create_directories(directory);
    const auto write = [&](const char* name, const std::string& value) {
        std::ofstream output(directory / name, std::ios::binary);
        output << value;
        output.close();
        if (!output) throw std::runtime_error("fixture write failed");
    };
    write("recipe.epihopf", serializeRecipeText(recipe, metadata.presetName));
    write("grammar.json", serializeGrammarJson(grammar));
    write("observation.txt", serializeObservationReport(grammar, budget, traversal, metadata));
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

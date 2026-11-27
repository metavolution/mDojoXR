#include "../../3dEpiSculpTMorph/ExperimentCanopyInterceptionAbi.h"

#include <cmath>
#include <limits>
#include <stdexcept>

using namespace epi_sculpt;

static void require(bool condition) {
    if (!condition) throw std::runtime_error("woodland layout contract failed");
}

int main() {
    for (std::uint64_t seed = 0; seed < 128; ++seed) {
        ExperimentWoodlandLayoutConfig config{seed, 3.0f, 7.0f, 6.0f};
        const auto trees = makeSprinklerWoodlandLayout(config);
        const auto replay = makeSprinklerWoodlandLayout(config);
        const auto canopies = experiment_canopy_interception_gpu_abi::makeSprinklerCanopyInterceptors(trees);
        for (std::size_t i = 0; i < trees.size(); ++i) {
            const auto& tree = trees[i];
            const float radius = std::hypot(tree.x, tree.z);
            require(radius >= 3.0f - 1e-5f && radius <= 7.0f + 1e-5f);
            require(std::abs(tree.x) >= 6.0f);
            require(tree.x == replay[i].x && tree.z == replay[i].z);
            require(tree.canopyRadius == replay[i].canopyRadius && tree.shade == replay[i].shade);
            require(canopies[i].centerRadiusInterception[0] == tree.x);
            require(canopies[i].centerRadiusInterception[1] == tree.z);
            require(canopies[i].dripCenterSpread[0] == tree.x);
            require(canopies[i].dripCenterSpread[1] == tree.z);
        }
    }
    const auto a = makeSprinklerWoodlandLayout({1});
    const auto b = makeSprinklerWoodlandLayout({2});
    require(a[0].x != b[0].x || a[0].z != b[0].z);

    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    for (const auto config : {ExperimentWoodlandLayoutConfig{0, nan, inf, nan},
                             ExperimentWoodlandLayoutConfig{0, -1, -2, -3},
                             ExperimentWoodlandLayoutConfig{0, 1, 2, 1000}}) {
        for (const auto& tree : makeSprinklerWoodlandLayout(config)) {
            require(std::isfinite(tree.x) && std::isfinite(tree.z));
            require(std::hypot(tree.x, tree.z) <= 64.0001f);
            require(tree.trunkHeight > 0 && tree.canopyRadius > 0);
        }
    }
}

// These catalog/ABI contracts must also run in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "ExperimentCatalog.h"
#include "ExperimentClearwaterRoomAbi.h"
#include "ExperimentDisplayPayload.h"
#include "ExperimentGoldenNoiseRoomAbi.h"
#include "ExperimentKoiPondRoomAbi.h"
#include "ExperimentParticleFluidRoomAbi.h"
#include "SculptureRuntimeResources.h"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string_view>

namespace {
using namespace epi_sculpt;

void expectCatalogContract(
    std::string_view id,
    std::initializer_list<ExperimentResourceRole> roles) {
    const ExperimentCatalogEntry* entry = findAvailableExperimentCatalogEntry(id);
    assert(entry != nullptr);
    assert(entry->availability == ExperimentRouteAvailability::Implemented);
    assert(entry->budget.fixedStepHz == 60U);
    assert(entry->requiredResourceCount == roles.size());

    std::size_t index = 0U;
    for (const ExperimentResourceRole role : roles) {
        assert(entry->requirements[index].role == role);
        ++index;
    }
}

void expectImageOnlyManifestStillWorks() {
    const ExperimentCatalogEntry* entry =
        findAvailableExperimentCatalogEntry("parametric-swirl");
    assert(entry != nullptr);
    assert(entry->requiredResourceCount == 1U);

    ExperimentRgba8Pixel pixel{};
    ExperimentResourceManifest manifest = makeRgba8DisplayManifest(
        7U, 3U, 0x45504943U, 0.25f, 15U, 400U, 400U,
        ExperimentResourceRole::DisplayMedium, std::nullopt, &pixel);
    assert(manifest.isConsumable());
    assert(manifestSatisfiesRequirements(manifest, *entry));
}
} // namespace

int main() {
    using namespace epi_sculpt;

    static_assert(sizeof(
        experiment_particle_fluid_room_gpu_abi::ParticleFluidRoomDescriptorGpu) == 64U);
    static_assert(sizeof(
        experiment_koi_pond_room_gpu_abi::KoiPondRoomDescriptorGpu) == 64U);
    static_assert(sizeof(
        experiment_clearwater_room_gpu_abi::ClearwaterRoomDescriptorGpu) == 64U);
    static_assert(sizeof(
        experiment_golden_noise_room_gpu_abi::GoldenNoiseRoomDescriptorGpu) == 112U);

    experiment_particle_fluid_room_gpu_abi::ParticleFluidRoomDescriptorGpu fluid{};
    assert(experiment_particle_fluid_room_gpu_abi::isValid(fluid));
    assert(experiment_particle_fluid_room_gpu_abi::cellCount(fluid).value()
        == 640U * 360U);
    fluid.solverIterations = 0U;
    assert(!experiment_particle_fluid_room_gpu_abi::isValid(fluid));

    experiment_koi_pond_room_gpu_abi::KoiPondRoomDescriptorGpu koi{};
    assert(experiment_koi_pond_room_gpu_abi::isValid(koi));
    assert(experiment_koi_pond_room_gpu_abi::cellCount(koi).value()
        == 640U * 360U);
    koi.rippleAxis = 1024U;
    assert(!experiment_koi_pond_room_gpu_abi::isValid(koi));

    experiment_clearwater_room_gpu_abi::ClearwaterRoomDescriptorGpu clearwater{};
    assert(experiment_clearwater_room_gpu_abi::isValid(clearwater));
    assert(experiment_clearwater_room_gpu_abi::cellCount(clearwater).value()
        == 640U * 360U);
    clearwater.spectrumAxis = 96U;
    assert(!experiment_clearwater_room_gpu_abi::isValid(clearwater));

    experiment_golden_noise_room_gpu_abi::GoldenNoiseRoomDescriptorGpu golden{};
    assert(experiment_golden_noise_room_gpu_abi::isValid(golden));

    expectCatalogContract(
        "particle-fluid-laboratory",
        {ExperimentResourceRole::DisplayMedium,
         ExperimentResourceRole::ParticlePopulation});
    expectCatalogContract(
        "koi-pond-garden",
        {ExperimentResourceRole::DisplayMedium,
         ExperimentResourceRole::AgentPopulation,
         ExperimentResourceRole::SurfaceWave});
    expectCatalogContract(
        "clearwater-spectral-ocean",
        {ExperimentResourceRole::DisplayMedium,
         ExperimentResourceRole::SpectralSurface,
         ExperimentResourceRole::SurfaceWave});
    expectCatalogContract(
        "golden-dot-noise-raymarch",
        {ExperimentResourceRole::DisplayMedium,
         ExperimentResourceRole::EnvironmentVolume});
    expectImageOnlyManifestStillWorks();
    expectCatalogContract("woven", {ExperimentResourceRole::DisplayMedium});
    expectCatalogContract("woven-2", {ExperimentResourceRole::DisplayMedium});
    assert(findAvailableExperimentCatalogEntry("Woven")->id == "woven");
    assert(findAvailableExperimentCatalogEntry("woven-field")->id == "woven");
    assert(findAvailableExperimentCatalogEntry("Woven 2")->id == "woven-2");
    assert(findAvailableExperimentCatalogEntry("woven2")->id == "woven-2");

    assert(findAvailableExperimentCatalogEntry("particle-fluids") != nullptr);
    assert(findAvailableExperimentCatalogEntry("koi-garden") != nullptr);
    assert(findAvailableExperimentCatalogEntry("clearwater") != nullptr);
    assert(findAvailableExperimentCatalogEntry("golden-noise") != nullptr);


    SculptureResourcePaths resources{};
#ifdef MGFX_EPI_RESOURCE_ROOT
    resources.sculptureKernelDirectory =
        std::filesystem::path(MGFX_EPI_RESOURCE_ROOT) / "3dEpiSculpTMorph/kernels";
#endif
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "particle-fluids")).filename()
        == "ExperimentParticleFluidRoom.cl");
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "koi-garden")).filename()
        == "ExperimentKoiPondRoom.cl");
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "clearwater")).filename()
        == "ExperimentClearwaterRoom.cl");
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "golden-noise")).filename()
        == "ExperimentGoldenNoiseRoom.cl");

    const auto catalog = experimentCatalog();
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "woven")).filename()
        == "ExperimentWoven.cl");
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "woven2")).filename()
        == "ExperimentWoven.cl");
    expectCatalogContract("spiralDiscoBall", {ExperimentResourceRole::DisplayMedium});
    expectCatalogContract("fractalFold", {ExperimentResourceRole::DisplayMedium});
    assert(findAvailableExperimentCatalogEntry("fractal-fold")->id == "fractalFold");
    assert(findAvailableExperimentCatalogEntry("disco-ball")->id == "spiralDiscoBall");
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "spiral-disco-ball")).filename()
        == "ExperimentSpiralDiscoBall.cl");
    assert(std::filesystem::path(resolveExperimentKernelPath(resources, "fractal-fold")).filename()
        == "ExperimentFractalFold.cl");
    assert(catalog.size() == 16U);
    return 0;
}

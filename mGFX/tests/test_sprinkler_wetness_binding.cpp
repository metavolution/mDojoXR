// Actual observer methods compiled against CPU material, image and draw sinks.
#include "ExperimentResourceManifest.h"
#include "ExperimentGroundWetnessFieldAbi.h"

#include <glm/glm.hpp>
#include <array>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mgfx {
namespace math { using vec4 = glm::vec4; }
namespace vk {
struct Context {};
struct Image {
    int identity;
    [[nodiscard]] int descriptorInfo() const noexcept { return identity; }
};
struct Mesh {
    static Mesh makeCylinder(Context&, float, float, int) { return {}; }
    static Mesh makeSphere(Context&, float, int, int) { return {}; }
};
}
namespace pbr {
constexpr std::uint32_t kHeightBinding = 18;
constexpr std::uint32_t kMraoBinding = 3;
enum class RenderMode { Full };
enum class AlphaMode { Opaque, Blend };
struct Material {
    math::vec4 baseColorFactor{};
    float metallic = 0, roughness = 0, ior = 0, specularWeight = 0, occlusionStrength = 0;
    AlphaMode alphaMode = AlphaMode::Opaque;
    bool doubleSided = false;
};
}
using MaterialHandle = unsigned;
enum class HeightMapMeaning { Parallax, WorldWetness };
struct MaterialImageBinding {
    std::uint32_t binding = 0;
    int image = 0;
    std::shared_ptr<const vk::Image> owner;
    HeightMapMeaning heightMeaning = HeightMapMeaning::Parallax;
};
struct MaterialLibrary {
    std::array<MaterialImageBinding, 128> bindings{};
    std::array<bool, 128> drawn{};
    unsigned nextUnique = 20, uniqueCalls = 0, commits = 0;
    bool refuse = false;
    void beginFrame() { drawn.fill(false); }
    MaterialHandle createMaterial(const pbr::Material&) { return 1; }
    MaterialHandle createUniqueMaterial(const pbr::Material&) { ++uniqueCalls; return nextUnique++; }
    void updateMaterialImageBindings(MaterialHandle h, std::span<const MaterialImageBinding> updates) {
        if (refuse) throw std::runtime_error("material precommit refusal");
        if (updates.size() != 1 || h >= bindings.size()) throw std::runtime_error("bad fixture binding");
        // Enforce this fixture's caller precondition. Real material edits after
        // first use are deferred; this sink does not simulate that native path.
        if (drawn[h]) throw std::runtime_error("fixture rebuilt after first terrain draw");
        bindings[h] = updates[0];
        ++commits;
    }
};
struct Engine {
    vk::Context device;
    MaterialLibrary library;
    vk::Context& context() { return device; }
    MaterialLibrary* materials() { return &library; }
};
struct Drawable {
    MaterialLibrary& library;
    explicit Drawable(MaterialLibrary& materials) : library(materials) {}
    std::shared_ptr<const vk::Image> owner;
    math::vec4 extra{};
    MaterialHandle material = 0;
    pbr::RenderMode mode = pbr::RenderMode::Full;
    std::uint32_t flags = 999;
    bool doubleSided = false, hasSkinning = true;
    unsigned calls = 0;
    void draw(const vk::Mesh&, MaterialHandle h, const glm::mat4&, const math::vec4&,
              pbr::RenderMode m, std::uint32_t f, bool ds, bool skinning, const math::vec4& data) {
        ++calls; material = h; mode = m; flags = f; doubleSided = ds; hasSkinning = skinning;
        extra = data; owner = library.bindings[h].owner;
        library.drawn[h] = true;
    }
};
}

namespace epi_sculpt {
namespace experiment_particle_gpu_abi { struct ParticleGpu {}; }
struct ExperimentSprinklerObservation {};
struct ExperimentTerrainProfile {};
struct ExperimentWoodlandTree {};
std::vector<ExperimentWoodlandTree> makeSprinklerWoodlandLayout() { return {}; }
mgfx::vk::Mesh makeExperimentTerrainMesh(mgfx::vk::Context&, const ExperimentTerrainProfile&,
                                        std::span<const ExperimentWoodlandTree>, unsigned) { return {}; }
struct ParticleSink {
    std::vector<int> instances;
    bool rebuild(const ExperimentResourceManifest&, std::span<const experiment_particle_gpu_abi::ParticleGpu>, void*) { return true; }
    const std::vector<int>& macroInstances() const { return instances; }
    const std::vector<int>& mistInstances() const { return instances; }
    void draw(mgfx::Drawable&, const mgfx::vk::Mesh&, mgfx::MaterialHandle, mgfx::MaterialHandle, const glm::mat4&) const {}
};
struct ApparatusSink {
    bool rebuild(const ExperimentResourceManifest&, const ExperimentSprinklerObservation&) { return true; }
    void draw(mgfx::Drawable&, const mgfx::vk::Mesh&, mgfx::MaterialHandle, mgfx::MaterialHandle, const glm::mat4&) const {}
};
struct WetnessSink {
    struct WorldWetnessSample {
        std::shared_ptr<const mgfx::vk::Image> image;
        std::array<float, 4> mapping{};
        std::uint64_t generation = 0, resetEpoch = 0, sourceStateIdentity = 0;
    };
    WorldWetnessSample candidate{};
    unsigned rebuilds = 0;
    bool rebuild(mgfx::Engine&, std::uint64_t generation,
                 const experiment_ground_wetness_gpu_abi::GroundWetnessFieldDescriptorGpu&,
                 std::span<const experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu>,
                 std::uint64_t epoch, std::uint64_t source) {
        ++rebuilds;
        return candidate.generation == generation && candidate.resetEpoch == epoch &&
               candidate.sourceStateIdentity == source;
    }
    WorldWetnessSample worldWetnessSample() const noexcept { return candidate; }
};
class ExperimentSprinklerObserver {
public:
    ParticleSink particles;
    ApparatusSink apparatus;
    WetnessSink wetness;
    std::unique_ptr<mgfx::vk::Mesh> cylinderMesh, dropletMesh, groundMesh;
    mgfx::MaterialHandle apparatusMat = 0, jetMat = 0, macroMat = 0, mistMat = 0, wetnessMat = 0;
    bool meshesLoaded = false;
    std::optional<experiment_ground_wetness_gpu_abi::GroundWetnessFieldDescriptorGpu> groundWetnessField_;
    WetnessSink::WorldWetnessSample boundWetness_{};
    void ensureMeshes(mgfx::Engine&, const ExperimentTerrainProfile& = {},
                      std::span<const ExperimentWoodlandTree> = {});
    bool rebuildHostResources(mgfx::Engine&, const ExperimentResourceManifest&);
    bool bindGroundWetnessMaterial(mgfx::Engine&);
    void draw(mgfx::Drawable&) const;
};
#include "sprinkler_observer_methods.inc"
}

namespace {
using namespace epi_sculpt;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

ExperimentResourceManifest manifest(std::array<experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu, 4>& cells,
                                    std::uint64_t generation) {
    ExperimentResourceManifest result{};
    result.resourceCount = 1; result.generation = generation; result.resetEpoch = 7; result.sourceStateIdentity = 9;
    auto& ref = result.resources[0];
    auto& d = ref.descriptor;
    d.id.value = 1; d.role = ExperimentResourceRole::SurfaceSubstrate;
    d.kind = ExperimentResourceKind::ScalarField3D; d.shape = ExperimentResourceShape::Volume3D;
    d.transport = ExperimentResourceTransport::HostStaged;
    d.schemaVersion = experiment_ground_wetness_gpu_abi::kVersion;
    d.elementStrideBytes = sizeof(cells[0]); d.elementCount = d.elementCapacity = 4;
    d.extent = {2, 2, 1}; d.generation = generation; d.resetEpoch = 7; d.sourceStateIdentity = 9;
    ref.hostStagedPayload = cells.data();
    return result;
}

void checkDraw(ExperimentSprinklerObserver& observer, mgfx::Drawable& draw,
               const std::shared_ptr<const mgfx::vk::Image>& expected,
               const glm::vec4& mapping, const char* message) {
    observer.draw(draw);
    require(draw.owner == expected && draw.extra == mapping, message);
    require(draw.material == observer.wetnessMat && draw.mode == mgfx::pbr::RenderMode::Full &&
            draw.flags == 0 && draw.doubleSided && !draw.hasSkinning,
            "terrain draw flags or material changed");
}

void contract() {
    mgfx::Engine engine;
    ExperimentSprinklerObserver observer, another;
    observer.ensureMeshes(engine);
    another.ensureMeshes(engine);
    observer.ensureMeshes(engine);
    require(engine.library.uniqueCalls == 2 && observer.wetnessMat != another.wetnessMat,
            "terrain material is not unique per observer");
    mgfx::Drawable draw{engine.library};
    checkDraw(observer, draw, {}, glm::vec4(0), "unpublished terrain mapping is not zero");
    require(!observer.bindGroundWetnessMaterial(engine) && engine.library.commits == 0,
            "missing sample committed a material");
    engine.library.beginFrame();

    std::array<experiment_ground_wetness_gpu_abi::GroundWetnessCellGpu, 4> cells{};
    experiment_ground_wetness_gpu_abi::GroundWetnessFieldDescriptorGpu field{};
    field.identity[2] = 2; field.identity[3] = 2;
    observer.groundWetnessField_ = field;
    auto input = manifest(cells, 1);
    require(input.isConsumable(), "valid fixture manifest rejected");
    auto a = std::make_shared<mgfx::vk::Image>(mgfx::vk::Image{10});
    std::weak_ptr<const mgfx::vk::Image> oldWeak = a;
    observer.wetness.candidate = {a, {-8, -4, 0.0625f, 0.125f}, 1, 7, 9};
    auto malformed = input;
    malformed.version = 0;
    require(!observer.rebuildHostResources(engine, malformed) && observer.wetness.rebuilds == 0 &&
            engine.library.commits == 0, "malformed manifest reached publication");
    malformed = input;
    malformed.resources[0].descriptor.elementStrideBytes += 4;
    require(malformed.isConsumable() && !observer.rebuildHostResources(engine, malformed) &&
            observer.wetness.rebuilds == 0 && engine.library.commits == 0,
            "wrong substrate stride reached publication");
    require(observer.rebuildHostResources(engine, input), "sample A publication failed");
    const auto& binding = engine.library.bindings[observer.wetnessMat];
    require(binding.binding == mgfx::pbr::kHeightBinding && binding.binding != mgfx::pbr::kMraoBinding &&
            binding.heightMeaning == mgfx::HeightMapMeaning::WorldWetness &&
            binding.owner == a && binding.image == a->descriptorInfo(), "world binding contract failed");
    checkDraw(observer, draw, a, {-8, -4, 0.0625f, 0.125f}, "sample A draw failed");

    auto b = std::make_shared<mgfx::vk::Image>(mgfx::vk::Image{11});
    observer.wetness.candidate = {b, {10, 20, 0.25f, 0.5f}, 2, 7, 9};
    a.reset(); draw.owner.reset();
    input = manifest(cells, 2);
    engine.library.beginFrame();
    engine.library.refuse = true;
    require(!observer.rebuildHostResources(engine, input), "precommit refusal accepted");
    auto retained = oldWeak.lock();
    require(bool(retained), "precommit refusal released prior owner");
    checkDraw(observer, draw, retained, {-8, -4, 0.0625f, 0.125f},
              "precommit refusal changed prior image or mapping");
    require(engine.library.commits == 1, "precommit refusal published material");
    engine.library.refuse = false;
    engine.library.beginFrame();
    require(observer.rebuildHostResources(engine, input), "sample B retry failed");
    checkDraw(observer, draw, b, {10, 20, 0.25f, 0.5f}, "sample B draw failed");
    retained.reset();
    require(oldWeak.expired(), "accepted replacement retained old owner");
    require(engine.library.commits == 2 && engine.library.bindings[observer.wetnessMat].owner == b,
            "sample B material owner missing");
}
}
int main() try {
    contract();
    std::puts("sprinkler wetness binding CPU contract passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "FAIL: %s\n", e.what());
    return 1;
}

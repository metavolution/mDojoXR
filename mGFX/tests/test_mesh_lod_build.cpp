// Exercise the real LOD builder and simplifier with a device-free Context and
// a recording Mesh constructor. This does not exercise native mesh allocation.
#include "mgfx/MeshDataLimits.h"
#include "mgfx/MeshLodGroup.h"
#include "mgfx/vk/Context.h"

#include <glm/gtc/matrix_transform.hpp>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
bool countAllocations = false;
std::size_t allocationCount = 0;
}

void* operator new(std::size_t size) {
    if (countAllocations) ++allocationCount;
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

namespace {
struct MeshCapture {
    std::vector<mgfx::vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
};
std::size_t meshCreations = 0;
std::vector<MeshCapture> captures;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
}

namespace mgfx::vk {
Buffer::~Buffer() = default;
Mesh::Mesh(Context&, const Vertex* vertices, std::size_t vertexCount,
           const std::uint32_t* indices, std::size_t indexCount, bool,
           std::vector<MeshChunk> chunks)
    : m_vertexCount(static_cast<std::uint32_t>(vertexCount)),
      m_indexCount(static_cast<std::uint32_t>(indexCount)),
      m_bounds{math::vec3(0.0f), 1.0f}, m_chunks(std::move(chunks)) {
    // Count immediately, before inspecting the arguments, so an invalid input
    // crossing the native-construction boundary is observable.
    ++meshCreations;
    captures.push_back({{vertices, vertices + vertexCount}, {indices, indices + indexCount}});
}
}

namespace {
using namespace mgfx;

scene::MeshData grid() {
    scene::MeshData mesh;
    constexpr std::uint32_t side = 8;
    for (std::uint32_t z = 0; z <= side; ++z) {
        for (std::uint32_t x = 0; x <= side; ++x) {
            vk::Vertex vertex{};
            const auto id = z * (side + 1) + x;
            vertex.position = math::vec3(float(x), 0.0f, float(z));
            vertex.normal = math::vec3(0.0f, 1.0f, 0.0f);
            vertex.uv = math::vec2(float(id), float(id) + 0.25f);
            vertex.color = math::vec4(float(id), 0.25f, 0.5f, 1.0f);
            vertex.tangent = math::vec4(1.0f, 0.0f, 0.0f, -1.0f);
            vertex.joints = math::uvec4(id, id + 1, id + 2, id + 3);
            vertex.weights = math::vec4(0.1f, 0.2f, 0.3f, 0.4f);
            mesh.vertices.push_back(vertex);
        }
    }
    for (std::uint32_t z = 0; z < side; ++z) {
        for (std::uint32_t x = 0; x < side; ++x) {
            const auto a = z * (side + 1) + x;
            const auto b = a + 1, c = a + side + 1, d = c + 1;
            mesh.indices.insert(mesh.indices.end(), {a, c, b, b, c, d});
        }
    }
    // The final position is intentionally unused by the topology.
    mesh.vertices.push_back(mesh.vertices.front());
    return mesh;
}

MeshLodGroup build(vk::Context& context, const scene::MeshData& mesh,
                   const MeshLodBuildOptions& options, bool sceneOverload) {
    if (sceneOverload) return MeshLodGroup::build(context, mesh, options);
    return MeshLodGroup::build(context, mesh.vertices, mesh.indices, options);
}

void expectRejected(vk::Context& context, const scene::MeshData& mesh,
                    const MeshLodBuildOptions& options, bool sceneOverload,
                    const char* creationMessage) {
    meshCreations = 0;
    captures.clear();
    bool rejected = false;
    try { (void)build(context, mesh, options, sceneOverload); }
    catch (const std::invalid_argument&) { rejected = true; }
    check(meshCreations == 0, creationMessage);
    check(rejected, "invalid LOD input was accepted");
}

void capCases(vk::Context& context) {
    const auto mesh = grid();
    for (bool sceneOverload : {false, true}) for (bool reductions : {false, true}) {
        for (float cap : {-1.0f, std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity()}) {
            MeshLodBuildOptions options;
            options.triangleRatios = reductions ? std::vector<float>{0.5f} : std::vector<float>{};
            options.maxRelativeError = cap;
            expectRejected(context, mesh, options, sceneOverload, "cap reached mesh creation");
        }
    }
}

void positionCases(vk::Context& context) {
    for (bool sceneOverload : {false, true}) for (bool reductions : {false, true}) {
        for (std::size_t vertex : {std::size_t{0}, grid().vertices.size() - 1}) {
            for (std::size_t coordinate = 0; coordinate < 3; ++coordinate) {
                for (float value : {std::numeric_limits<float>::quiet_NaN(),
                                    std::numeric_limits<float>::infinity(),
                                    -std::numeric_limits<float>::infinity()}) {
                    auto mesh = grid();
                    mesh.vertices[vertex].position[coordinate] = value;
                    MeshLodBuildOptions options;
                    options.triangleRatios = reductions ? std::vector<float>{0.5f} : std::vector<float>{};
                    expectRejected(context, mesh, options, sceneOverload,
                                   "position reached mesh creation");
                }
            }
        }
    }
}

void optionCases(vk::Context& context) {
    const auto mesh = grid();
    for (bool sceneOverload : {false, true}) {
        for (float value : {0.0f, -0.1f, 1.01f, std::numeric_limits<float>::quiet_NaN(),
                            std::numeric_limits<float>::infinity(),
                            -std::numeric_limits<float>::infinity()}) {
            MeshLodBuildOptions options;
            options.minimumReduction = value;
            expectRejected(context, mesh, options, sceneOverload, "minimum reduction reached mesh creation");
        }
        for (const auto& ratios : std::vector<std::vector<float>>{
                 {0.0f}, {-0.1f}, {1.0f}, {0.5f, 0.5f}, {0.5f, 0.6f},
                 {std::numeric_limits<float>::quiet_NaN()},
                 {std::numeric_limits<float>::infinity()},
                 {-std::numeric_limits<float>::infinity()},
                 {0.9f, 0.8f, 0.7f, 0.6f, 0.5f, 0.4f, 0.3f, 0.2f, 0.2f}}) {
            MeshLodBuildOptions options;
            options.triangleRatios = ratios;
            expectRejected(context, mesh, options, sceneOverload, "ratio reached mesh creation");
        }
    }
}

bool sameVertex(const vk::Vertex& a, const vk::Vertex& b) {
    return a.position == b.position && a.normal == b.normal && a.uv == b.uv &&
           a.color == b.color && a.tangent == b.tangent && a.joints == b.joints &&
           a.weights == b.weights;
}

void validCases(vk::Context& context) {
    const auto mesh = grid();
    for (bool sceneOverload : {false, true}) {
        for (float cap : {0.0f, -0.0f, 0.25f}) {
            MeshLodBuildOptions options;
            options.triangleRatios.clear();
            options.maxRelativeError = cap;
            meshCreations = 0;
            captures.clear();
            const auto group = build(context, mesh, options, sceneOverload);
            check(meshCreations == 1 && group.levelCount() == 1 && captures.size() == 1,
                  "base-only build did not create exactly one mesh");
            check(group.levels()[0].relativeError && *group.levels()[0].relativeError == 0.0f,
                  "generated base error absent or nonzero");
            check(captures[0].vertices.size() == mesh.vertices.size() && captures[0].indices == mesh.indices,
                  "base-only mesh changed source geometry");
        }
        MeshLodBuildOptions options;
        options.triangleRatios = {0.5f, 0.25f};
        options.maxRelativeError = 0.1f;
        meshCreations = 0;
        captures.clear();
        const auto group = build(context, mesh, options, sceneOverload);
        check(group.levelCount() >= 2 && meshCreations == group.levelCount() && captures.size() == group.levelCount(),
              "grid build failed to create reduced mesh");
        for (const auto& level : group.levels())
            check(level.relativeError.has_value(), "generated level error absent");
        for (std::size_t level = 1; level < captures.size(); ++level) {
            const auto& capture = captures[level];
            check(capture.vertices.size() < mesh.vertices.size() &&
                  capture.indices.size() / 3 == group.levels()[level].triangles,
                  "reduced mesh was not compacted");
            for (auto index : capture.indices) check(index < capture.vertices.size(), "compacted index out of range");
            for (const auto& vertex : capture.vertices) {
                bool found = false;
                for (const auto& source : mesh.vertices) found |= sameVertex(vertex, source);
                check(found, "compacted vertex attributes changed");
            }
        }
    }
    check(meshElementCountFits(1, sizeof(vk::Vertex)) &&
          !meshElementCountFits(0, sizeof(vk::Vertex)) && !meshElementCountFits(1, 0),
          "mesh count predicate boundaries changed");
    constexpr auto maxIndex = std::numeric_limits<std::uint32_t>::max();
    constexpr auto maxBytes = std::numeric_limits<std::size_t>::max();
    check(meshElementCountFits(static_cast<std::size_t>(maxIndex), 1),
          "uint32 maximum element count must fit");
    if constexpr (maxBytes > maxIndex) {
        check(!meshElementCountFits(static_cast<std::size_t>(maxIndex) + 1, 1),
              "element count above uint32 maximum must not fit");
    }
    check(!meshElementCountFits(2, maxBytes) && meshElementCountFits(2, maxBytes / 2),
          "mesh byte-product overflow boundary changed");
}

void optionalErrorCases(vk::Context& context, std::string_view mode) {
    const auto meshData = grid();
    auto mesh = std::make_shared<const vk::Mesh>(context, meshData.vertices.data(),
        meshData.vertices.size(), meshData.indices.data(), meshData.indices.size());
    const MeshLodLevel omitted{mesh, 1};
    check(!omitted.relativeError, "omitted error was engaged");

    auto makeGroup = [&](std::optional<float> base,
                         std::initializer_list<std::optional<float>> errors) {
        std::vector<MeshLodLevel> levels{{mesh, 1, base}};
        for (auto error : errors) levels.push_back({mesh, 1, error});
        return MeshLodGroup::fromLevels(std::move(levels));
    };

    if (mode == "all" || mode == "validation") {
        const auto zeros = MeshLodGroup::fromLevels({omitted, {mesh, 1, 0.0f}, {mesh, 1, -0.0f}});
        check(!zeros.levels()[0].relativeError, "omitted base error became known");
        check(zeros.levels()[1].relativeError && *zeros.levels()[1].relativeError == 0.0f &&
              !std::signbit(*zeros.levels()[1].relativeError) &&
              zeros.levels()[2].relativeError && *zeros.levels()[2].relativeError == 0.0f &&
              std::signbit(*zeros.levels()[2].relativeError),
              "explicit zero error lost its value or presence");
        const auto zeroErrors = zeros.coarseLevelErrors();
        check(zeroErrors.size() == 2 && zeroErrors[0] == 0.0f && zeroErrors[1] == 0.0f &&
              !std::signbit(zeroErrors[0]) && std::signbit(zeroErrors[1]),
              "known zero coarse errors changed");
        check(!zeros.screenHeightTransitions().empty(), "missing base disabled known coarse policy");
        for (float invalid : {-0.1f, std::numeric_limits<float>::quiet_NaN(),
                              std::numeric_limits<float>::infinity(),
                              -std::numeric_limits<float>::infinity()}) {
            for (bool base : {true, false}) {
                bool rejected = false;
                try {
                    if (base) (void)makeGroup(invalid, {0.1f});
                    else (void)makeGroup(0.0f, {invalid});
                } catch (const std::invalid_argument&) { rejected = true; }
                check(rejected, "invalid present error accepted");
            }
        }
    }

    if (mode == "all" || mode == "unknown-errors" || mode == "unknown-transitions") {
        const std::array groups{
            makeGroup(0.0f, {std::nullopt, 0.04f, 0.08f}),
            makeGroup(0.0f, {0.01f, std::nullopt, 0.08f}),
            makeGroup(0.0f, {0.01f, 0.04f, std::nullopt})};
        for (const auto& group : groups) {
            if (mode != "unknown-transitions") {
                allocationCount = 0;
                countAllocations = true;
                const auto errors = group.coarseLevelErrors();
                countAllocations = false;
                check(errors.empty(), "missing coarse error produced errors");
                check(allocationCount == 0, "missing coarse errors allocated");
            }
            if (mode != "unknown-errors") {
                allocationCount = 0;
                countAllocations = true;
                const auto transitions = group.screenHeightTransitions();
                countAllocations = false;
                check(transitions.empty(), "missing coarse error produced transitions");
                check(allocationCount == 0, "missing coarse transitions allocated");

                FrameViews views{};
                views.count = 1;
                auto& camera = views.views[0];
                camera.eye = math::vec3(0.0f);
                camera.view = glm::lookAt(camera.eye, math::vec3(0, 0, -1), math::vec3(0, 1, 0));
                camera.nearPlane = 0.1f;
                camera.unjitteredProjection = glm::perspective(glm::radians(90.0f), 1.0f, 0.1f, 100.0f);
                const math::BoundingSphere sphere{math::vec3(0, 0, -50), 1.0f};
                const auto known = makeGroup(std::nullopt, {0.01f, 0.04f, 0.08f});
                const auto knownTransitions = known.screenHeightTransitions();
                check(!knownTransitions.empty() &&
                      scene::selectMeshLodByScreenHeight({knownTransitions}, sphere, views, 0) > 0,
                      "known screen policy did not coarsen in valid view");
                const std::array<float, 3> distances{10.0f, 20.0f, 30.0f};
                check(scene::selectMeshLod({distances}, sphere, views, 0) == 3 &&
                      scene::selectMeshLod({distances}, sphere, views, 2) == 3,
                      "authored distance policy changed");
                check(scene::selectMeshLodByScreenHeight({transitions}, sphere, views, 2) == 0,
                      "missing screen policy did not select base");
            }
        }
    }
}

void transitionCases(vk::Context& context) {
    const auto meshData = grid();
    auto mesh = std::make_shared<const vk::Mesh>(context, meshData.vertices.data(),
        meshData.vertices.size(), meshData.indices.data(), meshData.indices.size());
    auto makeGroup = [&](std::initializer_list<std::optional<float>> errors) {
        std::vector<MeshLodLevel> levels{{mesh, 1, 0.0f}};
        for (auto error : errors) levels.push_back({mesh, 1, error});
        return MeshLodGroup::fromLevels(std::move(levels));
    };
    const MeshLodGroup empty;
    const auto base = makeGroup({});
    const auto two = makeGroup({0.125f});
    const auto full = makeGroup({0.0f, 0.000001f, 0.125f, 0.125f, 1.0f, 1000.0f,
                                 std::numeric_limits<float>::max()});
    check(full.levelCount() == MeshLodGroup::kMaxLevels, "maximum LOD fixture incomplete");

    struct Args { float pixel, height, min, max; };
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float tiny = std::numeric_limits<float>::denorm_min();
    const std::array cases{
        Args{1.0f, 1080.0f, 0.002f, 4.0f},
        Args{100.0f, 1000.0f, 0.01f, 0.0101f},
        Args{1.0f, 1000.0f, tiny, 2.0f * tiny},
        Args{1.0f, 1000.0f, 0.01f, std::nextafter(0.01f, inf)},
        Args{0.0f, 1000.0f, 0.01f, 4.0f}, Args{nan, 1000.0f, 0.01f, 4.0f},
        Args{inf, 1000.0f, 0.01f, 4.0f}, Args{1.0f, 0.0f, 0.01f, 4.0f},
        Args{1.0f, nan, 0.01f, 4.0f}, Args{1.0f, inf, 0.01f, 4.0f},
        Args{1.0f, 1000.0f, 0.0f, 4.0f}, Args{1.0f, 1000.0f, nan, 4.0f},
        Args{1.0f, 1000.0f, inf, 4.0f}, Args{1.0f, 1000.0f, 0.01f, nan},
        Args{1.0f, 1000.0f, 0.01f, inf}, Args{1.0f, 1000.0f, 0.01f, 0.01f},
        Args{1.0f, 1000.0f, 0.02f, 0.01f}};

    for (const auto* group : {&empty, &base, &two, &full}) {
        const auto errors = group->coarseLevelErrors();
        for (const auto& args : cases) {
            const auto expected = scene::screenHeightsForPixelError(
                errors, args.pixel, args.height, args.min, args.max);
            allocationCount = 0;
            countAllocations = true;
            const auto actual = group->screenHeightTransitions(
                args.pixel, args.height, args.min, args.max);
            countAllocations = false;
            check(allocationCount == (expected.empty() ? 0u : 1u),
                  "transition wrapper made unexpected allocations");
            check(actual.size() == expected.size(), "transition output size changed");
            for (std::size_t i = 0; i < actual.size(); ++i)
                check(std::bit_cast<std::uint32_t>(actual[i]) ==
                      std::bit_cast<std::uint32_t>(expected[i]), "transition output bits changed");
        }
    }
}
}

int main(int argc, char** argv) {
    try {
        mgfx::vk::Context context;
        const std::string_view mode = argc > 1 ? argv[1] : "all";
        if (mode == "all" || mode == "cap") capCases(context);
        if (mode == "all" || mode == "position") positionCases(context);
        if (mode == "all" || mode == "scratch") transitionCases(context);
        if (mode == "all" || mode == "validation" || mode == "unknown-errors" ||
            mode == "unknown-transitions") optionalErrorCases(context, mode);
        if (mode == "all") { optionCases(context); validCases(context); }
        std::cout << "mesh LOD builder admission passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

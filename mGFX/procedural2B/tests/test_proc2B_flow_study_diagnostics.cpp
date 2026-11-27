#include "../src/worlds/FlowStudyDiagnostics.h"
#include "../src/worlds/PreparedFlowMotif.h"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <tuple>

#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/PathGraphBridge.h"
#include "mgfx/procedural2B/surfaces/PatternSurfaceAdapter.h"
#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

using namespace mgfx::procedural2B;
using namespace mgfx;

namespace {
int failTest(int line) {
    std::cerr << "flow study diagnostic failed at test line " << line << '\n';
    return 1;
}
bool failCheck(const char* name, int line, bool verbose) {
    if (verbose) std::cerr << name << " failed at test line " << line << '\n';
    return false;
}
bool near(const math::vec3& a, const math::vec3& b, float epsilon = 0.00002f) {
    return glm::length(a - b) < epsilon;
}

// Exercise a deliberately asymmetric path so a flipped row or column cannot
// pass. This observes the prepared CPU bytes, before any GPU upload.
bool checkTextureOrientation(bool verbose = true) {
    surfaces::PatternSurfaceInput input{};
    input.family = "orientation-fixture";
    input.semanticSha256 = std::string(64, '0');
    input.domain.min = {-1.0f, -1.0f}; input.domain.max = {1.0f, 1.0f};
    math2B::SampledPath2D path{};
    path.domain = input.domain;
    path.samples = {{{-0.8f, -0.6f}, 0.08f, 0.0f}, {{-0.3f, -0.6f}, 0.08f, 0.5f}};
    input.strokes.push_back(path);
    input.style.backgroundLinear = {1.0f, 1.0f, 1.0f};
    input.style.strokeLinear = {0.0f, 0.0f, 0.0f};
    input.style.edgeSoftness = 0.032f;
    surfaces::TextureBakeParams bake{};
    bake.width = bake.height = 64u;
    bake.seamlessWrap = false;
    bake.dimensionPolicy = surfaces::TextureDimensionPolicy::RequirePowerOfTwo;
    const auto output = surfaces::bakePatternSurface(input, bake);
    if (!output || !output->textures.baseColor) return failCheck(__func__, __LINE__, verbose);
    const auto& payload = *output->textures.baseColor;
    if (payload.width() != 64u || payload.height() != 64u || payload.mips().empty()) return failCheck(__func__, __LINE__, verbose);
    const auto bytes = payload.bytes();
    const auto pixel = [&](unsigned x, unsigned y) { return bytes[payload.mips()[0].offset + 4u * (y * 64u + x)]; };
    // UV coordinates map [-1,1] to [0,1]; compare the stroke at (-.55,-.6)
    // to both independent mirrors, well away from its soft edge.
    if (pixel(14, 12) >= 20u || pixel(49, 12) <= 230u || pixel(14, 51) <= 230u) {
        if (verbose) std::cerr << "texture fixture pixels: stroke=" << unsigned(pixel(14, 12))
                               << " x-mirror=" << unsigned(pixel(49, 12)) << " y-mirror=" << unsigned(pixel(14, 51)) << '\n';
        return failCheck(__func__, __LINE__, verbose);
    }
    return true;
}

bool checkRelief(const std::vector<math2B::SampledPath2D>& paths, const scene::MeshData& mesh, bool verbose = true) {
    std::size_t base = 0;
    for (const auto& path : paths) {
        const auto count = path.samples.size();
        const auto vertices = 4u * (2u + 3u * (count - 1u));
        if (base + vertices > mesh.vertices.size()) return failCheck(__func__, __LINE__, verbose);
        const auto v = [&](std::size_t i) { return mesh.vertices[base + i].position; };
        const auto first = math::vec3(path.samples.front().position, 0.0f);
        const auto last = math::vec3(path.samples.back().position, 0.0f);
        // Each terminal is a complete end quad at the source node, with
        // source half-width at the base and 72% width at the 12 mm top.
        for (const auto& [q, center, width] : {std::tuple<std::size_t, math::vec3, float>{0u, first, path.samples.front().halfWidth},
                                               {vertices - 4u, last, path.samples.back().halfWidth}}) {
            if (!near((v(q) + v(q + 1u)) * 0.5f, center) ||
                !near((v(q + 2u) + v(q + 3u)) * 0.5f, center + math::vec3(0, 0, 0.012f)) ||
                std::abs(glm::length(v(q) - v(q + 1u)) - 2.0f * width) > 0.00002f ||
                std::abs(glm::length(v(q + 2u) - v(q + 3u)) - 1.44f * width) > 0.00002f) return failCheck(__func__, __LINE__, verbose);
        }
        for (std::size_t q = 0; q < vertices; q += 4u) {
            const auto index = (base + q) / 4u * 6u;
            if (index + 6u > mesh.indices.size()) return failCheck(__func__, __LINE__, verbose);
            const std::size_t expected[] = {base + q, base + q + 1u, base + q + 2u,
                                            base + q, base + q + 2u, base + q + 3u};
            for (std::size_t i = 0; i < 6u; ++i) if (mesh.indices[index + i] != expected[i]) return failCheck(__func__, __LINE__, verbose);
        }
        for (std::size_t i = 0; i + 2u < count; ++i) {
            const auto a = 4u + 12u * i; // top quad for this edge
            const auto b = a + 12u;       // top quad for next edge
            if (!near(v(a + 1u), v(b)) || !near(v(a + 2u), v(b + 3u)) ||
                !near(v(a + 6u), v(b + 5u)) || !near(v(a + 7u), v(b + 4u)) ||
                !near(v(a + 9u), v(b + 8u)) || !near(v(a + 10u), v(b + 11u))) return failCheck(__func__, __LINE__, verbose);
            const auto center = math::vec3(path.samples[i + 1u].position, 0.012f);
            if (!near((v(a + 1u) + v(a + 2u)) * 0.5f, center)) return failCheck(__func__, __LINE__, verbose);
            // 2x maximum miter ratio on either side of the source center.
            if (glm::length(v(a + 2u) - center) > 2.0f * 0.72f * path.samples[i + 1u].halfWidth + 0.00002f) return failCheck(__func__, __LINE__, verbose);
        }
        base += vertices;
    }
    if (base != mesh.vertices.size() || mesh.indices.size() != base / 4u * 6u) return failCheck(__func__, __LINE__, verbose);
    return true;
}

struct TubeNormalStats {
    std::size_t inward = 0u, vertices = 0u;
    float worstDot = 1.0f, radius = 0.0f, previousSpacing = 0.0f, nextSpacing = 0.0f, tangentDot = 1.0f;
    std::uint64_t path = 0u;
    std::size_t ring = 0u, column = 0u;
};

bool checkTubeSections(const std::vector<math2B::SampledPath2D>& paths, const scene::MeshData& mesh,
                       math2B::SplineCenterlineMode mode, bool strictNormals = false,
                       bool verbose = true, TubeNormalStats* stats = nullptr) {
    std::size_t base = 0;
    for (const auto& path : paths) {
        std::vector<math2B::ParallelTransportSpline::ControlPoint> points;
        for (const auto& sample : path.samples) points.push_back({math::vec3(sample.position, 0), sample.halfWidth});
        const math2B::ParallelTransportSpline spline(std::move(points), 2u, {0, 0, 1}, 0.0f, 4096u, mode);
        const auto& frames = spline.samples();
        if (frames.size() != 2u * (path.samples.size() - 1u) + 1u || base + frames.size() * 9u + 2u > mesh.vertices.size()) return failCheck(__func__, __LINE__, verbose);
        for (std::size_t r = 0; r < frames.size(); ++r) {
            // For two subdivisions, smoothstep at 0, 1/2, 1 is 0, 1/2, 1.
            const auto segment = std::min(r / 2u, path.samples.size() - 2u);
            const float t = r + 1u == frames.size() ? 1.0f : (r % 2u ? 0.5f : 0.0f);
            const float radius = std::max(0.001f, glm::mix(path.samples[segment].halfWidth, path.samples[segment + 1u].halfWidth, t));
            for (std::size_t j = 0; j < 9u; ++j) {
                const auto& vert = mesh.vertices[base + r * 9u + j];
                const auto radial = vert.position - frames[r].position;
                const float length = glm::length(radial);
                const float nLength = glm::length(vert.normal);
                if (!std::isfinite(length) || std::abs(length - radius) > 0.00002f ||
                    !std::isfinite(nLength) || std::abs(nLength - 1.0f) > 0.0001f) {
                    if (verbose) std::cerr << "tube path=" << path.id << " ring=" << r << " column=" << j
                        << " radius=" << radius << " measured=" << length << " normal length=" << nLength
                        << " normal dot radial=" << glm::dot(vert.normal, radial)
                        << " prev/next center distance=" << (r ? glm::length(frames[r].position - frames[r-1].position) : 0.0f)
                        << "/" << (r + 1u < frames.size() ? glm::length(frames[r+1].position - frames[r].position) : 0.0f)
                        << " prev/next tangent dot=" << (r && r + 1u < frames.size() ? glm::dot(frames[r-1].tangent, frames[r+1].tangent) : 1.0f)
                        << '\n';
                    return failCheck(__func__, __LINE__, verbose);
                }
                const float outward = glm::dot(vert.normal, radial / length);
                if (stats) {
                    ++stats->vertices;
                    if (outward <= 0.0f) ++stats->inward;
                    if (outward < stats->worstDot) {
                        stats->worstDot = outward; stats->radius = radius;
                        stats->path = path.id; stats->ring = r; stats->column = j;
                        stats->previousSpacing = r ? glm::length(frames[r].position - frames[r - 1u].position) : 0.0f;
                        stats->nextSpacing = r + 1u < frames.size() ? glm::length(frames[r + 1u].position - frames[r].position) : 0.0f;
                        stats->tangentDot = r && r + 1u < frames.size() ? glm::dot(frames[r - 1u].tangent, frames[r + 1u].tangent) : 1.0f;
                    }
                }
                if (strictNormals) {
                    // Independently reconstruct the realized finite-difference
                    // surface normal, including taper and folded corners.
                    const auto col = j == 8u ? 0u : j;
                    const auto left = col == 0u ? 7u : col - 1u;
                    const auto right = (col + 1u) % 8u;
                    const auto previous = r ? r - 1u : r;
                    const auto next = std::min(r + 1u, frames.size() - 1u);
                    const glm::dvec3 along = glm::dvec3(mesh.vertices[base + next * 9u + col].position) -
                                             glm::dvec3(mesh.vertices[base + previous * 9u + col].position);
                    const glm::dvec3 around = glm::dvec3(mesh.vertices[base + r * 9u + right].position) -
                                              glm::dvec3(mesh.vertices[base + r * 9u + left].position);
                    const auto cross = glm::cross(around, along);
                    const double crossLength = glm::length(cross);
                    const math::vec3 expected = std::isfinite(crossLength) && crossLength > 1e-15
                        ? math::vec3(cross / crossLength) : glm::normalize(radial);
                    if (!near(vert.normal, expected, 0.0001f)) {
                        if (verbose) std::cerr << "strict tube normal differs from realized surface at path="
                            << path.id << " ring=" << r << " column=" << j << '\n';
                        return failCheck(__func__, __LINE__, verbose);
                    }
                } else if (outward <= 0.0f) {
                    if (verbose) std::cerr << "legacy fixture tube normal points inward at path="
                        << path.id << " ring=" << r << " column=" << j << '\n';
                    return failCheck(__func__, __LINE__, verbose);
                }
            }
            if (!near(mesh.vertices[base + r * 9u].position, mesh.vertices[base + r * 9u + 8u].position)) return failCheck(__func__, __LINE__, verbose);
        }
        base += frames.size() * 9u + 2u;
    }
    if (base != mesh.vertices.size()) return failCheck(__func__, __LINE__, verbose);
    return true;
}
} // namespace

int main() {
    if (!checkTextureOrientation()) { std::cerr << "CPU texture orientation failed\n"; return failTest(__LINE__); }
    math2B::SampledPath2D path;
    path.domain.min = {-1.0f, -1.0f};
    path.domain.max = {1.0f, 1.0f};
    path.id = 17;
    path.samples = {{{-0.5f, 0.0f}, 0.01f, 0.0f},
                    {{0.0f, 0.0f}, 0.01f, 0.5f},
                    {{0.0f, 0.5f}, 0.01f, 1.0f}};
    const std::vector paths{path};
    patterns::PathGraphLoweringParams lowering;
    lowering.units = math2B::PatternGraphUnits::Meters;
    lowering.buildSpatialIndex2D = false;
    auto graph = patterns::lowerPathsToPatternGraph(paths, lowering, {});
    if (!graph) return failTest(__LINE__);
    geometry::TubeSweepParams params;
    params.radialSegments = 8u;
    params.splineSubdivisions = 2u;
    params.minRadius = 0.001f;
    const auto mesh = geometry::sweepPatternGraph(*graph, params);
    using namespace worlds::flow_study_diagnostics;
    const auto bentAlignment = measureTube(paths, *graph, mesh);
    if (!(bentAlignment.upperBound > 0.002 && bentAlignment.tubeToSourceObserved > 0.002 &&
          bentAlignment.sourceToTubeObserved > 0.0 && bentAlignment.upperBound >= bentAlignment.sourceToTubeObserved &&
          bentAlignment.upperBound >= bentAlignment.tubeToSourceObserved && bentAlignment.endpointError < 0.00001 &&
          std::abs(bentAlignment.capExtension - 0.0045) < 0.00001)) {
        std::cerr << "bent path bounds, endpoint, or cap diagnostics failed\n";
        return failTest(__LINE__);
    }
    auto explicitLegacy = params;
    explicitLegacy.centerlineMode = math2B::SplineCenterlineMode::CatmullRom;
    const auto legacyMesh = geometry::sweepPatternGraph(*graph, explicitLegacy);
    if (legacyMesh.indices != mesh.indices || legacyMesh.vertices.size() != mesh.vertices.size()) return failTest(__LINE__);
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i)
        if (mesh.vertices[i].position != legacyMesh.vertices[i].position ||
            mesh.vertices[i].normal != legacyMesh.vertices[i].normal) return failTest(__LINE__);
    auto linear = params;
    linear.centerlineMode = math2B::SplineCenterlineMode::Polyline;
    const auto linearMesh = geometry::sweepPatternGraph(*graph, linear);
    const auto linearResult = measureTube(paths, *graph, linearMesh, linear.centerlineMode);
    if (linearResult.upperBound > 0.002 || linearResult.endpointError > 0.00001) return failTest(__LINE__);
    auto taperedPath = path;
    taperedPath.samples[0].halfWidth = 0.004f;
    taperedPath.samples[1].halfWidth = 0.02f;
    taperedPath.samples[2].halfWidth = 0.009f;
    const std::vector tapered{taperedPath};
    const auto taperedGraph = patterns::lowerPathsToPatternGraph(tapered, lowering, {});
    if (!taperedGraph) return failTest(__LINE__);
    for (const auto mode : {math2B::SplineCenterlineMode::Polyline, math2B::SplineCenterlineMode::CatmullRom}) {
        auto sweep = params; sweep.centerlineMode = mode;
        const auto taperedMesh = geometry::sweepPatternGraph(*taperedGraph, sweep);
        if (!checkTubeSections(tapered, taperedMesh, mode)) return failTest(__LINE__);
        // With no strict admission compiler the legacy sweeper shades rings
        // radially even under taper; this is not the strict surface-normal path.
        std::vector<math2B::ParallelTransportSpline::ControlPoint> controls;
        for (const auto& sample : taperedPath.samples) controls.push_back({math::vec3(sample.position, 0), sample.halfWidth});
        const math2B::ParallelTransportSpline spline(std::move(controls), 2u, {0, 0, 1}, 0.0f, 4096u, mode);
        for (std::size_t r = 0; r < spline.samples().size(); ++r)
            for (std::size_t j = 0; j < 8u; ++j) {
                const auto& vertex = taperedMesh.vertices[r * 9u + j];
                if (!near(vertex.normal, glm::normalize(vertex.position - spline.samples()[r].position))) return failTest(__LINE__);
            }
        auto damaged = taperedMesh;
        damaged.vertices[10].position += math::vec3(0.003f, 0.003f, 0.003f);
        if (checkTubeSections(tapered, damaged, mode, false, false)) return failTest(__LINE__);
        damaged = taperedMesh;
        damaged.vertices[10].normal = -damaged.vertices[10].normal;
        if (checkTubeSections(tapered, damaged, mode, false, false)) return failTest(__LINE__);
    }
    geometry::GraphExtrudeParams reliefParams{};
    reliefParams.extrusionDepth = 0.012f;
    reliefParams.includeViaPads = false;
    reliefParams.joinMode = geometry::ReliefJoinMode::ChamferedMiter;
    reliefParams.maxMiterRatio = 2.0f;
    reliefParams.capOpenTerminals = true;
    const auto reliefFixture = geometry::extrudePatternGraphRelief(*taperedGraph, reliefParams);
    if (!checkRelief(tapered, reliefFixture)) return failTest(__LINE__);
    auto brokenRelief = reliefFixture;
    brokenRelief.vertices[16].position.x += 0.002f; // next edge's joint corner
    if (checkRelief(tapered, brokenRelief, false)) return failTest(__LINE__);
    brokenRelief = reliefFixture;
    brokenRelief.indices[0] = brokenRelief.indices[1];
    if (checkRelief(tapered, brokenRelief, false)) return failTest(__LINE__);
    auto acutePath = taperedPath;
    acutePath.samples[2].position = {-0.45f, 0.05f};
    const std::vector acute{acutePath};
    const auto acuteGraph = patterns::lowerPathsToPatternGraph(acute, lowering, {});
    if (!acuteGraph || !checkRelief(acute, geometry::extrudePatternGraphRelief(*acuteGraph, reliefParams))) return failTest(__LINE__);
    linear.maxChordError = 0.001f;
    try { (void)geometry::sweepPatternGraph(*graph, linear); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    linear.maxChordError = 0.0f;
    auto nonfinite = *graph;
    nonfinite.nodes[1].radius = std::numeric_limits<float>::quiet_NaN();
    try { (void)geometry::sweepPatternGraph(nonfinite, linear); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    auto truncated = mesh;
    truncated.vertices.pop_back();
    try { (void)measureTube(paths, *graph, truncated); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    auto corrupt = mesh;
    corrupt.indices[2] = corrupt.indices[0];
    try { (void)measureTube(paths, *graph, corrupt); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    auto wrongCap = mesh;
    wrongCap.vertices.back().position = 2.0f * graph->nodes.back().position - wrongCap.vertices.back().position;
    try { (void)measureTube(paths, *graph, wrongCap); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    auto omittedStrip = mesh;
    omittedStrip.indices.erase(omittedStrip.indices.begin(), omittedStrip.indices.begin() + 6);
    try { (void)measureTube(paths, *graph, omittedStrip); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    try { verifyGraph({}, {}); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}
    auto altered = *graph;
    altered.edges[0].to = 2u;
    try { verifyGraph(paths, altered); return failTest(__LINE__); }
    catch (const std::invalid_argument&) {}

    path.samples[2].position = {0.5f, 0.0f};
    const std::vector straight{path};
    graph = patterns::lowerPathsToPatternGraph(straight, lowering, {});
    if (!graph) return failTest(__LINE__);
    const auto straightMesh = geometry::sweepPatternGraph(*graph, params);
    const auto straightResult = measureTube(straight, *graph, straightMesh);
    if (straightResult.upperBound > 0.00001 || straightResult.endpointError > 0.00001) {
        std::cerr << "straight path unexpectedly deviates\n";
        return failTest(__LINE__);
    }
    // Exercise the actual fixed recipe and its scene metadata, not only the
    // diagnostic helper. Each independent request must retain the same motif.
    worlds::WorldIntent intent;
    intent.preset = worlds::WorldPreset::FlowRealizations;
    const auto policy = resolveGenerationPolicy(PerformanceTier::High, intent.density, false);
    const EmptyKeepoutField keepout(intent.floorY);
    // Compare the reusable source with the original fixed generator recipe,
    // and ensure its owned paths and provenance are independent per call.
    const auto prepared = worlds::prepareFlowMotif(intent.seed);
    auto second = worlds::prepareFlowMotif(intent.seed);
    patterns::FlowLinesParams sourceParams{};
    sourceParams.domain.min = {-1.0f, -1.0f};
    sourceParams.domain.max = {1.0f, 1.0f};
    sourceParams.seedColumns = sourceParams.seedRows = 3u;
    sourceParams.maxStepsPerLine = 48u;
    sourceParams.halfWidth = 0.014f;
    sourceParams.endpointWidthFraction = 0.4f;
    patterns::PatternGenerationLimits sourceLimits{};
    sourceLimits.maxPathSamples = 441u;
    sourceLimits.maxWorkUnits = 16'000'000u;
    sourceLimits.maxWorkingBytes = 12ull * 1024ull * 1024ull;
    const auto sourceSeed = SeedTree(intent.seed).child("pattern-study-flow-realizations-v1");
    const auto source = patterns::generateFlowLines(sourceParams, sourceSeed, sourceLimits);
    if (!source || prepared.paths.empty() || prepared.paths.size() > 9u ||
        prepared.nodeCount > 441u || prepared.edgeCount > 432u ||
        prepared.nodeCount != source->stats.pathSamples ||
        prepared.stats.workUnits != source->stats.workUnits ||
        prepared.stats.workingBytes != source->stats.workingBytes ||
        prepared.paths.size() != source->paths.size() ||
        prepared.semanticSha256 != worlds::prepared_flow_detail::flowMotifDigest(*source, sourceSeed.key()) ||
        prepared.semanticSha256 != second.semanticSha256 || prepared.provenance != second.provenance)
        return failTest(__LINE__);
    std::size_t nodes = 0u, edges = 0u;
    std::string provenance;
    for (std::size_t i = 0; i < prepared.paths.size(); ++i) {
        const auto& a = prepared.paths[i];
        const auto& b = source->paths[i];
        if (a.id != b.id || a.closed != b.closed || a.domain.min != b.domain.min ||
            a.domain.max != b.domain.max || a.samples.size() != b.samples.size()) return failTest(__LINE__);
        if (!provenance.empty()) provenance += ";";
        provenance += std::to_string(a.id) + ":" + std::to_string(nodes) + "+" +
            std::to_string(a.samples.size()) + "," + std::to_string(edges) + "+" +
            std::to_string(a.samples.size() - 1u);
        nodes += a.samples.size();
        edges += a.samples.size() - 1u;
        for (std::size_t j = 0; j < a.samples.size(); ++j)
            if (a.samples[j].position != b.samples[j].position || a.samples[j].halfWidth != b.samples[j].halfWidth ||
                a.samples[j].arcLength != b.samples[j].arcLength) return failTest(__LINE__);
    }
    if (nodes != prepared.nodeCount || edges != prepared.edgeCount || provenance != prepared.provenance) return failTest(__LINE__);
    second.paths.front().samples.front().halfWidth = 0.0f;
    if (prepared.paths.front().samples.front().halfWidth == 0.0f) return failTest(__LINE__);
    std::string motif, splineContent, splineWorldId, linearContent, linearWorldId;
    for (const auto mode : {worlds::PatternRealization::Triptych, worlds::PatternRealization::Texture,
                            worlds::PatternRealization::Relief, worlds::PatternRealization::Tube,
                            worlds::PatternRealization::TubePolyline}) {
        intent.realization = mode;
        const auto result = worlds::compileComposition(worlds::prepareWorldPlan(intent, policy), keepout);
        if (result.domains.size() != 1u) return failTest(__LINE__);
        const auto& metadata = result.domains.front().world.scene.metadata;
        const auto& scene = result.domains.front().world.scene;
        const auto object = [&](const char* name) -> const mgfx::scene::SceneObject* {
            for (const auto& item : scene.objects) if (item.name == name) return &item;
            return nullptr;
        };
        const auto hasMesh = [&](const mgfx::scene::SceneObject* item) {
            return item && item->mesh >= 0 && static_cast<std::size_t>(item->mesh) < scene.meshes.size();
        };
        if (mode == worlds::PatternRealization::Relief || mode == worlds::PatternRealization::Triptych) {
            const auto* item = object("flow_relief");
            if (!hasMesh(item) || !checkRelief(prepared.paths, scene.meshes[item->mesh])) return failTest(__LINE__);
        }
        if (mode == worlds::PatternRealization::Tube || mode == worlds::PatternRealization::TubePolyline || mode == worlds::PatternRealization::Triptych) {
            const auto* item = object("flow_tubes");
            const auto centerline = mode == worlds::PatternRealization::TubePolyline ? math2B::SplineCenterlineMode::Polyline : math2B::SplineCenterlineMode::CatmullRom;
            if (!hasMesh(item)) return failTest(__LINE__);
            const auto& tubeMesh = scene.meshes[item->mesh];
            TubeNormalStats normals;
            if (!checkTubeSections(prepared.paths, tubeMesh, centerline, true, true, &normals)) return failTest(__LINE__);
            auto damaged = tubeMesh;
            damaged.vertices[0].normal = -damaged.vertices[0].normal;
            if (checkTubeSections(prepared.paths, damaged, centerline, true, false)) return failTest(__LINE__);
            std::cout << "tube mode=" << static_cast<int>(mode) << " inward_normals=" << normals.inward
                      << "/" << normals.vertices << " worst_dot=" << normals.worstDot
                      << " path=" << normals.path << " ring=" << normals.ring << " column=" << normals.column
                      << " radius_m=" << normals.radius << " adjacent_center_spacing_m=" << normals.previousSpacing
                      << "," << normals.nextSpacing << " adjacent_tangent_dot=" << normals.tangentDot << '\n';
        }
        if (mode == worlds::PatternRealization::Texture || mode == worlds::PatternRealization::Triptych) {
            const auto* item = object("flow_texture_panel");
            if (!hasMesh(item) || item->material < 0 || static_cast<std::size_t>(item->material) >= scene.materials.size()) return failTest(__LINE__);
            const auto& vertices = scene.meshes[item->mesh].vertices;
            if (vertices.size() < 4u) return failTest(__LINE__);
            for (std::size_t i = 0; i < 4u; ++i) {
                const math::vec2 uv(i == 1u || i == 2u ? 1.0f : 0.0f, i >= 2u ? 1.0f : 0.0f);
                if (vertices[i].uv != uv || vertices[i].normal != math::vec3(0, 0, 1)) return failTest(__LINE__);
                const auto delta = vertices[i].position - vertices[0].position;
                if (!near(delta, math::vec3(2.0f * uv.x, 2.0f * uv.y, 0.0f))) return failTest(__LINE__);
            }
            const auto textureIndex = scene.materials[item->material].baseColor;
            if (textureIndex < 0 || static_cast<std::size_t>(textureIndex) >= scene.textures.size()) return failTest(__LINE__);
            const auto& texture = scene.textures[textureIndex];
            if (!texture.preparedPayload || texture.preparedPayload->width() != 256u || texture.preparedPayload->height() != 256u ||
                texture.wrapU != mgfx::scene::TextureSource::Wrap::ClampToEdge || texture.wrapV != mgfx::scene::TextureSource::Wrap::ClampToEdge ||
                texture.min != mgfx::scene::TextureSource::Filter::Linear || texture.mag != mgfx::scene::TextureSource::Filter::Linear ||
                texture.mip != mgfx::scene::TextureSource::MipFilter::Linear) return failTest(__LINE__);
        }
        const auto& digest = metadata.at("proc2B.flow_motif_sha256");
        if (motif.empty()) motif = digest;
        if (motif != digest || digest != prepared.semanticSha256 ||
            metadata.at("proc2B.flow_provenance_node_edge_ranges") != prepared.provenance ||
            metadata.at("proc2B.pattern_samples") != std::to_string(prepared.nodeCount) ||
            metadata.at("proc2B.flow_generator_work") != std::to_string(prepared.stats.workUnits)) return failTest(__LINE__);
        if (mode == worlds::PatternRealization::Triptych || mode == worlds::PatternRealization::Tube ||
            mode == worlds::PatternRealization::TubePolyline) {
            const double upper = std::stod(metadata.at("proc2B.flow_centerline_upper_bound_m"));
            const double forward = std::stod(metadata.at("proc2B.flow_source_to_tube_observed_m"));
            const double reverse = std::stod(metadata.at("proc2B.flow_tube_to_source_observed_m"));
            const double uncertainty = std::stod(metadata.at("proc2B.flow_centerline_uncertainty_m"));
            if (!std::isfinite(upper) || upper + 1e-8 < std::max(forward, reverse) ||
                std::abs(uncertainty - (upper - std::max(forward, reverse))) > 1e-8) return failTest(__LINE__);
            if (mode == worlds::PatternRealization::Tube) {
                splineContent = result.contentSha256;
                splineWorldId = result.domains.front().world.receipt.worldId;
            }
            if (mode == worlds::PatternRealization::TubePolyline) {
                if (upper > 0.002) return failTest(__LINE__);
                linearContent = result.contentSha256;
                linearWorldId = result.domains.front().world.receipt.worldId;
            }
            std::cout << "flow mode=" << static_cast<int>(mode) << " observed=" << forward << ","
                      << reverse << " upper=" << upper << " uncertainty=" << uncertainty << " m\n";
        } else if (metadata.contains("proc2B.flow_centerline_upper_bound_m")) return failTest(__LINE__);
    }
    if (splineContent.empty() || linearContent.empty() || splineContent == linearContent ||
        splineWorldId.empty() || linearWorldId.empty() || splineWorldId == linearWorldId) return failTest(__LINE__);
    return 0;
}

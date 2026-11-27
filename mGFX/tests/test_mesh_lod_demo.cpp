// Execute the demo's extracted cache declarations and complete frame callback
// with real FrameViews/threshold math and controlled draw/submit endpoints.
#include "mgfx/scene/MeshLodSelection.h"
#include <glm/gtc/matrix_transform.hpp>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace mgfx {
using MaterialHandle = int;
struct Mesh {};
struct Level { std::shared_ptr<Mesh> mesh = std::make_shared<Mesh>(); std::uint32_t triangles = 10; };
struct MeshLodGroup {
    static constexpr std::size_t kMaxLevels = 8;
    mutable int refreshes = 0;
    mutable float lastHeight = 0;
    std::array<Level, 2> data{};
    const auto& levels() const { return data; }
    std::vector<float> screenHeightTransitions(float pixelError, float height) const {
        ++refreshes;
        lastHeight = height;
        const std::array errors{0.1f};
        return scene::screenHeightsForPixelError(errors, pixelError, height);
    }
};
struct Loop {};
struct Engine { Loop loop; Loop& frameLoop() { return loop; } };
struct MeshLodAcceptance {
    int commits = 0;
    bool allowed = true;
    bool commitOnSubmit(Loop&) { ++commits; return allowed; }
};
struct Drawable {
    FrameViews views{};
    int selections = 0, draws = 0, lodDraws = 0, textCalls = 0;
    bool allowDraw = true;
    int failDraw = 0;
    float observedThreshold = -1.0f;
    math::vec4 observedTint{};
    const Mesh* observedMesh = nullptr;
    struct LodRecord { std::size_t level; const Mesh* mesh; math::vec4 tint; };
    std::vector<LodRecord> recorded;
    const FrameViews& frameViews() const { return views; }
    bool tryDrawMesh(const std::shared_ptr<Mesh>& mesh, MaterialHandle, const math::mat4&) {
        observedMesh = mesh.get();
        ++draws;
        return allowDraw && (failDraw == 0 || draws != failDraw);
    }
    void drawText(const char*, math::vec2, float) { ++textCalls; }
};
// Mock only the renderer-owned selection/draw boundaries, counting calls while
// making the empty policy select level zero just as the real selector does.
std::size_t selectMeshLodLevel(const MeshLodGroup&, const MeshLodAcceptance&, std::size_t placement,
                               const scene::MeshLodScreenPolicy& policy, const math::mat4&,
                               const FrameViews&) {
    return policy.coarsenScreenHeights.empty() ? 0U : placement % 2U;
}
// The extra counters are attached to the selector through the frame view owner.
Drawable* activeDraw = nullptr;
std::size_t countedSelect(const MeshLodGroup& group, const MeshLodAcceptance& acceptance,
                          std::size_t placement, const scene::MeshLodScreenPolicy& policy,
                          const math::mat4& model, const FrameViews& views) {
    ++activeDraw->selections;
    activeDraw->observedThreshold = policy.coarsenScreenHeights.empty()
        ? -1.0f : policy.coarsenScreenHeights[0];
    return selectMeshLodLevel(group, acceptance, placement, policy, model, views);
}
std::optional<std::size_t> drawMeshLodLevel(Drawable& draw, const MeshLodGroup& group,
                                            MeshLodAcceptance&, std::size_t, std::size_t level,
                                            MaterialHandle material, const math::mat4& model,
                                            const math::vec4& tint = math::vec4(1.0f)) {
    ++draw.lodDraws;
    draw.observedTint = tint;
    if (level >= group.levels().size() || !draw.tryDrawMesh(group.levels()[level].mesh, material, model))
        return std::nullopt;
    draw.recorded.push_back({level, draw.observedMesh, tint});
    return level;
}
std::optional<std::size_t> drawMeshLod(Drawable& draw, const MeshLodGroup& group,
                                       MeshLodAcceptance& acceptance, std::size_t placement,
                                       const scene::MeshLodScreenPolicy& policy, MaterialHandle material,
                                       const math::mat4& model, const math::vec4& tint = math::vec4(1.0f)) {
    const auto level = countedSelect(group, acceptance, placement, policy, model, draw.views);
    return drawMeshLodLevel(draw, group, acceptance, placement, level, material, model, tint);
}
}
using namespace mgfx;
// Count selections in both explicit and policy-based draw paths.
#define selectMeshLodLevel countedSelect

namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
bool near(float a, float b) { return std::abs(a - b) < 1e-6f; }
void run() {
    bool invalidBiasRejected = false;
    try {
        const float bias = std::numeric_limits<float>::infinity();
#include "cache.inc"
        (void)transitionHeight;
    } catch (const std::logic_error&) { invalidBiasRejected = true; }
    check(invalidBiasRejected, "invalid bias was not rejected");
    float pixelError = 1.0f, bias = 1.0f;
    bool noLod = false, tintLevels = false;
    MeshLodGroup knot;
#include "cache.inc"
    constexpr int kGrid = 9;
    constexpr float kSpacing = 6.0f;
    MeshLodAcceptance acceptance;
    const MaterialHandle knotMaterial = 1, ground = 2;
    const auto plane = std::make_shared<Mesh>();
    const std::array<math::vec4, MeshLodGroup::kMaxLevels> levelTint{
        math::vec4(1), math::vec4(0.3f, 1, 0.3f, 1)};
    double t = 0;
    std::array<std::uint32_t, MeshLodGroup::kMaxLevels> perLevel{};
    std::uint64_t submitted = 0, full = 0;
    Engine engine;
#include "callback.inc"
    Drawable draw;
    activeDraw = &draw;
    draw.views.count = 1;
    draw.views.views[0].sceneExtent = {1280, 720};
    draw.views.views[0].outputExtent = {3840, 2160};
    render(draw);
    check(knot.refreshes == 1 && knot.lastHeight == 720 && near(draw.observedThreshold, 2.0f / 72.0f),
          "720 scene-height calibration failed");
    check(draw.selections == 81 && draw.lodDraws == 81 && acceptance.commits == 1,
          "untinted selection count differs");
    draw.views.views[0].outputExtent = {800, 500};
    draw.views.views[0].sceneExtent.width = 900;
    render(draw);
    check(knot.refreshes == 1, "unchanged height regenerated thresholds");
    draw.views.views[0].sceneExtent.height = 1440;
    render(draw);
    check(knot.refreshes == 2 && knot.lastHeight == 1440 && near(draw.observedThreshold, 2.0f / 144.0f),
          "resize scene-height calibration failed");
    draw.views.count = 2;
    draw.views.views[1].sceneExtent = {600, 1800};
    render(draw);
    check(knot.refreshes == 3 && knot.lastHeight == 1800, "stereo maximum scene height failed");
    draw.views.views[1].sceneExtent.width = 0;
    render(draw);
    check(knot.refreshes == 3 && transitions.empty() && draw.observedThreshold == -1.0f,
          "invalid scene extent did not fall back to base");
    draw.views.count = 0;
    render(draw);
    check(transitions.empty() && knot.refreshes == 3, "empty view family did not stay at base");
    draw.views.count = static_cast<std::uint32_t>(draw.views.views.size() + 1);
    render(draw);
    check(transitions.empty() && knot.refreshes == 3, "overflow view family did not stay at base");
    draw.views.count = 1;
    draw.views.views[0].sceneExtent = {900, 720};
    draw.selections = 0;
    draw.recorded.clear();
    tintLevels = true;
    render(draw);
    check(knot.refreshes == 4 && draw.selections == 81 && draw.recorded.size() == 81,
          "tinted selection count differs");
    for (std::size_t i = 0; i < draw.recorded.size(); ++i) {
        const auto level = i % 2;
        check(draw.recorded[i].level == level && draw.recorded[i].mesh == knot.levels()[level].mesh.get() &&
              draw.recorded[i].tint == levelTint[level], "tinted mesh or tint differs from selected level");
    }
    noLod = true;
    acceptance.allowed = false;
    draw.views.views[0].sceneExtent.height = 2000;
    draw.selections = 0;
    const int priorCommits = acceptance.commits;
    render(draw);
    check(knot.refreshes == 4 && draw.selections == 0 && acceptance.commits == priorCommits,
          "no-lod mode performed policy or commit work");
    noLod = false;
    for (const bool tinted : {false, true}) {
        tintLevels = tinted;
        const int priorDraws = draw.draws, priorLodDraws = draw.lodDraws;
        const auto priorRecorded = draw.recorded.size();
        bool rejected = false;
        try { render(draw); } catch (const std::runtime_error& e) {
            rejected = std::string_view(e.what()) == "LOD commit capacity exhausted";
        }
        check(rejected && acceptance.commits == priorCommits + (tinted ? 2 : 1),
              "commit rejection was not propagated");
        check(draw.draws == priorDraws && draw.lodDraws == priorLodDraws &&
              draw.recorded.size() == priorRecorded,
              tinted ? "tinted commit rejection admitted geometry" :
                       "untinted commit rejection admitted geometry");
    }
    acceptance.allowed = true;
    tintLevels = false;
    draw.allowDraw = false;
    bool failed = false;
    try { render(draw); } catch (const std::runtime_error& e) { failed = std::string_view(e.what()) == "ground admission failed"; }
    // Settlement is armed before any drawing, including recordings that fail.
    check(failed && acceptance.commits == priorCommits + 3, "ground failure lost commit registration");
    draw.allowDraw = true;
    draw.draws = 0;
    draw.failDraw = 2;
    failed = false;
    try { render(draw); } catch (const std::runtime_error& e) { failed = std::string_view(e.what()) == "LOD admission failed"; }
    check(failed && acceptance.commits == priorCommits + 4, "LOD failure lost commit registration");
    draw.draws = 0;
    tintLevels = true;
    failed = false;
    try { render(draw); } catch (const std::runtime_error& e) { failed = std::string_view(e.what()) == "LOD admission failed"; }
    check(failed && acceptance.commits == priorCommits + 5, "tinted LOD failure lost commit registration");
}
}
int main() {
    try { run(); std::cout << "mesh LOD demo policy passed\n"; return 0; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

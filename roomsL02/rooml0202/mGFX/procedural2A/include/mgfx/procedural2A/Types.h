#pragma once

// Metres, radians, seconds and linear RGB throughout the generator. No renderer
// objects, host paths or gameplay types cross this boundary.
#include <cstdint>
#include <array>
#include <chrono>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include "mgfx/math/Types.h"
#include "mgfx/procedural2A/Config.h"

namespace mgfx::proc2a {
using math::vec2; using math::vec3; using math::vec4; using math::mat4;
using Id = std::uint64_t;
enum class Quality : std::uint8_t { Low, Med, High };
enum class WorldKind : std::uint8_t { Garden, Hangar, Forest };
enum class Pattern : std::uint8_t { Hex, Branch, Circuit, Mycelium, Cells };
enum class Surface : std::uint8_t { Metal, Wood, Stone, Sand, Leaf, Flower, Light, Hex };
enum class Representation : std::uint8_t { Texture, Ribbon, Tube };
enum class ErrorCode { InvalidRecipe, MissingCapability, Budget, Placement, Geometry, Cancelled };
struct Error { ErrorCode code; std::string message; };
struct Failure { Error error; }; // internal structured unwind, caught only at build boundary
[[noreturn]] void fail(ErrorCode, std::string_view);
struct Capability { std::string_view id; std::uint32_t version; bool available; };
std::span<const Capability> capabilities();
Id mix(Id value) noexcept;
Id seed(Id root, std::string_view domain, Id object = 0, std::uint32_t revision = 1) noexcept;
float unit(Id bits) noexcept; // exact top 24 unsigned bits / 2^24
bool finite(vec3) noexcept;

struct Limits {
    std::uint64_t uniqueTriangles=32000, expandedTriangles=96000, instances=768;
    std::uint64_t materials=16, textureBytes=8*1024*1024, transientBytes=96*1024*1024;
    std::uint64_t nodes=8192, edges=16384, work=8'000'000;
    std::uint32_t textureEdge=512, animationChannels=12, dynamicInstances=96, drawCommands=128;
};
Limits limitsFor(Quality);
enum class Phase : std::uint8_t { Layout, Pattern, Geometry, Surface, Compile, Count };
using PhaseTimes = std::array<double,static_cast<std::size_t>(Phase::Count)>;
struct WorkBudget {
    Limits limits;
    std::uint64_t work=0, nodes=0, edges=0;
    const bool* cancelled=nullptr; // cold synchronous caller-owned token
    // Conservative cumulative allocation allowance, including released scratch.
    // This bounds live payload as well, without claiming allocator/RSS telemetry.
    std::uint64_t allocationBytes=0;
    PhaseTimes phaseMs{};
    Phase activePhase=Phase::Layout;
    std::chrono::steady_clock::time_point phaseStarted=std::chrono::steady_clock::now();
    void spend(std::uint64_t count=1);
    void graph(std::size_t nodeCount, std::size_t edgeCount);
    void allocate(std::uint64_t bytes);
    void enterPhase(Phase) noexcept;
};
// Exclusive cold-path timing: nested graph generation is charged to Pattern,
// not also to its enclosing Geometry/Surface phase. Never part of any digest.
struct PhaseScope {
    WorkBudget& budget; Phase previous;
    PhaseScope(WorkBudget&w,Phase p):budget(w),previous(w.activePhase){w.enterPhase(p);}
    ~PhaseScope(){budget.enterPhase(previous);}
    PhaseScope(const PhaseScope&)=delete;
};
struct Box { vec3 min{}, max{}; };
bool overlaps(const Box&, const Box&) noexcept;
Box transformed(const Box&, const mat4&);
struct Chart { vec3 origin{}, u{1,0,0}, v{0,1,0}; vec2 extent{1}; };
struct GraphNode { Id id=0; vec3 position{}; float radius=.02f, distance=0; };
struct GraphEdge { std::uint32_t a=0,b=0; std::uint32_t layer=0; };
struct PatternGraph { std::vector<GraphNode> nodes; std::vector<GraphEdge> edges; };
struct FieldTile { std::uint32_t width=0,height=0; bool periodic=false; std::vector<float> values; };
struct Vertex { vec3 position{}, normal{0,1,0}; vec2 uv{}; vec4 color{1}; vec4 tangent{1,0,0,1}; };
struct Mesh { std::vector<Vertex> vertices; std::vector<std::uint32_t> indices; Box bounds{}; };
struct Prototype { Id id=0; Surface surface=Surface::Stone; Mesh mesh; };
struct Placement { Id id=0, prototype=0; mat4 transform{1}; vec4 tint{1}; bool dynamic=false; };
struct Anchor { Id id=0; vec3 root{}; Box reservation; };
struct Layout { Box bounds{}; std::vector<Box> keepouts, groundKeepouts; std::vector<Anchor> anchors; };
struct AnimationChannel { Id id=0; double period=9, phase=0; float min=.65f,max=1.0f; };
struct AnimationFrame { vec4 tint{1}; float emission=1; };
AnimationFrame evaluate(const AnimationChannel&, double seconds) noexcept;
struct Recipe {
    std::uint32_t schema=1, revision=1;
    std::string name="room03a-zen-v1";
    Id masterSeed=0x524f4f4d303341ull;
    Quality quality=Quality::High;
    WorldKind world=WorldKind::Garden;
    Pattern pattern=Pattern::Hex;
    Representation representation=Representation::Texture;
    float density=1, botanyDensity=1, ornamentDensity=1;
    float halfWidth=7, halfDepth=10, height=5, centerZ=-2, floorY=0;
    bool coreOnly=false, botany=true, breathe=false, starfield=false, reactionDiffusion=false;
    // Host supplies the entire swept play / sight envelope, not just root points.
    std::vector<Box> keepouts{{{-3,0,-6},{3,3.5f,3}}};
    std::vector<Box> groundKeepouts; // host-owned visible ground; terrain must not overlap
};
struct Report {
    Id recipeHash=0, moduleHash=0, layoutHash=0, outputHash=0;
    // SHA-256 of explicit canonical values; the 64-bit hashes above are only
    // convenient diagnostic/seed identities. Output excludes animation/time.
    std::string recipeSha256, modulesSha256, budgetSha256, layoutSha256;
    std::string outputSha256, animationSha256;
    std::uint64_t uniqueTriangles=0, expandedTriangles=0, instances=0;
    std::uint64_t textureBytes=0, transientBytes=0, work=0, nodes=0, edges=0;
    std::uint32_t materials=0, dynamicInstances=0;
    std::uint32_t requestedFeatures=0, admittedFeatures=0;
    bool saturated=false;
    double generationMs=0, compileMs=0;
    PhaseTimes phaseMs{};
    std::vector<std::string> textureSha256;
};
struct GeneratedWorld {
    Recipe recipe; Layout layout; std::vector<Prototype> prototypes;
    std::vector<Placement> placements; std::vector<AnimationChannel> animation;
    Report report;
};
void validate(const Recipe&, const Limits&);
void validate(const PatternGraph&, bool requireTree=false);
Id recipeIdentity(const Recipe&);
std::expected<GeneratedWorld,Error> generate(const Recipe&, const Limits&, const bool* cancelled=nullptr);
} // namespace mgfx::proc2a

// Actual JointMatrixArena and Engine::updateSkinning with minimal CPU owners.
#include "mgfx/scene/JointMatrixArena.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mgfx {
struct MaterialLibrary {};
namespace scene {
struct SceneHandle {
    MaterialLibrary* m_matLib = nullptr;
    JointPaletteLease jointPalette;
    std::uint32_t jointOffset = 0;
    std::uint32_t numJoints = 0;
};
}
struct Engine {
    std::unique_ptr<MaterialLibrary> m_materialLibrary = std::make_unique<MaterialLibrary>();
    std::shared_ptr<scene::JointMatrixArena> m_jointArena =
        std::make_shared<scene::JointMatrixArena>(16, 4);
    void updateSkinning(const scene::SceneHandle&, const std::vector<math::mat4>&);
};
#include "update_skinning.inc"
}

namespace {
using namespace mgfx;
unsigned checks = 0;

void check(bool value, const char* message) {
    ++checks;
    if (!value) throw std::runtime_error(message);
}

template<class Exception, class Function>
void rejects(Function&& fn, const char* message) {
    bool caught = false;
    try { fn(); } catch (const Exception&) { caught = true; }
    check(caught, message);
}

struct Snapshot {
    std::vector<std::byte> bytes;
    std::size_t size;
    std::uint64_t revision;
    std::uint32_t livePalettes;
    explicit Snapshot(const scene::JointMatrixArena& arena)
        : bytes(arena.matrices().size_bytes()), size(arena.matrices().size()),
          revision(arena.revision()), livePalettes(arena.livePalettes()) {
        if (!bytes.empty()) std::memcpy(bytes.data(), arena.matrices().data(), bytes.size());
    }
    bool matches(const scene::JointMatrixArena& arena) const {
        const auto actual = arena.matrices();
        return revision == arena.revision() && livePalettes == arena.livePalettes() &&
               actual.size() == size &&
               (bytes.empty() || std::memcmp(actual.data(), bytes.data(), bytes.size()) == 0);
    }
};

void exerciseAuthority() {
    Engine first, second;
    const std::vector<math::mat4> original{math::mat4(1.0f), math::mat4(2.0f)};
    const std::vector<math::mat4> replacement{math::mat4(3.0f)};
    scene::SceneHandle local, foreign;
    local.m_matLib = first.m_materialLibrary.get();
    foreign.m_matLib = second.m_materialLibrary.get();
    local.jointPalette = first.m_jointArena->allocate(original);
    foreign.jointPalette = second.m_jointArena->allocate(original);
    local.jointOffset = local.jointPalette.offset(); local.numJoints = local.jointPalette.count();
    foreign.jointOffset = foreign.jointPalette.offset(); foreign.numJoints = foreign.jointPalette.count();
    check(local.jointOffset == 0 && foreign.jointOffset == 0, "fixture offsets differ");
    const Snapshot beforeFirst(*first.m_jointArena), beforeSecond(*second.m_jointArena);
    const auto unchanged = [&] {
        check(beforeFirst.matches(*first.m_jointArena) && beforeSecond.matches(*second.m_jointArena),
              "rejected update mutated an arena");
    };

    rejects<std::invalid_argument>([&] { first.m_jointArena->update(foreign.jointPalette, replacement); },
                                   "foreign lease accepted by arena");
    unchanged();
    local.m_matLib = second.m_materialLibrary.get();
    rejects<std::invalid_argument>([&] { first.updateSkinning(local, replacement); },
                                   "foreign material owner accepted");
    unchanged();
    local.m_matLib = first.m_materialLibrary.get();
    foreign.m_matLib = first.m_materialLibrary.get();
    rejects<std::invalid_argument>([&] { first.updateSkinning(foreign, replacement); },
                                   "foreign lease accepted by Engine");
    unchanged();
    local.jointOffset = 1;
    rejects<std::invalid_argument>([&] { first.updateSkinning(local, replacement); },
                                   "tampered offset accepted");
    unchanged();
    local.jointOffset = 0;
    for (const std::uint32_t count : {0U, 1U, 3U}) {
        local.numJoints = count;
        rejects<std::invalid_argument>([&] { first.updateSkinning(local, replacement); },
                                       "tampered count accepted");
        unchanged();
    }
    local.numJoints = local.jointPalette.count();
    scene::SceneHandle missing;
    missing.m_matLib = first.m_materialLibrary.get();
    missing.numJoints = 2;
    bool missingRefused = false;
    try { first.updateSkinning(missing, replacement); }
    catch (const std::invalid_argument&) { throw std::runtime_error("missing lease reported wrong error"); }
    catch (const std::logic_error&) { missingRefused = true; }
    check(missingRefused, "missing live lease accepted");
    unchanged();
    const std::vector<math::mat4> overlong(3, math::mat4(4.0f));
    rejects<std::invalid_argument>([&] { first.updateSkinning(local, overlong); },
                                   "overlong update accepted");
    unchanged();

    first.updateSkinning(missing, {}); // Empty inputs remain no-ops even for invalid handles.
    missing.numJoints = 0;
    first.updateSkinning(missing, replacement);
    unchanged();
    first.updateSkinning(local, replacement);
    check(first.m_jointArena->revision() == beforeFirst.revision + 1 &&
          first.m_jointArena->matrices()[0] == replacement[0] &&
          first.m_jointArena->matrices()[1] == original[1], "valid prefix update failed");
    const Snapshot updated(*first.m_jointArena);
    first.updateSkinning(local, replacement);
    check(updated.matches(*first.m_jointArena) && beforeSecond.matches(*second.m_jointArena),
          "identical update changed revision or foreign arena");
}

void exerciseLeaseReuse() {
    auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
    const std::vector<math::mat4> original{math::mat4(1.0f)};
    const std::vector<math::mat4> changed{math::mat4(5.0f)};
    scene::JointPaletteLease missing;
    auto stale = arena->allocate(original);
    auto moved = std::move(stale);
    check(!stale && moved.offset() == 0, "fixture move failed");
    moved.reset();
    auto current = arena->allocate(original);
    check(current.offset() == 0, "fixture did not reuse offset");
    const Snapshot before(*arena);
    for (auto* lease : std::array{&missing, &stale, &moved}) {
        rejects<std::invalid_argument>([&] { arena->update(*lease, {}); },
                                       "empty update accepted invalid lease");
        rejects<std::invalid_argument>([&] { arena->update(*lease, changed); },
                                       "reused offset accepted invalid lease");
        check(before.matches(*arena), "invalid lease changed reused reservation");
    }
    arena->update(current, {});
    check(before.matches(*arena), "empty update changed live reservation");
    arena->update(current, changed);
    check(arena->revision() == before.revision + 1 && arena->matrices()[0] == changed[0],
          "live reused reservation rejected");
}

void exerciseOverlap() {
    const std::array<math::mat4, 4> input{
        math::mat4(1.0f), math::mat4(2.0f), math::mat4(3.0f), math::mat4(4.0f)};
    {
        auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
        auto first = arena->allocate(std::span(input).first(1));
        auto last = arena->allocate(std::span(input).subspan(1));
        check(first.offset() == 0 && last.offset() == 1, "right overlap setup failed");
        const auto revision = arena->revision();
        arena->update(last, arena->matrices().first(3));
        const std::array<math::mat4, 4> expected{input[0], input[0], input[1], input[2]};
        check(std::equal(arena->matrices().begin(), arena->matrices().end(), expected.begin()),
              "right overlap corrupted source");
        check(arena->revision() == revision + 1, "right overlap revision incorrect");
        const Snapshot before(*arena);
        arena->update(last, arena->matrices().subspan(1, 3));
        arena->update(last, {});
        const std::array<math::mat4, 3> identical{input[0], input[1], input[2]};
        arena->update(last, identical);
        check(before.matches(*arena), "self, empty or identical update changed arena");
    }
    {
        auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
        auto first = arena->allocate(std::span(input).first(3));
        auto last = arena->allocate(std::span(input).last(1));
        check(first.offset() == 0 && last.offset() == 3, "left overlap setup failed");
        const auto revision = arena->revision();
        arena->update(first, arena->matrices().subspan(1, 3));
        const std::array<math::mat4, 4> expected{input[1], input[2], input[3], input[3]};
        check(std::equal(arena->matrices().begin(), arena->matrices().end(), expected.begin()),
              "left overlap corrupted source");
        check(arena->revision() == revision + 1, "left overlap revision incorrect");
    }
}

void exerciseAliasedAllocation() {
    const std::array<math::mat4, 2> values{math::mat4(1.0f), math::mat4(2.0f)};
    {
        auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
        auto first = arena->allocate(values);
        const Snapshot before(*arena);
        rejects<std::invalid_argument>([&] { (void)arena->allocate(arena->matrices().subspan(1, 1)); },
                                       "self-backed tail allocation accepted");
        check(before.matches(*arena), "self-backed tail allocation mutated arena");
        auto external = arena->allocate(values);
        check(first.offset() == 0 && external.offset() == 2 && arena->livePalettes() == 2,
              "external tail allocation failed after refusal");
        const std::array<math::mat4, 1> replacement{math::mat4(7.0f)};
        const auto revision = arena->revision();
        arena->update(external, replacement);
        check(arena->matrices()[2] == replacement[0] && arena->matrices()[3] == values[1] &&
              arena->revision() == revision + 1, "external prefix update failed after refusal");
    }
    {
        auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
        auto first = arena->allocate(std::span(values).first(1));
        auto hole = arena->allocate(std::span(values).first(1));
        auto last = arena->allocate(std::span(values).last(1));
        check(first.offset() == 0 && hole.offset() == 1 && last.offset() == 2, "hole setup failed");
        hole.reset();
        const Snapshot before(*arena);
        rejects<std::invalid_argument>([&] { (void)arena->allocate(arena->matrices().subspan(2, 1)); },
                                       "self-backed hole allocation accepted");
        check(before.matches(*arena), "self-backed hole allocation mutated arena");
        auto reused = arena->allocate(std::span(values).last(1));
        check(reused.offset() == 1 && arena->matrices()[1] == values[1],
              "self-backed refusal consumed reusable hole");
    }
}

void exerciseFinitePreflight() {
    const std::array<math::mat4, 2> original{math::mat4(1.0f), math::mat4(2.0f)};
    const std::array<float, 3> invalid{
        std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(),
        -std::numeric_limits<float>::infinity()};
    for (float bad : invalid) {
        auto candidate = original;
        candidate[0] = math::mat4(3.0f);
        candidate[1][3][2] = bad; // Late element after an otherwise changed prefix.
        {
            auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
            auto live = arena->allocate(original);
            const Snapshot before(*arena);
            rejects<std::invalid_argument>([&] { arena->update(live, candidate); },
                                           "nonfinite update accepted");
            check(before.matches(*arena), "nonfinite update mutated arena");
            rejects<std::invalid_argument>([&] { (void)arena->allocate(candidate); },
                                           "nonfinite tail allocation accepted");
            check(before.matches(*arena), "nonfinite tail allocation mutated arena");
            auto external = arena->allocate(original);
            check(external.offset() == 2, "nonfinite refusal consumed tail");
        }
        {
            auto arena = std::make_shared<scene::JointMatrixArena>(8, 4);
            auto first = arena->allocate(std::span(original).first(1));
            auto hole = arena->allocate(original);
            auto last = arena->allocate(std::span(original).last(1));
            check(first.offset() == 0 && hole.offset() == 1 && last.offset() == 3,
                  "nonfinite hole setup failed");
            hole.reset();
            const Snapshot before(*arena);
            rejects<std::invalid_argument>([&] { (void)arena->allocate(candidate); },
                                           "nonfinite hole allocation accepted");
            check(before.matches(*arena), "nonfinite hole allocation mutated arena");
            auto reused = arena->allocate(original);
            check(reused.offset() == 1 && arena->matrices()[1] == original[0] &&
                  arena->matrices()[2] == original[1], "nonfinite refusal consumed reusable hole");
        }
    }
}

void exerciseUnownedAllocation() {
    scene::JointMatrixArena arena(8, 4);
    const std::array<math::mat4, 2> input{math::mat4(1.0f), math::mat4(2.0f)};
    const Snapshot before(arena);
    rejects<std::bad_weak_ptr>([&] { (void)arena.allocate(input); }, "unowned allocation accepted");
    check(before.matches(arena), "unowned allocation mutated arena");
}
}

int main() try {
    exerciseAuthority();
    exerciseLeaseReuse();
    exerciseOverlap();
    exerciseAliasedAllocation();
    exerciseFinitePreflight();
    exerciseUnownedAllocation();
    std::printf("Joint palette authority: %u checks passed\n", checks);
    return 0;
} catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL: %s\n", error.what());
    return 1;
}

#include <cstdio>
#include <cstddef>
#include <cstdlib>
#include <memory>
#include <new>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

#include "LightRegistryUpdate.h"

namespace {
bool failAllocation = false;
std::ptrdiff_t allocationsBeforeFailure = -1;
}

void* operator new(std::size_t size) {
    if (failAllocation || allocationsBeforeFailure == 0) throw std::bad_alloc();
    if (allocationsBeforeFailure > 0) --allocationsBeforeFailure;
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace {
using mgfx::pbr::LightDescriptor;
using mgfx::pbr::LightKind;
using mgfx::pbr::LightSourceRegistry;

void require(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "light registry update contract: %s\n", message); std::abort(); }
}

LightDescriptor light(LightKind kind, std::string name) {
    LightDescriptor result;
    result.kind = kind;
    result.label = std::move(name);
    return result;
}

bool sameVector(const mgfx::math::vec3& a, const mgfx::math::vec3& b) {
    return a.x == b.x && a.y == b.y && a.z == b.z;
}

bool sameLight(const LightDescriptor& a, const LightDescriptor& b) {
    return a.kind == b.kind && sameVector(a.positionOrDirection, b.positionOrDirection) &&
        sameVector(a.color, b.color) && a.radiance == b.radiance &&
        sameVector(a.spotDirection, b.spotDirection) &&
        a.innerConeRadians == b.innerConeRadians && a.outerConeRadians == b.outerConeRadians &&
        a.rangeMeters == b.rangeMeters && a.falloffExponent == b.falloffExponent &&
        sameVector(a.rightVector, b.rightVector) && sameVector(a.upVector, b.upVector) &&
        a.width == b.width && a.height == b.height && a.isStatic == b.isStatic &&
        a.label == b.label && a.castsShadow == b.castsShadow;
}

bool sameRegistry(const LightSourceRegistry& a, const LightSourceRegistry& b) {
    if (a.activeCount != b.activeCount) return false;
    for (std::size_t i = 0; i < a.slots.size(); ++i)
        if (!sameLight(a.slots[i], b.slots[i])) return false;
    return true;
}

void wholeRegistryContract() {
    auto registry = std::make_unique<LightSourceRegistry>();
    registry->slots[7] = light(LightKind::Spot, "previous spot");
    registry->slots[7].radiance = 3.0f;
    registry->slots[7].castsShadow = true;
    registry->slots[4095] = light(LightKind::None, "previous inactive tail");
    registry->slots[4095].isStatic = true;
    registry->activeCount = 1;
    auto previous = std::make_unique<LightSourceRegistry>(*registry);

    auto source = std::make_unique<LightSourceRegistry>();
    source->slots[0] = light(LightKind::Directional, std::string(256, 'a'));
    source->slots[0].color = {0.25f, 0.5f, 0.75f};
    source->slots[10] = light(LightKind::Point, std::string(256, 'b'));
    source->slots[10].rangeMeters = 42.0f;
    source->slots[4095] = light(LightKind::None, "new inactive tail");
    source->slots[4095].width = 12.0f;
    source->activeCount = 2;
    auto expected = std::make_unique<LightSourceRegistry>(*source);
    std::vector<LightDescriptor> scratch;

    bool failed = false;
    try {
        allocationsBeforeFailure = 0;
        mgfx::detail::replaceWholeLightRegistry(*registry, *source, scratch);
    } catch (const std::bad_alloc&) { failed = true; }
    allocationsBeforeFailure = -1;
    require(failed && scratch.empty() && sameRegistry(*registry, *previous),
            "scratch allocation failure must preserve every registry slot");

    // Preallocate the vector so the first allocation copies slot 0's long
    // label and the second fails at slot 10, after preparation has begun.
    scratch.resize(mgfx::pbr::kMaxLightSlots);
    failed = false;
    try {
        allocationsBeforeFailure = 1;
        mgfx::detail::replaceWholeLightRegistry(*registry, *source, scratch);
    } catch (const std::bad_alloc&) { failed = true; }
    allocationsBeforeFailure = -1;
    require(failed && scratch[0].label == source->slots[0].label &&
            scratch[10].label.empty() && sameRegistry(*registry, *previous) &&
            sameRegistry(*source, *expected),
            "mid-copy allocation failure must preserve registry and source");

    mgfx::detail::replaceWholeLightRegistry(*registry, *source, scratch);
    require(sameRegistry(*registry, *expected),
            "successful full publication must preserve sparse slot metadata");
    mgfx::detail::replaceWholeLightRegistry(*registry, *registry, scratch);
    require(sameRegistry(*registry, *expected),
            "self-aliased full publication must preserve the registry");

    mgfx::detail::replaceWholeLightRegistry(*registry, *previous, scratch);
    require(sameRegistry(*registry, *previous),
            "reused scratch must support another complete replacement");
    const std::vector<LightDescriptor> shortRig{light(LightKind::Point, "short")};
    const auto span = mgfx::detail::replaceLightRegistry(*registry, registry->slots.size(), shortRig);
    auto shortExpected = std::make_unique<LightSourceRegistry>();
    shortExpected->slots[0] = shortRig[0];
    shortExpected->activeCount = 1;
    require(span == 1 && sameRegistry(*registry, *shortExpected),
            "short replacement after full publication must clear the entire tail");
}
} // namespace

int main() {
    wholeRegistryContract();
    auto registry = std::make_unique<LightSourceRegistry>();
    auto& slots = registry->slots;
    // A full-registry publication may contain metadata even in a None slot.
    slots[4095] = light(LightKind::None, "inactive-tail");
    slots[100] = light(LightKind::Spot, "old");
    registry->activeCount = 1;
    std::vector<LightDescriptor> input{
        light(LightKind::Directional, "sun"),
        light(LightKind::None, "reserved"),
        light(LightKind::Point, "accent")};
    auto span = mgfx::detail::replaceLightRegistry(*registry, slots.size(), input);
    require(span == 3 && registry->activeCount == 2 && slots[1].label == "reserved" &&
            slots[2].label == "accent" && slots[100].kind == LightKind::None &&
            slots[4095].label.empty(), "full registry replacement or sparse slots failed");

    input.resize(1);
    span = mgfx::detail::replaceLightRegistry(*registry, span, input);
    require(span == 1 && registry->activeCount == 1 && slots[1].label.empty() &&
            slots[2].kind == LightKind::None && slots[2].label.empty(),
            "shrinking must clear active and inactive tail slots");
    input.push_back(light(LightKind::Spot, "new"));
    span = mgfx::detail::replaceLightRegistry(*registry, span, input);
    require(span == 2 && registry->activeCount == 2 && slots[1].label == "new",
            "growing a replacement must publish new slots");

    // The source can borrow the registry: copying must finish before mutation.
    span = mgfx::detail::replaceLightRegistry(*registry, span,
        std::span<const LightDescriptor>(slots.data() + 1, 1));
    require(span == 1 && registry->activeCount == 1 && slots[0].label == "new" &&
            slots[1].kind == LightKind::None, "aliased input must be copied before publication");

    input.assign(1, light(LightKind::Point, std::string(256, 'x')));
    bool allocationFailed = false;
    try {
        failAllocation = true;
        (void)mgfx::detail::replaceLightRegistry(*registry, span, input);
    } catch (const std::bad_alloc&) { allocationFailed = true; }
    failAllocation = false;
    require(allocationFailed && registry->activeCount == 1 && slots[0].label == "new",
            "allocation failure must retain the previous registry");

    input.resize(mgfx::pbr::kMaxLightSlots + 1);
    bool rejected = false;
    try { (void)mgfx::detail::replaceLightRegistry(*registry, span, input); }
    catch (const std::length_error&) { rejected = true; }
    require(rejected && registry->activeCount == 1 && slots[0].label == "new",
            "oversized input must reject before publication");
    span = mgfx::detail::replaceLightRegistry(*registry, span, {});
    require(span == 0 && registry->activeCount == 0 && slots[0].label.empty() &&
            slots[0].kind == LightKind::None, "empty input must clear previous contents");
    std::puts("light registry update contract passed");
}

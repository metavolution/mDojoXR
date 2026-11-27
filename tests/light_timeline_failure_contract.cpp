#include "mgfx/pbr/LightRigTimeline.h"
#include "mgfx/pbr/LightTimeline.h"
#include "mgfx/pbr/TimelineDriver.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
thread_local bool rejectAllocations = false;
struct RejectAllocations {
    RejectAllocations() { rejectAllocations = true; }
    ~RejectAllocations() { rejectAllocations = false; }
};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <typename F>
void requireAllocationFailure(F&& call) {
    bool caught = false;
    try {
        RejectAllocations reject;
        std::forward<F>(call)();
    } catch (const std::bad_alloc&) {
        caught = true;
    }
    require(caught, "expected an observable allocation failure");
}

struct PhaseTimeline {
    bool* failSample;
    float cycleSpan() const { return 1.0f; }
    float sample(float t) const {
        if (*failSample) throw std::bad_alloc();
        return t;
    }
};
}

void* operator new(std::size_t size) {
    if (rejectAllocations) throw std::bad_alloc();
    if (void* p = std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

int main() {
    using namespace mgfx::pbr;
    try {
        LightDescriptor light;
        light.label = std::string(256, 'L');
        LightDescriptor other = light;
        other.radiance = 3.0f;
        requireAllocationFailure([&] { (void)blendLight(light, other, 0.5f); });
        require(blendLight(light, other, 0.5f).radiance == 2.0f,
                "blend must recover after allocation failure");

        LightMorph morph;
        morph.from = light;
        morph.to = other;
        requireAllocationFailure([&] { (void)morph.tick(0.5f); });
        require(morph.elapsedSeconds == 0.0f, "failed morph sample advanced its phase");
        require(morph.tick(0.5f).radiance == 2.0f && morph.elapsedSeconds == 0.5f,
                "morph retry must sample and commit the intended phase");

        LightTimeline timeline;
        timeline.add(0.0f, light);
        timeline.add(1.0f, other);
        requireAllocationFailure([&] { (void)timeline.sample(0.0f); });
        requireAllocationFailure([&] { (void)timeline.sample(0.5f); });
        requireAllocationFailure([&] { (void)blendTimelines(timeline, timeline, 0.5f, 0.5f); });
        require(timeline.sample(0.0f).label == light.label,
                "timeline must retain its source after failure");

        // Keep the 4096-slot registries and timelines off the caller's stack.
        auto rig = std::make_unique<LightSourceRegistry>();
        rig->slots[0] = light;
        auto rigTimeline = std::make_unique<LightRigTimeline>();
        rigTimeline->add(0.0f, *rig);
        requireAllocationFailure([&] { (void)rigTimeline->sample(0.0f); });
        requireAllocationFailure([&] { (void)blendRegistry(*rig, *rig, 0.5f); });
        requireAllocationFailure([&] { (void)blendRigTimelines(*rigTimeline, *rigTimeline, 0.0f, 0.0f); });
        require(rigTimeline->sample(0.0f).slots[0].label == light.label,
                "rig timeline must retain its source after failure");

        auto rigDriver = std::make_unique<TimelineDriver<LightRigTimeline>>();
        unsigned deliveries = 0;
        rigDriver->install(std::move(*rigTimeline), 1.0f,
            [&](const LightSourceRegistry&) { ++deliveries; });
        requireAllocationFailure([&] {
            rigDriver->advance(0.25f, [&](const LightSourceRegistry&) { ++deliveries; });
        });
        require(deliveries == 1, "failed rig sampling must not publish a candidate");
        rigDriver->advance(0.25f, [&](const LightSourceRegistry&) { ++deliveries; });
        require(deliveries == 2, "rig driver must recover after a failed sample");

        bool failSample = false;
        TimelineDriver<PhaseTimeline> driver;
        float published = -1.0f;
        driver.install(PhaseTimeline{&failSample}, 1.0f, [&](float value) { published = value; });
        require(published == 0.0f, "installation did not publish initial phase");
        failSample = true;
        bool caught = false;
        try { driver.advance(0.25f, [&](float value) { published = value; }); }
        catch (const std::bad_alloc&) { caught = true; }
        require(caught && published == 0.0f, "sample failure must propagate without publication");
        failSample = false;
        caught = false;
        try { driver.advance(0.25f, [](float) { throw std::bad_alloc(); }); }
        catch (const std::bad_alloc&) { caught = true; }
        require(caught && published == 0.0f, "sink failure must propagate without advancing phase");
        driver.advance(0.25f, [&](float value) { published = value; });
        require(published == 0.25f, "retry did not retain the previous phase");
        std::cout << "PASS: light timeline allocation failure and retry contract\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}

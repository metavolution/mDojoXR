#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureFractalCatalog.h"
#include "SculptureGpuAbi.h"
#include "SculptureModulator.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <string_view>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[ChaosAttractor] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Fractal Catalog & JIT OpenCL Code Resolution
    // -------------------------------------------------------------------------
    {
        if (SculptureFractalCatalog::getInnerName(27) != "lorenz") {
            return fail("Catalog inner 27 name != lorenz");
        }
        if (SculptureFractalCatalog::getInnerName(28) != "rossler") {
            return fail("Catalog inner 28 name != rossler");
        }
        if (SculptureFractalCatalog::getInnerName(29) != "aizawa") {
            return fail("Catalog inner 29 name != aizawa");
        }
        if (SculptureFractalCatalog::getInnerName(30) != "chen") {
            return fail("Catalog inner 30 name != chen");
        }

        auto clLorenz = SculptureFractalCatalog::getInnerClCode(27);
        if (clLorenz.find("10.0f") == std::string_view::npos || clLorenz.find("28.0f") == std::string_view::npos) {
            return fail("Catalog inner 27 CL code missing Lorenz parameters");
        }

        auto clRossler = SculptureFractalCatalog::getInnerClCode(28);
        if (clRossler.find("0.08f") == std::string_view::npos) {
            return fail("Catalog inner 28 CL code missing Rossler parameters");
        }

        auto clAizawa = SculptureFractalCatalog::getInnerClCode(29);
        if (clAizawa.find("3.5f") == std::string_view::npos) {
            return fail("Catalog inner 29 CL code missing Aizawa parameters");
        }

        auto clChen = SculptureFractalCatalog::getInnerClCode(30);
        if (clChen.find("3.5f") == std::string_view::npos) {
            return fail("Catalog inner 30 CL code missing Chen parameters");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: GPU ABI ID Alignment & Contracts
    // -------------------------------------------------------------------------
    {
        if (gpu_abi::innerId(InnerMap::LorenzAttractor) != 27U) {
            return fail("gpu_abi::innerId(LorenzAttractor) != 27");
        }
        if (gpu_abi::innerId(InnerMap::RosslerAttractor) != 28U) {
            return fail("gpu_abi::innerId(RosslerAttractor) != 28");
        }
        if (gpu_abi::innerId(InnerMap::AizawaAttractor) != 29U) {
            return fail("gpu_abi::innerId(AizawaAttractor) != 29");
        }
        if (gpu_abi::innerId(InnerMap::ChenAttractor) != 30U) {
            return fail("gpu_abi::innerId(ChenAttractor) != 30");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: CPU Reference Oracle Stability & Bounded Orbits
    // -------------------------------------------------------------------------
    {
        const std::array<InnerMap, 4> attractors = {
            InnerMap::LorenzAttractor,
            InnerMap::RosslerAttractor,
            InnerMap::AizawaAttractor,
            InnerMap::ChenAttractor
        };

        for (auto inner : attractors) {
            SculptureProgramParams params{};
            params.inner = inner;
            params.feedbackIterations = 5;
            params.enable4D = 1U;
            SculptureProgram prog(params);

            const auto snapshot = prog.evaluate(1.2f, 0.4f);
            std::size_t activeCount = 0;
            for (const auto& s : snapshot.samples) {
                if (s.radius > 0.0f) {
                    activeCount++;
                    if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                        return fail("Chaos attractor produced non-finite sample coordinate");
                    }
                    float r = std::sqrt(s.x * s.x + s.y * s.y + s.z * s.z);
                    if (r > 15.0f) {
                        return fail("Chaos attractor sample drifted beyond bounding sphere");
                    }
                }
            }

            if (activeCount == 0) {
                return fail("Chaos attractor evaluation produced 0 active samples");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Signature Preset 16 ("Nonlinear Chaos Nexus")
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 15) {
            return fail("Preset count < 15");
        }

        const auto& p16 = presets[14];
        if (p16.name != "Nonlinear Chaos Nexus") {
            return fail("Preset 16 name != 'Nonlinear Chaos Nexus'");
        }
        if (p16.params.inner != InnerMap::LorenzAttractor) {
            return fail("Preset 16 inner map != LorenzAttractor");
        }
        if (p16.params.innerB != InnerMap::AizawaAttractor) {
            return fail("Preset 16 innerB map != AizawaAttractor");
        }

        SculptureProgram prog(p16.params);
        const auto snap = prog.evaluate(0.5f, 0.5f);
        if (snap.samples.empty()) {
            return fail("Preset 16 snapshot empty");
        }

        // Test deterministic reproducibility
        const auto snap2 = prog.evaluate(0.5f, 0.5f);
        for (std::size_t i = 0; i < 100; ++i) {
            if (std::abs(snap.samples[i].x - snap2.samples[i].x) > 1e-6f ||
                std::abs(snap.samples[i].y - snap2.samples[i].y) > 1e-6f ||
                std::abs(snap.samples[i].z - snap2.samples[i].z) > 1e-6f) {
                return fail("Preset 16 non-deterministic evaluation divergence");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Homotopy Transition & Modulation Mutation
    // -------------------------------------------------------------------------
    {
        SculptureProgramParams sourceParams{};
        sourceParams.inner = InnerMap::LorenzAttractor;
        SculptureProgramParams targetParams{};
        targetParams.inner = InnerMap::RosslerAttractor;

        SculptureProgramParams blended = blendProgramParams(sourceParams, targetParams, 0.5f);
        if (blended.inner != InnerMap::LorenzAttractor || blended.innerB != InnerMap::RosslerAttractor) {
            return fail("Homotopy blend failed to crossfade inner maps to dual slots");
        }

        SculptureMutator mutator(12345);
        SculptureProgramParams mutated = mutator.mutate(sourceParams, 0.5f);
        if (!std::isfinite(mutated.topologyBlend) || mutated.topologyBlend < 0.0f || mutated.topologyBlend > 1.0f) {
            return fail("Mutator produced invalid topologyBlend range");
        }
    }

    std::printf("[ChaosAttractor] All checks PASSED.\n");
    return 0;
}

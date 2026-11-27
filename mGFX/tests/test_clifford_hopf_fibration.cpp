#include "SculptureProgram.h"
#include "SculpturePresets.h"
#include "SculptureFractalCatalog.h"
#include "SculptureFrameProducer.h"
#include "SculptureModulator.h"

#include <cmath>
#include <cstdio>
#include <vector>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[CliffordHopf] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Clifford Hopf Fibration Catalog & JIT Kernel Parity
    // -------------------------------------------------------------------------
    {
        if (SculptureFractalCatalog::getInnerName(26) != "clifford_hopf") {
            return fail("Catalog inner 26 name != clifford_hopf");
        }

        const auto clCode = SculptureFractalCatalog::getInnerClCode(26);
        if (clCode.find("r1_sq") == std::string_view::npos || clCode.find("cos") == std::string_view::npos) {
            return fail("Catalog inner 26 CL code missing Clifford Hopf fibration formulation");
        }

        // Test CPU reference oracle execution with CliffordHopf
        SculptureProgramParams params{};
        params.inner = InnerMap::CliffordHopf;
        params.innerB = InnerMap::Sinh;
        params.topologyBlend = 0.5f;
        params.enable4D = 1U;
        SculptureProgram program(params);

        const auto snapshot = program.evaluate(1.0f, 0.5f);
        std::size_t activeCount = 0;
        for (const auto& s : snapshot.samples) {
            if (s.radius > 0.0f) {
                activeCount++;
                if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                    return fail("Clifford Hopf sample has non-finite coordinate");
                }
            }
        }

        if (activeCount == 0) {
            return fail("Clifford Hopf evaluation produced 0 active samples");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Lockless Staging Ring Buffer & Monotonic Atomic Fences
    // -------------------------------------------------------------------------
    {
        auto stagingRing = std::make_unique<SculptureStagingRing<gpu_abi::PackedSculptureSnapshot, 3>>();
        if (stagingRing->capacity() != 3) {
            return fail("Staging ring capacity != 3");
        }

        uint64_t genRead = 0;
        if (stagingRing->readLatest(&genRead) != nullptr) {
            return fail("Uninitialized staging ring returned non-null read pointer");
        }

        // Write generation 1 to slot 0
        auto snap1 = std::make_unique<gpu_abi::PackedSculptureSnapshot>();
        snap1->activeInstanceCount = 100;
        stagingRing->write(0, *snap1, 1);

        const auto* read1 = stagingRing->readLatest(&genRead);
        if (!read1 || genRead != 1 || read1->activeInstanceCount != 100) {
            return fail("Staging ring failed to read latest generation 1");
        }

        // Write generation 2 to slot 1
        auto snap2 = std::make_unique<gpu_abi::PackedSculptureSnapshot>();
        snap2->activeInstanceCount = 200;
        stagingRing->write(1, *snap2, 2);

        const auto* read2 = stagingRing->readLatest(&genRead);
        if (!read2 || genRead != 2 || read2->activeInstanceCount != 200) {
            return fail("Staging ring failed to read latest generation 2");
        }

        // Wrap around ring: write generation 3 to slot 2, then gen 4 to slot 0
        auto snap3 = std::make_unique<gpu_abi::PackedSculptureSnapshot>();
        snap3->activeInstanceCount = 300;
        stagingRing->write(2, *snap3, 3);

        auto snap4 = std::make_unique<gpu_abi::PackedSculptureSnapshot>();
        snap4->activeInstanceCount = 400;
        stagingRing->write(3, *snap4, 4); // slotIndex 3 % 3 = 0

        const auto* read4 = stagingRing->readLatest(&genRead);
        if (!read4 || genRead != 4 || read4->activeInstanceCount != 400) {
            return fail("Staging ring failed to read wrap-around generation 4");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Preset 15 Definition & Modulation Matrix Integration
    // -------------------------------------------------------------------------
    {
        const auto presets = sculpturePresets();
        if (presets.size() < 14) {
            return fail("kPresets size < 14 (Preset missing)");
        }

        const auto& p15 = presets[13];
        if (p15.name != "Clifford Hopf Fibration Continuum") {
            return fail("Preset 15 name mismatch");
        }

        if (p15.params.inner != InnerMap::CliffordHopf) {
            return fail("Preset 15 inner != CliffordHopf");
        }

        if (p15.params.enable4D != 1U) {
            return fail("Preset 15 enable4D != 1");
        }

        // Verify parameter blending
        const auto& p1 = presets[0];
        auto blended = blendProgramParams(p1.params, p15.params, 0.5f);
        if (blended.volumetricDensityScale <= 0.0f) {
            return fail("blended parameters failed to interpolate volumetric density");
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: Higher-Dimensional Output Modes Invariants (Modes 0..6)
    // -------------------------------------------------------------------------
    {
        for (std::uint32_t mode = 0; mode <= 6; ++mode) {
            SculptureProgramParams params{};
            params.inner = InnerMap::CliffordHopf;
            params.outputMode = mode;
            params.outputModeB = (mode + 1) % 7;
            params.topologyBlend = 0.35f;
            SculptureProgram program(params);

            const auto snapshot = program.evaluate(1.0f, 0.5f);
            std::size_t activeCount = 0;
            for (const auto& s : snapshot.samples) {
                if (s.radius > 0.0f) {
                    activeCount++;
                    if (!std::isfinite(s.x) || !std::isfinite(s.y) || !std::isfinite(s.z)) {
                        return fail("Output mode produced non-finite sample coordinates");
                    }
                    if (std::abs(s.x) > 50.0f || std::abs(s.y) > 50.0f || std::abs(s.z) > 50.0f) {
                        return fail("Output mode produced out-of-bounds sample coordinates");
                    }
                }
            }
            if (activeCount == 0) {
                return fail("Output mode produced 0 active samples");
            }
        }
    }

    std::printf("[CliffordHopf] All tests PASS!\n");
    return 0;
}

#include "SculptureModulationEngine.h"

#include <cmath>
#include <cstdio>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptModulationEngine] FAIL: %s\n", message);
    return 1;
}

} // namespace

int main() {
    using namespace epi_sculpt;

    // -------------------------------------------------------------------------
    // Test 1: Oscillator Waveforms & Periodicity
    // -------------------------------------------------------------------------
    {
        OscillatorConfig cfgSine{ModulationWaveform::Sine, 1.0f, 1.0f, 0.0f, 0.5f, 0.0f};
        ModulationOscillator oscSine(cfgSine);

        if (std::abs(oscSine.evaluate(0.0f)) > 1e-4f) {
            return fail("Sine oscillator at t=0 must be 0");
        }
        if (std::abs(oscSine.evaluate(0.25f) - 1.0f) > 1e-4f) {
            return fail("Sine oscillator at t=0.25 must be 1");
        }
        if (std::abs(oscSine.evaluate(0.5f)) > 1e-4f) {
            return fail("Sine oscillator at t=0.5 must be 0");
        }
        if (std::abs(oscSine.evaluate(0.75f) - (-1.0f)) > 1e-4f) {
            return fail("Sine oscillator at t=0.75 must be -1");
        }

        // Triangle
        OscillatorConfig cfgTri{ModulationWaveform::Triangle, 1.0f, 1.0f, 0.0f, 0.5f, 0.0f};
        ModulationOscillator oscTri(cfgTri);
        if (std::abs(oscTri.evaluate(0.0f) - (-1.0f)) > 1e-4f) {
            return fail("Triangle oscillator at t=0 must be -1");
        }
        if (std::abs(oscTri.evaluate(0.5f) - 1.0f) > 1e-4f) {
            return fail("Triangle oscillator at t=0.5 must be 1");
        }

        // Sawtooth
        OscillatorConfig cfgSaw{ModulationWaveform::SawtoothUp, 1.0f, 1.0f, 0.0f, 0.5f, 0.0f};
        ModulationOscillator oscSaw(cfgSaw);
        if (std::abs(oscSaw.evaluate(0.5f)) > 1e-4f) {
            return fail("SawtoothUp oscillator at t=0.5 must be 0");
        }
    }

    // -------------------------------------------------------------------------
    // Test 2: Transfer Shaping Curves
    // -------------------------------------------------------------------------
    {
        // Smoothstep on -1 -> -1, 0 -> 0, 1 -> 1
        if (std::abs(ModulationOscillator::applyTransferCurve(-1.0f, TransferCurve::Smoothstep) - (-1.0f)) > 1e-4f) {
            return fail("Smoothstep at -1 must be -1");
        }
        if (std::abs(ModulationOscillator::applyTransferCurve(0.0f, TransferCurve::Smoothstep)) > 1e-4f) {
            return fail("Smoothstep at 0 must be 0");
        }
        if (std::abs(ModulationOscillator::applyTransferCurve(1.0f, TransferCurve::Smoothstep) - 1.0f) > 1e-4f) {
            return fail("Smoothstep at 1 must be 1");
        }

        // Quantize 8-step
        float qVal = ModulationOscillator::applyTransferCurve(0.24f, TransferCurve::Quantize8Step);
        if (std::abs(qVal - 0.25f) > 1e-4f) {
            return fail("Quantize8Step failed to round 0.24 to 0.25");
        }

        // Invert
        if (std::abs(ModulationOscillator::applyTransferCurve(0.75f, TransferCurve::Invert) - (-0.75f)) > 1e-4f) {
            return fail("Invert transfer curve failed");
        }

        // Sigmoid (tanh)
        if (std::abs(ModulationOscillator::applyTransferCurve(0.0f, TransferCurve::Sigmoid)) > 1e-4f) {
            return fail("Sigmoid transfer curve at 0 must be 0");
        }
        if (std::abs(ModulationOscillator::applyTransferCurve(1.0f, TransferCurve::Sigmoid) - std::tanh(2.0f)) > 1e-4f) {
            return fail("Sigmoid transfer curve at 1 mismatch");
        }

        // SinusoidalFold
        if (std::abs(ModulationOscillator::applyTransferCurve(0.5f, TransferCurve::SinusoidalFold) - 1.0f) > 1e-4f) {
            return fail("SinusoidalFold transfer curve at 0.5 must be 1");
        }

        // ChebyshevT3 (4x^3 - 3x) at x=0.5 -> 4(0.125) - 3(0.5) = 0.5 - 1.5 = -1.0
        if (std::abs(ModulationOscillator::applyTransferCurve(0.5f, TransferCurve::ChebyshevT3) - (-1.0f)) > 1e-4f) {
            return fail("ChebyshevT3 transfer curve at 0.5 must be -1.0");
        }
    }

    // -------------------------------------------------------------------------
    // Test 3: Chaos Oscillator Bounded Dynamics
    // -------------------------------------------------------------------------
    {
        ChaosOscillator chaos;
        for (int step = 0; step < 500; ++step) {
            chaos.step(0.016f);
            float vx = chaos.valueX();
            float vy = chaos.valueY();
            float vz = chaos.valueZ();

            if (!std::isfinite(vx) || !std::isfinite(vy) || !std::isfinite(vz)) {
                return fail("Chaos oscillator produced non-finite state");
            }
            if (std::abs(vx) > 10.0f || std::abs(vy) > 10.0f || std::abs(vz) > 10.0f) {
                return fail("Chaos oscillator diverged beyond bounded attractor domain");
            }
        }
    }

    // -------------------------------------------------------------------------
    // Test 4: String Route Parsing & Parameter Modulation
    // -------------------------------------------------------------------------
    {
        SculptureModulationEngine engine;
        engine.clearRoutes();

        bool ok1 = engine.parseAndAddRoute("lfo0 -> smoothstep * 0.5 -> preScale");
        bool ok2 = engine.parseAndAddRoute("chaos:x -> ease_in * 0.25 -> topologyBlend");
        bool ok3 = engine.parseAndAddRoute("time -> preOffset");
        bool ok4 = engine.parseAndAddRoute("lfo1 -> sigmoid * 0.4 -> latentW");
        bool ok5 = engine.parseAndAddRoute("kuramoto_r -> chebyshev * 0.3 -> topologyBlend");

        if (!ok1 || !ok2 || !ok3 || !ok4 || !ok5) {
            return fail("Failed to parse valid modulation route strings");
        }
        if (engine.routes().size() != 5) {
            return fail("Expected 5 parsed modulation routes");
        }

        SculptureProgramParams params{};
        params.pre.scaleReal = 1.0f;
        params.topologyBlend = 0.5f;

        engine.updateAndApply(params, nullptr, 0.25f, 0.016f);

        // At t=0.25s, LFO0 (freq=0.05Hz) is > 0, preScale must have been updated
        if (params.pre.scaleReal == 1.0f) {
            return fail("Modulation engine failed to apply LFO modulation to preScale");
        }
    }

    // -------------------------------------------------------------------------
    // Test 5: Macro Controls & Multi-Target Fanout
    // -------------------------------------------------------------------------
    {
        SculptureModulationEngine engine;
        engine.clearRoutes();

        engine.setMacro("macro:warp", 0.80f);
        engine.setMacro("macro:chaos", 0.45f);
        engine.setMacro(0, 0.60f);

        if (std::abs(engine.macro("macroSpaceWarp") - 0.80f) > 1e-4f) {
            return fail("MacroSpaceWarp alias getter mismatch");
        }
        if (std::abs(engine.macro(5) - 0.45f) > 1e-4f) {
            return fail("Macro 5 getter mismatch for macro:chaos");
        }
        if (std::abs(engine.macro(0) - 0.60f) > 1e-4f) {
            return fail("Macro 0 getter mismatch");
        }

        bool ok1 = engine.parseAndAddRoute("macro:warp -> preScale * 0.5");
        bool ok2 = engine.parseAndAddRoute("macro:warp -> postScale * 0.25");
        bool ok3 = engine.parseAndAddRoute("macro:chaos -> topologyBlend");

        if (!ok1 || !ok2 || !ok3) {
            return fail("Failed to parse macro modulation routes");
        }

        SculptureProgramParams params{};
        params.pre.scaleReal = 1.0f;
        params.post.scaleReal = 1.0f;
        params.topologyBlend = 0.0f;

        engine.updateAndApply(params, nullptr, 0.0f, 0.016f);

        // preScale += 0.80 * 0.5 = 0.40 -> 1.40
        if (std::abs(params.pre.scaleReal - 1.40f) > 1e-4f) {
            return fail("Macro fanout failed on preScale target");
        }
        // postScale += 0.80 * 0.25 = 0.20 -> 1.20
        if (std::abs(params.post.scaleReal - 1.20f) > 1e-4f) {
            return fail("Macro fanout failed on postScale target");
        }
        // topologyBlend += 0.45 -> 0.45
        if (std::abs(params.topologyBlend - 0.45f) > 1e-4f) {
            return fail("Macro target failed on topologyBlend");
        }
    }

    // -------------------------------------------------------------------------
    // Test 6: Exponential Slew Rate Limiting & Step Discontinuity Smoothing
    // -------------------------------------------------------------------------
    {
        SculptureModulationEngine engine;
        engine.clearRoutes();

        // Slew time constant tau = 0.1s
        bool ok = engine.parseAndAddRoute("macro0 -> smoothstep * 1.0 / slew:0.1 -> preScale");
        if (!ok) {
            return fail("Failed to parse route with slew parameter");
        }
        if (std::abs(engine.routes()[0].slewTimeSeconds - 0.1f) > 1e-4f) {
            return fail("CompiledModulationRoute slewTimeSeconds was not parsed correctly");
        }

        engine.setMacro(0, 0.0f);
        SculptureProgramParams params{};
        params.pre.scaleReal = 1.0f;

        // First frame initializes filter without transient jump
        engine.updateAndApply(params, nullptr, 0.0f, 0.016f);
        if (std::abs(params.pre.scaleReal - 1.0f) > 1e-4f) {
            return fail("Slew filter initial state jump detected");
        }

        // Apply instantaneous step input: macro0 = 1.0
        engine.setMacro(0, 1.0f);

        // Step by dt = 0.05s (half of tau = 0.1s)
        params.pre.scaleReal = 1.0f;
        engine.updateAndApply(params, nullptr, 0.05f, 0.05f);

        // Target is 1.0. With alpha = 1 - exp(-0.05/0.1) = 1 - exp(-0.5) ≈ 0.393469
        // params.pre.scaleReal should be 1.0 + 0.3935 = 1.3935
        float delta1 = params.pre.scaleReal - 1.0f;
        if (delta1 < 0.30f || delta1 > 0.48f) {
            return fail("Slew filter failed exponential step response check at dt=0.05s");
        }

        // Step further in time until convergence
        for (int i = 0; i < 20; ++i) {
            params.pre.scaleReal = 1.0f;
            engine.updateAndApply(params, nullptr, 0.1f + i * 0.05f, 0.05f);
        }

        // After 1.0s (> 10 tau), value should be fully converged to 1.0 (params.pre.scaleReal = 2.0)
        if (std::abs(params.pre.scaleReal - 2.0f) > 1e-3f) {
            return fail("Slew filter failed to asymptotically converge to target");
        }

        // Test resetSmoothing
        engine.resetSmoothing();
        if (engine.routes()[0].initialized) {
            return fail("resetSmoothing failed to clear initialized flag");
        }
    }

    std::printf("[EpiSculptModulationEngine] All Modulation Engine tests PASSED successfully.\n");
    return 0;
}

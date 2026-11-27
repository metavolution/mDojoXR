#include "SculptureFrameProducer.h"
#include "SculpturePresets.h"

#include <iostream>
#include <cmath>
#include <cstdio>
#include <string>

namespace {

int fail(const char* message) {
    std::fprintf(stderr, "[EpiSculptureProducer] %s\n", message);
    return 1;
}

bool validSnapshot(
    const epi_sculpt::gpu_abi::PackedSculptureSnapshot* snapshot,
    std::uint32_t expectedGeneration) {
    if (!snapshot) {
        return false;
    }
    if (snapshot->frame.abiVersion != epi_sculpt::gpu_abi::kVersion
        || snapshot->frame.byteSize != epi_sculpt::gpu_abi::kFrameBytes
        || snapshot->frame.sampleCount != epi_sculpt::kSampleCount
        || snapshot->frame.generation != expectedGeneration) {
        return false;
    }
    for (const auto& sample : snapshot->samples) {
        for (const float component : sample.positionRadius) {
            if (!std::isfinite(component)) {
                return false;
            }
        }
        if (std::abs(sample.positionRadius[0]) > 5.0f
            || std::abs(sample.positionRadius[1]) > 5.0f
            || std::abs(sample.positionRadius[2]) > 5.0f
            || sample.positionRadius[3] <= 0.0f
            || sample.positionRadius[3] > 2.5f
            || !std::isfinite(sample.colorTint[0])
            || !std::isfinite(sample.colorTint[1])
            || !std::isfinite(sample.colorTint[2])
            || !std::isfinite(sample.colorTint[3])
            || sample.colorTint[0] < 0.0f || sample.colorTint[0] > 1.0f
            || sample.colorTint[1] < 0.0f
            || sample.colorTint[2] < 0.0f) {
            return false;
        }
    }
    return true;
}

bool validFrameHeader(
    const epi_sculpt::gpu_abi::PackedSculptureSnapshot* snapshot) {
    return snapshot != nullptr
        && snapshot->frame.abiVersion == epi_sculpt::gpu_abi::kVersion
        && snapshot->frame.byteSize == epi_sculpt::gpu_abi::kFrameBytes
        && snapshot->frame.sampleCount == epi_sculpt::kSampleCount;
}

} // namespace

int main() {
    const epi_sculpt::SculptureProgramParams params{};

    epi_sculpt::SculptureFrameProducer cpuProducer({
        .kernelPath = {},
        .preferOpenCl = false,
    });
    if (cpuProducer.usingOpenCl()
        || !validSnapshot(
            cpuProducer.produce(params, 1.5f, 0.8f, 1.0f / 60.0f, 7U), 7U)) {
        return fail("deterministic CPU fallback violated the packed contract");
    }

    epi_sculpt::SculptureFrameProducer preferredProducer({
#ifdef MGFX_EPI_SCULPT_KERNEL_PATH
        .kernelPath = MGFX_EPI_SCULPT_KERNEL_PATH,
#endif
        .preferOpenCl = true,
    });
    const auto generated = preferredProducer.produce(
        params, 2.25f, 0.65f, 1.0f / 60.0f, 19U);
    if (!preferredProducer.usingOpenCl() && !validSnapshot(generated, 19U)) {
        std::cerr << preferredProducer.diagnostic() << std::endl; return fail("preferred producer emitted an invalid packed snapshot");
    }

    if (preferredProducer.usingOpenCl()) {
        preferredProducer.waitIdle();
        const auto firstOpenClFrame = preferredProducer.produce(
            params, 2.30f, 0.66f, 1.0f / 60.0f, 20U);
        if (!preferredProducer.telemetry().outputFromOpenCl
            || preferredProducer.telemetry().deliveredGeneration != 19U
            || !validSnapshot(firstOpenClFrame, 19U)) {
            std::cerr << "DIAGNOSTIC: " << preferredProducer.diagnostic() << std::endl; return fail("completed OpenCL slot was not delivered in generation order");
        }

        // Voxel temporal history is a separate asynchronous contract: only a
        // completed slot may be selected, and reset must submit with no source.
        auto voxelParams = params;
        voxelParams.outputMode = 1U;
        voxelParams.outputModeB = 1U;
        voxelParams.temporalFeedbackBlend = 0.75f;
        preferredProducer.waitIdle();
        (void)preferredProducer.produce(
            voxelParams, 2.40f, 0.66f, 1.0f / 60.0f, 21U);
        if (preferredProducer.telemetry().temporalHistoryUsed) {
            return fail("first voxel request unexpectedly consumed temporal history");
        }
        preferredProducer.waitIdle();
        const auto voxelHistoryFrame = preferredProducer.produce(
            voxelParams, 2.45f, 0.67f, 1.0f / 60.0f, 22U);
        if (!preferredProducer.telemetry().temporalHistoryUsed
            || preferredProducer.telemetry().temporalSourceGeneration != 21U
            || !validFrameHeader(voxelHistoryFrame)) {
            return fail("voxel request did not use its completed predecessor");
        }
        voxelParams.temporalReset = true;
        preferredProducer.waitIdle();
        const auto voxelResetFrame = preferredProducer.produce(
            voxelParams, 2.50f, 0.68f, 1.0f / 60.0f, 23U);
        if (preferredProducer.telemetry().temporalHistoryUsed
            || !validFrameHeader(voxelResetFrame)) {
            return fail("voxel temporal reset retained a prior spatial source");
        }

        std::uint32_t generation = 30U;
        for (const auto& preset : epi_sculpt::sculpturePresets()) {
            // Drain the prior request, consume it while submitting this preset,
            // then drain again so the next call must return this preset's slot.
            preferredProducer.waitIdle();
            const auto priorFrame = preferredProducer.produce(
                preset.params, 3.70f, 1.0f, 1.0f / 60.0f, generation);
            if (!validSnapshot(
                    priorFrame,
                    preferredProducer.telemetry().deliveredGeneration)) {
                return fail("producer returned an invalid prior completed slot");
            }
            preferredProducer.waitIdle();
            const auto presetFrame = preferredProducer.produce(
                preset.params, 3.75f, 1.0f, 1.0f / 60.0f, generation + 1U);
            if (!preferredProducer.telemetry().outputFromOpenCl
                || preferredProducer.telemetry().deliveredGeneration != generation
                || !validSnapshot(presetFrame, generation)) {
                std::fprintf(stderr, "Preset failed: %s (gen: %u != %u, valid: %d)\n", preset.name.data(), preferredProducer.telemetry().deliveredGeneration, generation, validSnapshot(presetFrame, generation));
                std::fprintf(stderr, "DIAGNOSTIC: %s\n", std::string(preferredProducer.diagnostic()).c_str()); return fail("a named preset violated the producer output contract");
            }
            generation += 2U;
        }

        // Saturate the non-blocking path without sleeps. Delivery may lag or skip
        // requested generations, but it must remain monotonic, bounded, and valid.
        std::uint32_t previousDelivered =
            preferredProducer.telemetry().deliveredGeneration;
        for (std::uint32_t requested = generation; requested < generation + 80U; ++requested) {
            const auto frame = preferredProducer.produce(
                params, 4.0f + 0.001f * static_cast<float>(requested),
                0.75f, 1.0f / 60.0f, requested);
            const auto& telemetry = preferredProducer.telemetry();
            if (static_cast<std::int32_t>(
                    telemetry.deliveredGeneration - previousDelivered) < 0
                || telemetry.pendingSlots > 3U
                || !validSnapshot(frame, telemetry.deliveredGeneration)) {
                std::fprintf(stderr, "Fail: deliv-prev %d, pending %u, valid %d\n", static_cast<std::int32_t>(telemetry.deliveredGeneration - previousDelivered), telemetry.pendingSlots, validSnapshot(frame, telemetry.deliveredGeneration)); return fail("asynchronous saturation violated slot ownership");
            }
            previousDelivered = telemetry.deliveredGeneration;
        }
        preferredProducer.waitIdle();
        const auto drainedFrame = preferredProducer.produce(
            params, 4.5f, 0.75f, 1.0f / 60.0f, 180U);
        if (static_cast<std::int32_t>(
                preferredProducer.telemetry().deliveredGeneration
                - previousDelivered) < 0
            || !validSnapshot(
                drainedFrame,
                preferredProducer.telemetry().deliveredGeneration)) {
            return fail("draining asynchronous slots moved generation backward");
        }
    } else if (preferredProducer.telemetry().outputFromOpenCl) {
        return fail("CPU fallback was reported as OpenCL output");
    }

    std::fprintf(stderr, "Reached brokenKernelProducer\n");

    epi_sculpt::SculptureFrameProducer brokenKernelProducer({
        .kernelPath = "/definitely/missing/SculptureGenerate.cl",
        .preferOpenCl = true,
    });
    if (brokenKernelProducer.usingOpenCl()
        || !validSnapshot(
            brokenKernelProducer.produce(
                params, 0.5f, 0.25f, 1.0f / 60.0f, 31U), 31U)) {
        return fail("OpenCL initialization failure did not preserve CPU fallback");
    }

    const auto& telemetry = preferredProducer.telemetry();
    std::fprintf(stderr,
                 "[EpiSculptureProducer] backend: %s, cpu %.3f ms, "
                 "OpenCL %.3f ms, reuse %u, dropped %u (%s)\n",
                 std::string(preferredProducer.backendName()).c_str(),
                 static_cast<double>(preferredProducer.lastFrameMilliseconds()),
                 static_cast<double>(telemetry.openClCompletionMilliseconds),
                 telemetry.staleFrameReuses,
                 telemetry.droppedSubmissions,
                 std::string(preferredProducer.diagnostic()).c_str());
    std::fprintf(stderr, "Finished main\n");
    return 0;
}

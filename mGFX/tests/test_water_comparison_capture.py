"""Exercise the actual water comparison submission record without a GPU."""
from pathlib import Path
import importlib.util
import json
import os
import shlex
import struct
import subprocess
import sys

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def fnv(data):
    value = 14695981039346656037
    for byte in data:
        value = ((value ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return value


def main():
    source = (ROOT / '3dEpiSculpTMorph/water_methods_demo.cpp').read_text()
    candidate = block(source, '    struct ComparisonCandidate {') + ';'
    submission = block(source, '    struct Submission {') + ';'
    record = block(source, '    void recordSubmitted(const Engine& engine, std::uint64_t serial,')
    fingerprint = block(source, 'std::string comparisonFingerprint(')
    hash_file = block(source, 'void hashComparisonFile(')
    image_identity = block(source, 'nlohmann::json captureImageIdentity(')
    comparison_json = block(source, '    nlohmann::json comparisonJson(')
    # The same exact-serial lookup used by completion must not fall back to the
    # last occupied record when a submission is missing or has been evicted.
    needle = 'for (const auto& entry : submitted_)\n                if (entry.serial == outcome.submissionSerial) { matched = &entry; break; }'
    if source.count(needle) != 1:
        raise AssertionError('capture completion serial lookup changed')
    expected = fnv(struct.pack('<Qfd', 0x0102030405060708, 1.5, -2.25) + b'\x00\x7f\xff')
    output = ROOT / 'build-slice-checks/water-comparison'
    output.mkdir(parents=True, exist_ok=True)
    cpp = r'''
#include "WaterMethodsComparison.h"
#include <mgfx/RenderTelemetry.h>
#include "json.hpp"
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <iostream>
#include <sstream>
#include <span>
#include <iomanip>
#include <string>
#include <type_traits>
using epi_sculpt::water_methods::WaterMethodsDrawObservation;
using epi_sculpt::water_methods::WaterComparisonHash;
using namespace mgfx;
static_assert(std::is_nothrow_copy_assignable_v<RenderPostDisplayObservation>);
static_assert(std::is_nothrow_copy_assignable_v<RenderOutputEncodingObservation>);
using VkFormat = int;
namespace vk {
bool isSrgbFormat(VkFormat f) { return f == 43 || f == 50 || f == 57; }
bool requiresSoftwareSrgbEncode(VkFormat f) { return f == 37 || f == 44 || f == 51 || f == 58 || f == 64; }
}
struct Extent { std::uint32_t width = 0, height = 0; };
struct FrameView { Extent sceneExtent{}, outputExtent{}; std::array<std::array<float, 4>, 4> view{}, projection{}; };
constexpr std::size_t kTankCount = 6;
enum class OpaqueSceneCaptureMode { HalfResolutionPyramid, FullResolutionReference };
enum class OpaqueDepthEncoding { Scalar, SampleInterval };
enum class WaterSurfaceLook { PelagicBlue, ClearDielectric };
struct WaterMethodsStage { enum class ParticleRenderMode { Droplets, DielectricSurface }; };
namespace pbr { enum class WaterOpticalDebug { Off, Other }; }
enum class CompositeRenderMode { Uniform, Other };
struct Engine {
    struct OpaqueSceneCaptureObservation { bool resourcesAvailable = false; std::uint64_t targetGeneration = 0; std::optional<OpaqueSceneCaptureMode> effective; Extent extent{}; std::uint32_t mipLevels = 0; OpaqueDepthEncoding depthEncoding = OpaqueDepthEncoding::Scalar; };
    struct Observation {
        std::uint64_t submissionSerial = 0, targetGeneration = 0;
        std::uint32_t viewCount = 0;
        std::array<Extent, 2> outputExtents{}, sceneExtents{};
        std::array<std::uint32_t, 2> sceneSamples{}, translucentSamples{};
        RenderPostDisplayObservation displayCore{};
        std::array<RenderOutputEncodingObservation, 2> outputEncodings{};
    } observation;
    const Observation& lastRenderSubmissionObservation() const { return observation; }
};
@FINGERPRINT@
@HASH_FILE@
@IMAGE_IDENTITY@
class CaptureSink {
public:
@CANDIDATE@
@SUBMISSION@
@RECORD@
@JSON@
    std::uint64_t hostFingerprint_ = 1, shaderFingerprint_ = 2, deviceFingerprint_ = 3;
    const Submission* find(std::uint64_t serial) const {
        const Submission* matched = nullptr;
        for (const auto& entry : submitted_)
            if (entry.serial == serial) { matched = &entry; break; }
        return matched;
    }
    std::array<Submission, 8> submitted_{};
    std::size_t nextSubmitted_ = 0;
};
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::filesystem::path imagePath = argv[1];
    { std::ofstream file(imagePath, std::ios::binary); file.write("\x00\x7f\xff", 3); assert(file); }
    const auto image = captureImageIdentity(imagePath, 1600, 1200);
    WaterComparisonHash hash;
    hash.word(0x0102030405060708ULL); hash.number(1.5f); hash.number(-2.25);
    const std::array<std::byte, 3> bytes{std::byte{0}, std::byte{0x7f}, std::byte{0xff}};
    hash.bytes(bytes);
    assert(hash.value() == @EXPECTED@ULL);
    struct Padded { std::uint8_t a; std::uint32_t b; };
    Padded a, b; std::memset(&a, 0x12, sizeof a); std::memset(&b, 0x34, sizeof b);
    a.a = b.a = 3; a.b = b.b = 0x10203040;
    WaterComparisonHash ha, hb;
    ha.word(a.a); ha.word(a.b); hb.word(b.a); hb.word(b.b);
    assert(ha.value() == hb.value());

    Engine engine;
    auto& o = engine.observation;
    o.submissionSerial = 1; o.viewCount = 1; o.targetGeneration = 20;
    o.sceneExtents[0] = {800, 600}; o.outputExtents[0] = {1600, 1200};
    o.sceneSamples[0] = o.translucentSamples[0] = 4;
    o.displayCore.targetGeneration = 20; o.displayCore.manualExposure = 1.5f;
    auto& enc = o.outputEncodings[0];
    enc.targetGeneration = 20; enc.nativeColorFormat = 50;
    enc.attachmentSrgbEncodeKnown = enc.attachmentSrgbEncode = true;
    enc.finalPostShaders.vertex.byteCount = 4; enc.finalPostShaders.fragment.byteCount = 8;
    enc.finalPostShaders.vertex.sha256[0] = 0xab; enc.finalPostShaders.fragment.sha256[31] = 0xcd;
    enc.finalSpecialization.known = true; enc.finalSpecialization.enabledEffects0To63 = 0x123;
    enc.finalSpecialization.enabledEffects64To67 = 10;
    CaptureSink::ComparisonCandidate c;
    c.draw.complete = true; c.draw.contentHashes[0] = 123; c.draw.sourceGenerations[0] = 7;
    c.view.sceneExtent = {800, 600}; c.view.outputExtent = {1600, 1200}; c.view.view[0][0] = 3.0f;
    c.renderSequence = 8; c.targetGeneration = 20;
    c.capture.resourcesAvailable = true; c.capture.targetGeneration = 20; c.capture.effective = OpaqueSceneCaptureMode::FullResolutionReference;
    c.exposure = 1.5f; c.paused = c.hostStaged = true;
    c.waterLook = WaterSurfaceLook::ClearDielectric;
    c.particleMode = WaterMethodsStage::ParticleRenderMode::DielectricSurface;
    // All policy inputs are frame facts, not request-time assumptions.
    auto rejects = [&](CaptureSink::ComparisonCandidate invalid) {
        CaptureSink isolated;
        isolated.recordSubmitted(engine, 1, &invalid);
        assert(isolated.find(1) && !isolated.find(1)->comparison);
    };
    auto invalid = c; invalid.draw.complete = false; rejects(invalid);
    invalid = c; invalid.hostStaged = false; rejects(invalid);
    invalid = c; invalid.waterLook = WaterSurfaceLook::PelagicBlue; rejects(invalid);
    invalid = c; invalid.particleMode = WaterMethodsStage::ParticleRenderMode::Droplets; rejects(invalid);
    invalid = c; invalid.debug = pbr::WaterOpticalDebug::Other; rejects(invalid);
    invalid = c; invalid.renderMode = CompositeRenderMode::Other; rejects(invalid);
    invalid = c; invalid.focus = 0; rejects(invalid);
    invalid = c; invalid.renderSequence = 0; rejects(invalid);
    invalid = c; invalid.capture.resourcesAvailable = false; rejects(invalid);
    invalid = c; invalid.capture.effective.reset(); rejects(invalid);
    CaptureSink sink;
    sink.recordSubmitted(engine, 0, &c);
    sink.recordSubmitted(engine, 2, &c); // rejected/stale observation
    assert(sink.nextSubmitted_ == 0 && !sink.find(1));
    o.viewCount = 2; sink.recordSubmitted(engine, 1, &c);
    assert(sink.nextSubmitted_ == 0); o.viewCount = 1;
    sink.recordSubmitted(engine, 1, &c);
    assert(sink.find(1) && sink.find(1)->comparison);
    c.draw.contentHashes[0] = 999; c.view.view[0][0] = 9.0f; c.exposure = 4.0f;
    auto frozen = sink.find(1)->comparison.value();
    assert(frozen.draw.contentHashes[0] == 123 && frozen.view.view[0][0] == 3.0f && frozen.exposure == 1.5f);
    enc.finalPostShaders.vertex.sha256[0] = 0xef; o.displayCore.bloomStrength = 0.5f;
    assert(sink.find(1)->outputEncoding.finalPostShaders.vertex.sha256[0] == 0xab);
    assert(sink.find(1)->displayCore.bloomStrength == 0.0f);
    o.submissionSerial = 2; c.targetGeneration = 21;
    sink.recordSubmitted(engine, 2, &c);
    assert(sink.find(2) && !sink.find(2)->comparison);
    o.submissionSerial = 3; c.targetGeneration = 20; c.view.outputExtent.width++;
    sink.recordSubmitted(engine, 3, &c);
    assert(sink.find(3) && !sink.find(3)->comparison);
    o.submissionSerial = 4; c.view.outputExtent.width--; c.capture.targetGeneration = 21;
    sink.recordSubmitted(engine, 4, &c);
    assert(sink.find(4) && !sink.find(4)->comparison);
    o.submissionSerial = 5; c.capture.targetGeneration = 20;
    sink.recordSubmitted(engine, 5, nullptr);
    assert(sink.find(5) && !sink.find(5)->comparison);
    o.submissionSerial = 6; o.translucentSamples[0] = 1;
    sink.recordSubmitted(engine, 6, &c);
    assert(sink.find(6) && !sink.find(6)->comparison); o.translucentSamples[0] = 4;
    o.submissionSerial = 7; c.paused = false;
    sink.recordSubmitted(engine, 7, &c);
    assert(sink.find(7) && !sink.find(7)->comparison); c.paused = true;
    o.submissionSerial = 8; sink.recordSubmitted(engine, 8, &c);
    assert(sink.find(1) && sink.find(8)->comparison);
    o.submissionSerial = 9; sink.recordSubmitted(engine, 9, nullptr);
    assert(!sink.find(1)); // eight-slot eviction, no latest fallback
    assert(sink.find(9) && !sink.find(9)->comparison); // reused slot cleared
    assert(!sink.find(10));

    // Serialize the real production JSON builder from two accepted records,
    // then let Python check the pair as independent consumers do.
    CaptureSink pair;
    auto frame = frozen;
    frame.capture.extent = {800, 600}; frame.capture.mipLevels = 3;
    for (std::size_t i = 0; i < kTankCount; ++i) {
        frame.draw.contentHashes[i] = 100 + i;
        frame.draw.sourceGenerations[i] = 200 + i;
        frame.draw.observedTimes[i] = 0.5; frame.draw.sceneTimes[i] = 0.5;
    }
    const auto makeCapture = [&](std::uint64_t serial, unsigned samples, OpaqueDepthEncoding depth) {
        o.submissionSerial = serial; o.sceneSamples[0] = o.translucentSamples[0] = samples;
        frame.capture.depthEncoding = depth;
        pair.recordSubmitted(engine, serial, &frame);
        const auto* entry = pair.find(serial);
        assert(entry && entry->comparison);
        return nlohmann::json{{"schema", "water-methods-capture-v1"}, {"submissionSerial", serial},
            {"imageWidth", 1600}, {"imageHeight", 1200},
            {"capturedImage", image},
            {"submissionPresentation", {{"targetGeneration", entry->targetGeneration},
                {"sceneExtent", {entry->sceneWidth, entry->sceneHeight}},
                {"outputExtent", {entry->outputWidth, entry->outputHeight}},
                {"sceneSamples", entry->sceneSamples}, {"translucentSamples", entry->translucentSamples}}},
            {"comparison", pair.comparisonJson(*entry)}};
    };
    auto left = makeCapture(11, 1, OpaqueDepthEncoding::Scalar);
    auto right = makeCapture(12, 4, OpaqueDepthEncoding::SampleInterval);
    assert(left["comparison"]["schema"] == "water-methods-comparison-v2");
    assert(left["comparison"]["output"]["final"]["specialization"]["enabledEffects0To63"] == "0000000000000123");
    assert(left["comparison"]["output"]["final"]["specialization"]["enabledEffects64To67"] == 10);
    assert(left["comparison"]["output"]["displayCore"]["bloomStrength"] == 0.5f);
    assert(left["comparison"]["output"]["final"]["shaders"]["vertex"]["byteCount"] == 4);
    assert(left["comparison"]["output"]["final"]["shaders"]["vertex"]["sha256"] ==
           std::string("ef") + std::string(62, '0'));
    assert(left["comparison"]["output"]["composition"].is_null());
    const auto valid = *pair.find(11);
    auto rejectOutput = [&](const CaptureSink::Submission& invalid) { assert(pair.comparisonJson(invalid).is_null()); };
    auto bad = valid; bad.displayCore.targetGeneration++; rejectOutput(bad);
    bad = valid; bad.outputEncoding.targetGeneration++; rejectOutput(bad);
    bad = valid; bad.displayCore.autoExposureEnabled = true; rejectOutput(bad);
    bad = valid; bad.displayCore.manualExposure = 2.0f; rejectOutput(bad);
    bad = valid; bad.displayCore.fxaaSubpix = std::numeric_limits<float>::infinity(); rejectOutput(bad);
    bad = valid; bad.outputEncoding.attachmentSrgbEncodeKnown = false; rejectOutput(bad);
    bad = valid; bad.outputEncoding.nativeColorFormat = 999; rejectOutput(bad);
    bad = valid; bad.outputEncoding.shaderSrgbEncode = true; rejectOutput(bad);
    bad = valid; bad.outputEncoding.finalSpecialization.known = false; rejectOutput(bad);
    bad = valid; bad.outputEncoding.finalSpecialization.enabledEffects64To67 = 16; rejectOutput(bad);
    bad = valid; bad.outputEncoding.finalSpecialization.softwareSrgbEncode = true; rejectOutput(bad);
    bad = valid; bad.outputEncoding.finalPostShaders.vertex.byteCount = 0; rejectOutput(bad);
    bad = valid; bad.outputEncoding.composedImageAa = true; rejectOutput(bad);
    bad.outputEncoding.compositionShaders = bad.outputEncoding.finalPostShaders;
    bad.outputEncoding.compositionSpecialization = bad.outputEncoding.finalSpecialization;
    const auto composed = pair.comparisonJson(bad);
    assert(composed["output"]["composition"]["shaders"]["vertex"]["sha256"] == std::string("ef") + std::string(62, '0'));
    bad.outputEncoding.compositionSpecialization.softwareSrgbEncode = true; rejectOutput(bad);
    bad = valid; bad.outputEncoding.nativeColorFormat = 44;
    bad.outputEncoding.attachmentSrgbEncode = false; bad.outputEncoding.shaderSrgbEncode = true;
    bad.outputEncoding.finalSpecialization.softwareSrgbEncode = true;
    assert(!pair.comparisonJson(bad).is_null());
    assert(pair.comparisonJson(*sink.find(9)).is_null());
    pair.hostFingerprint_ = 0;
    assert(pair.comparisonJson(*pair.find(11)).is_null());
    std::cout << nlohmann::json::array({left, right}).dump() << '\n';
}
'''.replace('@CANDIDATE@', candidate).replace('@SUBMISSION@', submission).replace('@RECORD@', record).replace('@FINGERPRINT@', fingerprint).replace('@HASH_FILE@', hash_file).replace('@IMAGE_IDENTITY@', image_identity).replace('@JSON@', comparison_json).replace('@EXPECTED@', str(expected))
    unit, binary = output / 'capture_contract.cpp', output / 'capture_contract'
    unit.write_text(cpp)
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    if not compiler:
        raise AssertionError('CXX must name a compiler')
    command = compiler + ['-std=c++20', '-O0', '-UNDEBUG', '-Wall', '-Wextra', '-Werror',
                          '-I' + str(ROOT / '3dEpiSculpTMorph'),
                          '-I' + str(ROOT / 'mGFX/include'),
                          '-I' + str(ROOT / 'build/mgfx-core-system/_deps/tinygltf-src'), str(unit), '-o', str(binary)]
    result = subprocess.run(command, cwd=ROOT, env=dict(os.environ, TMPDIR=str(output)),
                            capture_output=True, text=True, timeout=60)
    if result.returncode:
        raise AssertionError('fixture compile failed:\n' + result.stdout + result.stderr)
    image_path = output / 'fixture.png'
    result = subprocess.run([str(binary), str(image_path)], cwd=ROOT, capture_output=True, text=True, timeout=10)
    if result.returncode:
        raise AssertionError('capture contract failed:\n' + result.stdout + result.stderr)
    documents = json.loads(result.stdout)
    assert documents[0]['capturedImage'] == {
        'file': 'fixture.png', 'format': 'png-rgba8', 'width': 1600, 'height': 1200,
        'fileBytes': 3, 'fingerprintAlgorithm': 'fnv1a64-size-prefixed-v1',
        'contentFingerprint': f'fnv1a64:{fnv(struct.pack("<Q", 3) + bytes([0, 127, 255])):016x}',
    }
    spec = importlib.util.spec_from_file_location('check_water_comparison', ROOT / 'mGFX/tools/check_water_comparison.py')
    checker = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(checker)
    assert checker.check_pair(*documents)['status'] == 'matched'
    print('water comparison capture and producer/checker roundtrip passed')


if __name__ == '__main__':
    main()

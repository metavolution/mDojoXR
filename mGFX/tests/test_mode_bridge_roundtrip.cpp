#include "epi/mode/mode_bridge.hpp"
#include "epi/mode/visual_mode.hpp"
#include "SculptureProgram.h"
#include "SculpturePresets.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <string>

namespace {

void test_2d_to_3d_to_2d_roundtrip() {
  std::cout << "[TestModeBridge] Testing 2D -> 3D -> 2D roundtrip preservation..." << std::endl;

  epi::VisualMode original;
  original.name = "TestPattern2D";
  original.inner = epi::InnerFunction::Sinh;
  original.reduction = epi::ReductionType::Torus;
  original.zn0 = {1.25f, -0.15f};
  original.zn1 = {0.05f, 0.08f};
  original.zn2 = {0.85f, 0.02f};
  original.zn3 = {-0.03f, 0.04f};
  original.seed_border_width = 0.65f;
  original.seed_alpha = 0.45f;
  original.seed_pulse_freq = 0.22f;
  original.seed_pulse_amp = 0.35f;
  original.hue_rotation = 0.08f;
  original.hue_speed = 0.04f;
  original.speed = 1.2f;
  original.time_speed = 1.0f;
  original.chroma_breath_amp = 0.18f;
  original.stage_mask = 0x3F;
  original.seed_resolution_div = 2;

  // Convert to 3D
  const epi_sculpt::SculptureProgramParams p3d = epi::mode_bridge::visualModeToSculptureParams(original);

  assert(p3d.inner == epi_sculpt::InnerMap::Sinh);
  assert(p3d.reduction == epi_sculpt::ReductionMode::Torus);
  assert(std::abs(p3d.pre.scaleReal - 1.25f) < 1e-5f);
  assert(std::abs(p3d.pre.scaleImag - (-0.15f)) < 1e-5f);
  assert(std::abs(p3d.pre.offsetReal - 0.05f) < 1e-5f);
  assert(std::abs(p3d.pre.offsetImag - 0.08f) < 1e-5f);
  assert(std::abs(p3d.post.scaleReal - 0.85f) < 1e-5f);
  assert(std::abs(p3d.post.scaleImag - 0.02f) < 1e-5f);
  assert(std::abs(p3d.seedWidth - 0.65f) < 1e-5f);
  assert(std::abs(p3d.seedAlpha - 0.45f) < 1e-5f);
  assert(std::abs(p3d.seedPulseFrequency - 0.22f) < 1e-5f);
  assert(std::abs(p3d.seedPulseAmplitude - 0.35f) < 1e-5f);
  assert(std::abs(p3d.hueRotation - 0.08f) < 1e-5f);
  assert(std::abs(p3d.hueSpeed - 0.04f) < 1e-5f);
  assert(std::abs(p3d.chromaBreath - 0.18f) < 1e-5f);
  assert(p3d.stageMask == 0x3FU);
  assert(p3d.auxiliaryResolutionScale == epi_sculpt::StageResolutionScale::Half);

  // Convert back to 2D
  const epi::VisualMode roundtrip = epi::mode_bridge::sculptureParamsToVisualMode(p3d, "Roundtrip2D");

  assert(roundtrip.inner == original.inner);
  assert(roundtrip.reduction == original.reduction);
  assert(std::abs(roundtrip.zn0.re - original.zn0.re) < 1e-5f);
  assert(std::abs(roundtrip.zn0.im - original.zn0.im) < 1e-5f);
  assert(std::abs(roundtrip.zn1.re - original.zn1.re) < 1e-5f);
  assert(std::abs(roundtrip.zn1.im - original.zn1.im) < 1e-5f);
  assert(std::abs(roundtrip.zn2.re - original.zn2.re) < 1e-5f);
  assert(std::abs(roundtrip.zn2.im - original.zn2.im) < 1e-5f);
  assert(std::abs(roundtrip.zn3.re - original.zn3.re) < 1e-5f);
  assert(std::abs(roundtrip.zn3.im - original.zn3.im) < 1e-5f);
  assert(std::abs(roundtrip.seed_border_width - original.seed_border_width) < 1e-5f);
  assert(std::abs(roundtrip.seed_alpha - original.seed_alpha) < 1e-5f);
  assert(std::abs(roundtrip.seed_pulse_freq - original.seed_pulse_freq) < 1e-5f);
  assert(std::abs(roundtrip.seed_pulse_amp - original.seed_pulse_amp) < 1e-5f);
  assert(std::abs(roundtrip.hue_rotation - original.hue_rotation) < 1e-5f);
  assert(std::abs(roundtrip.hue_speed - original.hue_speed) < 1e-5f);
  assert(std::abs(roundtrip.chroma_breath_amp - original.chroma_breath_amp) < 1e-5f);
  assert(roundtrip.stage_mask == original.stage_mask);
  assert(roundtrip.seed_resolution_div == original.seed_resolution_div);

  std::cout << "  [PASS] 2D -> 3D -> 2D parameter roundtrip validated." << std::endl;
}

void test_3d_to_2d_to_3d_roundtrip() {
  std::cout << "[TestModeBridge] Testing 3D -> 2D -> 3D roundtrip preservation across presets..." << std::endl;

  const auto presets = epi_sculpt::sculpturePresets();
  assert(!presets.empty());

  for (const auto& preset : presets) {
    const epi_sculpt::SculptureProgramParams& original = preset.params;

    // Convert 3D preset to 2D VisualMode
    const epi::VisualMode mode = epi::mode_bridge::visualModeFromSculpturePreset(preset);
    assert(!mode.name.empty());
    assert(mode.preset_name == preset.name);

    // Convert 2D VisualMode back to 3D SculptureProgramParams
    const epi_sculpt::SculptureProgramParams roundtrip = epi::mode_bridge::visualModeToSculptureParams(mode);

    assert(roundtrip.inner == original.inner);
    assert(roundtrip.reduction == original.reduction);
    assert(std::abs(roundtrip.pre.scaleReal - original.pre.scaleReal) < 1e-5f);
    assert(std::abs(roundtrip.pre.scaleImag - original.pre.scaleImag) < 1e-5f);
    assert(std::abs(roundtrip.pre.offsetReal - original.pre.offsetReal) < 1e-5f);
    assert(std::abs(roundtrip.pre.offsetImag - original.pre.offsetImag) < 1e-5f);
    assert(std::abs(roundtrip.post.scaleReal - original.post.scaleReal) < 1e-5f);
    assert(std::abs(roundtrip.post.scaleImag - original.post.scaleImag) < 1e-5f);
    assert(std::abs(roundtrip.seedWidth - original.seedWidth) < 1e-5f);
    assert(std::abs(roundtrip.seedAlpha - original.seedAlpha) < 1e-5f);
    assert(std::abs(roundtrip.seedPulseFrequency - original.seedPulseFrequency) < 1e-5f);
    assert(std::abs(roundtrip.seedPulseAmplitude - original.seedPulseAmplitude) < 1e-5f);
    assert(std::abs(roundtrip.hueRotation - original.hueRotation) < 1e-5f);
    assert(std::abs(roundtrip.hueSpeed - original.hueSpeed) < 1e-5f);
    assert(std::abs(roundtrip.chromaBreath - original.chromaBreath) < 1e-5f);
    assert(roundtrip.stageMask == original.stageMask);
  }

  std::cout << "  [PASS] All " << presets.size() << " 3D presets verified in 3D -> 2D -> 3D roundtrip." << std::endl;
}

void test_enum_mapping_exhaustiveness() {
  std::cout << "[TestModeBridge] Testing enum mapping safety and exhaustiveness..." << std::endl;

  // Inner maps
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Identity) == epi_sculpt::InnerMap::Identity);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Square) == epi_sculpt::InnerMap::Square);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Cube) == epi_sculpt::InnerMap::Cube);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Sin) == epi_sculpt::InnerMap::Sin);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Cos) == epi_sculpt::InnerMap::Cos);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Sinh) == epi_sculpt::InnerMap::Sinh);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Cosh) == epi_sculpt::InnerMap::Cosh);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Tanh) == epi_sculpt::InnerMap::Tanh);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Exp) == epi_sculpt::InnerMap::Exp);
  assert(epi::mode_bridge::innerFunctionToInnerMap(epi::InnerFunction::Invert) == epi_sculpt::InnerMap::Invert);

  // Reductions
  assert(epi::mode_bridge::reductionTypeToReductionMode(epi::ReductionType::Torus) == epi_sculpt::ReductionMode::Torus);
  assert(epi::mode_bridge::reductionTypeToReductionMode(epi::ReductionType::Grid) == epi_sculpt::ReductionMode::Grid);
  assert(epi::mode_bridge::reductionTypeToReductionMode(epi::ReductionType::Clamp) == epi_sculpt::ReductionMode::Clamp);
  assert(epi::mode_bridge::reductionTypeToReductionMode(epi::ReductionType::None) == epi_sculpt::ReductionMode::Torus);

  assert(epi::mode_bridge::reductionModeToReductionType(epi_sculpt::ReductionMode::Torus) == epi::ReductionType::Torus);
  assert(epi::mode_bridge::reductionModeToReductionType(epi_sculpt::ReductionMode::Grid) == epi::ReductionType::Grid);
  assert(epi::mode_bridge::reductionModeToReductionType(epi_sculpt::ReductionMode::Clamp) == epi::ReductionType::Clamp);

  std::cout << "  [PASS] Enum mapping exhaustiveness verified." << std::endl;
}

} // namespace

int main() {
  std::cout << "========================================================" << std::endl;
  std::cout << "  EPI2 - MODE BRIDGE ROUNDTRIP VALIDATION" << std::endl;
  std::cout << "========================================================" << std::endl;

  test_2d_to_3d_to_2d_roundtrip();
  test_3d_to_2d_to_3d_roundtrip();
  test_enum_mapping_exhaustiveness();

  std::cout << "========================================================" << std::endl;
  std::cout << "  ALL MODE BRIDGE ROUNDTRIP CHECKS PASSED DETERMINISTICALLY" << std::endl;
  std::cout << "========================================================" << std::endl;
  return 0;
}

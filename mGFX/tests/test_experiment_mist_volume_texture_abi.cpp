#include "../3dEpiSculpTMorph/ExperimentMistFieldAbi.h"
#include "../3dEpiSculpTMorph/ExperimentMistVolumeTextureAbi.h"

#include <cassert>
#include <cstring>
#include <iostream>

using namespace epi_sculpt;

int main() {
    using namespace experiment_mist_field_gpu_abi;
    using namespace experiment_mist_volume_texture_abi;

    MistFieldDescriptorGpu field{};
    field.identity[2] = 7U;
    field.identity[3] = 5U;
    field.extentCadence = {3U, 16667U,
        MistFieldCarriesMeanVelocity | MistFieldCarriesOpticalMoments, 0U};
    field.worldMinimum = {-1.0f, -2.0f, -3.0f, 0.0f};
    field.worldMaximum = {1.0f, 2.0f, 3.0f, 0.0f};
    assert(isValid(field));

    const auto extent = textureExtent(field);
    const auto count = texelCount(field);
    assert(extent && extent->width == 14U && extent->height == 5U && extent->depth == 3U);
    assert(count && *count == 210U);

    MistVoxelGpu voxel{};
    voxel.waterMoments = {1.0f, 2.0f, 3.0f, 4.0f};
    voxel.velocity = {5.0f, 6.0f, 7.0f, 8.0f};
    const auto texels = texelsForVoxel(voxel);
    assert(texels[0] == voxel.waterMoments);
    assert(texels[1] == voxel.velocity);

    // The copy source is the native voxel buffer: its two float4 chunks must
    // be byte-for-byte equal to the two physical RGBA32F texels.
    static_assert(sizeof(texels) == sizeof(voxel));
    assert(std::memcmp(texels.data(), &voxel, sizeof(voxel)) == 0);

    std::cout << "[PASS] lossless two-texel MistVoxelGpu texture ABI\n";
    return 0;
}

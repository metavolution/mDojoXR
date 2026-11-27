#include "mgfx/vk/Image.h"
#include <limits>
#include <type_traits>

using mgfx::vk::Image;
static_assert(std::is_aggregate_v<Image::CreateInfo>);
static_assert(Image::CreateInfo{}.maxLod==VK_LOD_CLAMP_NONE);
static_assert(Image::CreateInfo{}.validMaxLod());
static_assert(Image::CreateInfo{.maxLod=0.f}.validMaxLod());
static_assert(Image::CreateInfo{.maxLod=2.25f}.validMaxLod());
static_assert(Image::CreateInfo{.maxLod=std::numeric_limits<float>::max()}.validMaxLod());
static_assert(!Image::CreateInfo{.maxLod=-.01f}.validMaxLod());
static_assert(!Image::CreateInfo{.maxLod=std::numeric_limits<float>::infinity()}.validMaxLod());
static_assert(!Image::CreateInfo{.maxLod=std::numeric_limits<float>::quiet_NaN()}.validMaxLod());
static_assert(Image::CreateInfo{.createSampler=false,.maxLod=2.f}.validMaxLod());
static_assert(!Image::CreateInfo{.createSampler=false,.maxLod=-1.f}.validMaxLod());
int main(){return 0;}

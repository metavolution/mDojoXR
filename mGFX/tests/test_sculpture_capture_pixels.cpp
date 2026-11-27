#include "../../3dEpiSculpTMorph/SculptureCapturePixels.h"
#include "../../3dEpiSculpTMorph/SculptureStateRecorder.h"
#include <array>
#include <cassert>
using namespace epi_sculpt;
int main(int argc, char** argv) {
    assert(argc == 2);
    const std::array<std::uint8_t,4> rgba{250, 20, 7, 123};
    const std::array<std::uint8_t,4> bgra{7, 20, 250, 123};
    unsigned index=0;
    for (auto format : {VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_SRGB,
                       VK_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_SRGB}) {
        const bool inputBgra = format==VK_FORMAT_B8G8R8A8_UNORM || format==VK_FORMAT_B8G8R8A8_SRGB;
        const auto* pixels=inputBgra ? bgra.data() : rgba.data();
        bool wrote=false;
        withBgraCapturePixels({1,1,format,pixels}, [&](const auto& result) {
            wrote=true;
            for (unsigned i=0;i<4;++i) assert(result.pixels[i]==bgra[i]);
            if(inputBgra) assert(result.pixels==pixels);
            SculptureStateRecorder::captureSequenceFrame(result,index++,argv[1]);
        });
        assert(wrote);
    }
    for (auto invalid : {mgfx::vk::CaptureResult{1,1,VK_FORMAT_UNDEFINED,rgba.data()},
                         mgfx::vk::CaptureResult{1,1,VK_FORMAT_R8G8B8A8_UNORM,nullptr},
                         mgfx::vk::CaptureResult{0xffffffffU,0xffffffffU,VK_FORMAT_R8G8B8A8_UNORM,rgba.data()}}) {
        bool rejected=false;
        try { withBgraCapturePixels(invalid, [](auto){ assert(false); }); }
        catch(const std::invalid_argument&) { rejected=true; }
        assert(rejected);
    }
    struct OwnedCapture { std::uint32_t width, height; std::vector<std::uint8_t> pixels; };
    const OwnedCapture truncated{2, 2, {1,2,3,4}};
    assert(!SculptureStateRecorder::captureSequenceFrame(truncated, 99, argv[1]));
    assert(!std::filesystem::exists(std::filesystem::path(argv[1]) / "frame_00099.png"));

}

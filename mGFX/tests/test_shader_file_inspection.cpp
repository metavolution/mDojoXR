#include "mgfx/vk/Pipeline.h"

#include <array>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) {
    if (argc != 2) throw std::runtime_error("expected scratch directory");
    const std::filesystem::path file = std::filesystem::path(argv[1]) / "inspect.spv";
    // Enough structure to exercise the bounded reader; not a complete module.
    std::array<std::uint32_t, 10> words{0x07230203, 0x00010000, 0, 2, 0,
                                        0x0005000f, 0, 1, 0x6e69616d, 0};
    auto write = [&] {
        std::ofstream f(file, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(words.data()), sizeof(words));
    };
    auto reject = [&](VkShaderStageFlagBits stage) {
        try { (void)mgfx::vk::inspectShaderFile(file.string(), stage); }
        catch (const std::runtime_error&) { return; }
        throw std::runtime_error("invalid input accepted");
    };
    write();
    const auto id = mgfx::vk::inspectShaderFile(file.string(), VK_SHADER_STAGE_VERTEX_BIT);
    constexpr std::array<std::uint8_t, 32> expected{
        0x76,0x1c,0xfd,0x72,0x14,0xe6,0x92,0xb6,0x42,0xaf,0x9e,0xa3,0xf1,0x63,0x09,0x16,
        0x4d,0x6e,0x53,0x7b,0xb3,0x36,0x75,0xba,0x71,0x65,0xf3,0xa6,0x94,0xe3,0xcc,0x98};
    if (id.byteCount != sizeof(words) || id.sha256 != expected)
        throw std::runtime_error("wrong shader content identity");
    reject(VK_SHADER_STAGE_FRAGMENT_BIT);
    words[5] = 0x0000000f; // Invalid zero-length instruction.
    write();
    reject(VK_SHADER_STAGE_VERTEX_BIT);
    words[0] = 0;
    write();
    reject(VK_SHADER_STAGE_VERTEX_BIT);
    std::filesystem::remove(file);
    reject(VK_SHADER_STAGE_VERTEX_BIT);
}

#include "mgfx/vk/ShaderLiteralEdit.h"

#include <bit>
#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace {
void check(bool value, const char* what) {
    if (!value) throw std::runtime_error(what);
}
std::vector<std::uint32_t> read(const char* path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("missing SPIR-V fixture");
    const auto n = f.tellg();
    if (n <= 0 || n % 4 != 0) throw std::runtime_error("bad SPIR-V fixture size");
    std::vector<std::uint32_t> result(static_cast<std::size_t>(n) / 4U);
    f.seekg(0); f.read(reinterpret_cast<char*>(result.data()), n);
    if (!f) throw std::runtime_error("bad SPIR-V fixture read");
    return result;
}
} // namespace

int main(int argc, char** argv) {
    using mgfx::vk::compatibleFragmentLiteralEdit;
    const std::vector<std::uint32_t> base{
        0x07230203U,0x00010000U,0U,64U,0U,
        0x00030016U,1U,32U, // OpTypeFloat
        0x0004002bU,1U,2U,std::bit_cast<std::uint32_t>(0.04f),
        0x0004002bU,1U,3U,std::bit_cast<std::uint32_t>(0.05f),
        0x00050036U,1U,4U,0U,5U, // OpFunction
        0x0007000cU,1U,6U,7U,8U,2U,2U, // OpExtInst, two operands
        0x00010038U}; // OpFunctionEnd
    check(compatibleFragmentLiteralEdit(base, base), "same module rejected");
    auto edited = base;
    edited[11] = std::bit_cast<std::uint32_t>(0.045f);
    check(compatibleFragmentLiteralEdit(base, edited), "finite scalar edit rejected");
    edited = base; edited[26] = 3U;
    check(compatibleFragmentLiteralEdit(base, edited), "float operand substitution rejected");
    edited = base; edited[11] = 0x7f800000U;
    check(!compatibleFragmentLiteralEdit(base, edited), "nonfinite scalar accepted");
    edited = base; edited[6] = 9U;
    check(!compatibleFragmentLiteralEdit(base, edited), "type/layout edit accepted");
    edited = base; edited[23] = 9U;
    check(!compatibleFragmentLiteralEdit(base, edited), "result identity edit accepted");
    edited = base; edited[19] ^= 1U;
    check(!compatibleFragmentLiteralEdit(base, edited), "control/instruction edit accepted");
    edited = base; edited[25] = 9U;
    check(!compatibleFragmentLiteralEdit(base, edited), "extended opcode edit accepted");
    edited = base; edited.pop_back();
    check(!compatibleFragmentLiteralEdit(base, edited), "truncated module accepted");
    if (argc == 3) {
        const auto actual = read(argv[1]);
        const auto modified = read(argv[2]);
        check(actual != modified && compatibleFragmentLiteralEdit(actual, modified),
              "compiled material coefficient edit rejected");
    } else if (argc != 1) throw std::runtime_error("expected zero or two module paths");
}

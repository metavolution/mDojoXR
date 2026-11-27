#include <initializer_list>
#include <cassert>
#include <cstdint>
extern "C" void color_finite_probe(int*, std::uint32_t, std::uint32_t, std::uint32_t);
int main() {
    int out[4]{};
    for (auto bits : {0u, 0x80000000u, 0x3f800000u, 0x7f7fffffu, 0x00000001u}) {
        color_finite_probe(out, bits, 0x7f800000u, 0xff800000u);
        assert(out[0] == -1 && out[1] == 0 && out[2] == 0 && out[3] == 1);
    }
    for (auto bits : {0x7fc00000u, 0xffc00000u, 0x7f800001u}) {
        color_finite_probe(out, bits, 0x3f800000u, bits);
        assert(out[0] == 0 && out[1] == -1 && out[2] == 0 && out[3] == 0);
    }
}

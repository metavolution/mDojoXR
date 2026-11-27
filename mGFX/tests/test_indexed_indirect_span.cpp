#include "mgfx/IndexedIndirectSpan.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using mgfx::IndexedIndirectSpan;
constexpr auto maxCount = std::numeric_limits<std::uint32_t>::max();
constexpr auto maxOffset = std::numeric_limits<std::uint64_t>::max();
static_assert(IndexedIndirectSpan::kCommandBytes == 20);
static_assert(IndexedIndirectSpan{0, 2, 0}.appended({40, 3, 20})->drawCount == 5);
static_assert(IndexedIndirectSpan{0, 0, 0}.nextCommandOffset() == std::nullopt);

int main() try {
    unsigned checks = 0;
    const auto check = [&](bool ok, const char* why) {
        ++checks;
        if (!ok) throw std::runtime_error(why);
    };
    const IndexedIndirectSpan large{0, 0x10000000U, 32};
    check(large.nextCommandOffset() == (std::uint64_t{1} << 33), "byte cursor wrapped at 32 bits");
    check(bool(large.appended({std::uint64_t{1} << 33, 1, 32})), "valid large span refused");
    check(!large.appended({0, 1, 32}), "wrapped false adjacency admitted");
    check(!IndexedIndirectSpan{maxOffset - 3, 1, 20}.nextCommandOffset(), "64-bit cursor overflow admitted");
    check(bool(IndexedIndirectSpan{maxOffset - 43, 1, 20}.appended({maxOffset - 23, 1, 20})),
          "last representable aligned two-command interval refused");
    check(!IndexedIndirectSpan{maxOffset - 23, 1, 20}.appended({maxOffset - 3, 1, 20}),
          "overflowing successor admitted");
    const IndexedIndirectSpan almostFull{0, maxCount - 1, 20};
    const auto full = almostFull.appended({std::uint64_t{maxCount - 1} * 20, 1, 20});
    check(full && full->drawCount == maxCount, "maximum command count refused");
    check(full && !full->appended({std::uint64_t{maxCount} * 20, 1, 20}), "command count overflow admitted");
    for (const IndexedIndirectSpan bad : {IndexedIndirectSpan{0, 0, 20}, {2, 1, 20},
                                          {0, 1, 16}, {0, 1, 22}}) {
        check(!bad.nextCommandOffset(), "malformed command span admitted");
        check(!bad.appended({40, 1, 20}), "malformed prefix merged");
        check(!IndexedIndirectSpan{0, 2, 20}.appended(bad), "malformed successor merged");
    }
    check(!IndexedIndirectSpan{0, 2, 20}.appended({40, 1, 24}), "different strides merged");
    for (std::uint32_t step : {20U, 24U, 32U}) {
        for (std::uint32_t a = 1; a <= 8; ++a) for (std::uint32_t b = 1; b <= 8; ++b) {
            const IndexedIndirectSpan first{128, a, step};
            const IndexedIndirectSpan next{128 + std::uint64_t{a} * step, b, step};
            const auto joined = first.appended(next, a + b);
            check(joined && joined->offset == first.offset && joined->drawCount == a + b &&
                  joined->effectiveStride() == step && joined->nextCommandOffset() == next.nextCommandOffset(),
                  "valid append changed byte coverage");
            check(!first.appended(next, a + b - 1), "explicit command budget exceeded");
            check(!first.appended(next, 0), "zero command budget admitted work");
            auto gap = next; gap.offset += 4;
            check(!first.appended(gap), "gapped command intervals merged");
            check(first.drawCount == a && next.drawCount == b, "append mutated its inputs");
        }
    }
    std::cout << checks << " indexed indirect span contracts passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}

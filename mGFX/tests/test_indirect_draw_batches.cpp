#include "mgfx/IndirectDrawBatches.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace mgfx;
static_assert(indirectDrawBatchLimit(false, 64) == 1);
static_assert(indirectDrawBatchLimit(true, 64) == 64);
static_assert(indirectDrawBatchLimit(false, 0) == 0);
static_assert(indirectDrawBatchLimit(true, 0) == 0);

int main() try {
    unsigned checks = 0;
    const auto check = [&](bool okay, const char* why) {
        ++checks; if (!okay) throw std::runtime_error(why);
    };
    for (std::uint32_t bytes : {16U, 20U}) for (std::uint32_t stride : {0U, bytes, 32U}) {
        for (std::uint32_t count = 0; count <= 17; ++count) for (std::uint32_t limit = 1; limit <= 7; ++limit) {
            auto batches = IndirectDrawBatches::make(128, count, stride, bytes, limit);
            check(bool(batches), "valid interval rejected");
            const auto step = count == 1U || stride == 0U ? bytes : stride;
            std::uint32_t emitted = 0, calls = 0;
            const auto expectedCalls = (count + limit - 1U) / limit;
            check(batches->remainingBatchCount() == expectedCalls, "initial remaining call count changed");
            while (auto batch = batches->next()) {
                check(batch->drawCount > 0 && batch->drawCount <= limit, "native call exceeded device count");
                check(batch->offset == 128 + std::uint64_t{emitted} * step && batch->stride == step,
                      "command order, offset or stride changed");
                emitted += batch->drawCount; ++calls;
                check(batches->remainingBatchCount() == expectedCalls - calls,
                      "remaining call count disagrees with partition progress");
            }
            check(emitted == count && calls == (count + limit - 1U) / limit, "command coverage/call count changed");
            check(!batches->next(), "exhausted partition produced another call");
            check(batches->remainingBatchCount() == 0, "exhausted partition retained calls");
        }
    }
    auto empty = IndirectDrawBatches::make(3, 0, 1, 0, 0);
    check(empty && empty->remainingBatchCount() == 0 && !empty->next()
          && empty->remainingBatchCount() == 0, "zero work required native capacity");
    for (auto invalid : {IndirectDrawBatches::make(2, 1, 20, 20, 1),
                         IndirectDrawBatches::make(0, 2, 16, 20, 1),
                         IndirectDrawBatches::make(0, 2, 22, 20, 1),
                         IndirectDrawBatches::make(0, 1, 0, 20, 0),
                         IndirectDrawBatches::make(0, 1, 0, 0, 1)})
        check(!invalid, "invalid interval/capability accepted");
    constexpr auto max = std::numeric_limits<std::uint64_t>::max();
    check(!IndirectDrawBatches::make(max - 3, 1, 0, 20, 1), "64-bit read overflow accepted");
    auto tail = IndirectDrawBatches::make(max - 55, 2, 32, 20, 1);
    check(bool(tail), "unread final padding rejected a valid range");
    check(tail->next()->offset == max - 55 && tail->next()->offset == max - 23 && !tail->next(),
          "last padded command offset changed");
    auto large = IndirectDrawBatches::make(std::uint64_t{1} << 33, 7, 32, 20, 3);
    check(large && large->next()->drawCount == 3 && large->next()->offset == (std::uint64_t{1} << 33) + 96,
          "large native batch offset truncated");
    constexpr auto maxCount = std::numeric_limits<std::uint32_t>::max();
    for (std::uint32_t limit : {1U, 2U, 4096U, maxCount - 1U, maxCount}) {
        auto full = IndirectDrawBatches::make(0, maxCount, 20, 20, limit);
        const auto expected = static_cast<std::uint32_t>((std::uint64_t{maxCount} + limit - 1U) / limit);
        check(full && full->remainingBatchCount() == expected,
              "uint32-max remaining call count overflowed");
        check(full->remainingBatchCount() == expected, "remaining count query consumed commands");
        check(full->next()->drawCount == limit && full->remainingBatchCount() == expected - 1U,
              "uint32-max remaining call count lost progress");
    }
    auto huge = IndirectDrawBatches::make(0, maxCount, 20, 20, maxCount - 1U);
    check(huge && huge->next()->drawCount == maxCount - 1U, "maximum command count truncated");
    const auto last = huge->next();
    check(last && last->drawCount == 1 && last->offset == std::uint64_t{maxCount - 1U} * 20 && !huge->next(),
          "maximum command prefix lost its final command");
    std::cout << checks << " native indirect partition checks passed\n";
    return 0;
} catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }

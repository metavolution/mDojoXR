#include "StreamingOptions.h"

#include <cstdlib>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace { std::size_t allocations = 0; }
void* operator new(std::size_t n) {
    ++allocations;
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {
using streaming_showcase::parseStreamingOptions;
static_assert(noexcept(parseStreamingOptions(0, nullptr, 0)));

void check(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}

void accepted(std::initializer_list<const char*> args, std::size_t count,
              std::size_t capacity, bool release, const char* message,
              std::size_t nearest = 0, unsigned hysteresis = 0,
              double radiusSquared = std::numeric_limits<double>::infinity(), bool prepareNearest = false,
              bool bounds = false, std::optional<double> preparationRadiusSquared = std::nullopt,
              double lookaheadSeconds = 0) {
    const auto before = allocations;
    const auto result = parseStreamingOptions(static_cast<int>(args.size()), args.begin(), count);
    check(before == allocations, "option parsing must not allocate");
    check(result && result->replayWindowCapacity == capacity &&
          result->nearestReplayCapacity == nearest && result->releaseDormant == release &&
          result->nearestReplayHysteresisPercent == hysteresis &&
          result->nearestReplayRadiusSquared == radiusSquared && result->prepareNearest == prepareNearest &&
          result->replayBounds == bounds && result->preparationLookaheadSeconds == lookaheadSeconds &&
          result->nearestPreparationRadiusSquared == preparationRadiusSquared.value_or(radiusSquared), message);
}

void rejected(std::initializer_list<const char*> args, std::size_t count, const char* message) {
    const auto before = allocations;
    const auto result = parseStreamingOptions(static_cast<int>(args.size()), args.begin(), count);
    check(before == allocations, "option rejection must not allocate");
    check(!result && result.error() && *result.error(), message);
}
} // namespace

int main() {
    accepted({"demo"}, 4, 0, false, "default is append only and retains dormant scenes");
    accepted({"demo", "--replay-window=4"}, 4, 4, false, "window alone keeps release off");
    accepted({"demo", "--replay-window=2", "--release-dormant"}, 4, 2, true,
             "window then release accepted");
    accepted({"demo", "--release-dormant", "--replay-window=0002"}, 4, 2, true,
             "release then window accepted");
    accepted({"demo", "--replay-nearest=0002"}, 4, 0, false, "nearest capacity accepted", 2);
    accepted({"demo", "--replay-nearest=4"}, 4, 0, false, "nearest exact chunk count accepted", 4);
    accepted({"demo", "--replay-bounds", "--replay-nearest=2"}, 4, 0, false,
             "bounds before nearest accepted", 2, 0, std::numeric_limits<double>::infinity(), false, true);
    accepted({"demo", "--replay-nearest=2", "--replay-bounds"}, 4, 0, false,
             "bounds after nearest accepted", 2, 0, std::numeric_limits<double>::infinity(), false, true);
    accepted({"demo", "--replay-bounds", "--prepare-nearest", "--replay-radius=3",
              "--replay-hysteresis=10", "--replay-nearest=2"}, 4, 0, false,
             "bounds with preparation, radius and hysteresis accepted", 2, 10, 9, true, true);
    rejected({"demo", "--replay-bounds"}, 4, "bounds require nearest");
    rejected({"demo", "--replay-window=1", "--replay-bounds"}, 4, "bounds with window require nearest");
    rejected({"demo", "--replay-nearest=1", "--replay-bounds", "--replay-bounds"}, 4, "duplicate bounds rejected");
    rejected({"demo", "--replay-nearest=1", "--replay-bounds=1"}, 4, "bounds value rejected");
    rejected({"demo", "--replay-nearest=1", "--replay-bounds="}, 4, "empty bounds value rejected");
    rejected({"demo", "--replay-nearest=1", "--replay-bounds", "--release-dormant"}, 4, "bounds retain release conflict");
    rejected({"demo", "--replay-bounds", "--", "--replay-nearest=1"}, 4, "terminator does not satisfy bounds dependency");
    accepted({"demo", "--", "--replay-bounds"}, 4, 0, false, "terminator ignores bounds");
    accepted({"demo", "--replay-bounds", "--replay-nearest=1", "--", "--replay-bounds=1"}, 4, 0, false,
             "terminator preserves bounds", 1, 0, std::numeric_limits<double>::infinity(), false, true);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=2"}, 4, 0, false,
             "preparation before nearest accepted", 2, 0, std::numeric_limits<double>::infinity(), true);
    accepted({"demo", "--replay-nearest=2", "--replay-radius=3", "--prepare-nearest"}, 4, 0, false,
             "preparation after nearest accepted", 2, 0, 9, true);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=2", "--replay-radius=3"}, 4, 0, false,
             "preparation inherits later replay radius", 2, 0, 9, true);
    accepted({"demo", "--prepare-radius=4", "--prepare-nearest", "--replay-nearest=2"}, 4, 0, false,
             "preparation radius before both dependencies", 2, 0, std::numeric_limits<double>::infinity(), true, false, 16);
    accepted({"demo", "--prepare-radius=4", "--replay-nearest=2", "--prepare-nearest"}, 4, 0, false,
             "preparation radius before nearest and preparation", 2, 0, std::numeric_limits<double>::infinity(), true, false, 16);
    accepted({"demo", "--prepare-nearest", "--prepare-radius=4", "--replay-nearest=2"}, 4, 0, false,
             "preparation radius between preparation and nearest", 2, 0, std::numeric_limits<double>::infinity(), true, false, 16);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=2", "--prepare-radius=4"}, 4, 0, false,
             "preparation radius after preparation and nearest", 2, 0, std::numeric_limits<double>::infinity(), true, false, 16);
    accepted({"demo", "--replay-nearest=2", "--prepare-radius=4", "--prepare-nearest"}, 4, 0, false,
             "preparation radius between nearest and preparation", 2, 0, std::numeric_limits<double>::infinity(), true, false, 16);
    accepted({"demo", "--replay-nearest=2", "--prepare-nearest", "--prepare-radius=4"}, 4, 0, false,
             "preparation radius after both dependencies", 2, 0, std::numeric_limits<double>::infinity(), true, false, 16);
    accepted({"demo", "--prepare-radius=5", "--replay-bounds", "--replay-hysteresis=10",
              "--prepare-nearest", "--replay-radius=3", "--replay-nearest=2"}, 4, 0, false,
             "larger preparation radius remains independent with bounds and hysteresis", 2, 10, 9, true, true, 25);
    accepted({"demo", "--replay-nearest=2", "--replay-radius=5", "--prepare-nearest", "--prepare-radius=2"}, 4, 0, false,
             "smaller preparation radius remains independent", 2, 0, 25, true, false, 4);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=1", "--prepare-radius=1e154"}, 4, 0, false,
             "large finite preparation square accepted", 1, 0, std::numeric_limits<double>::infinity(), true, false, 1e154 * 1e154);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=1", "--prepare-radius=1e-160"}, 4, 0, false,
             "small nonzero preparation square accepted", 1, 0, std::numeric_limits<double>::infinity(), true, false, 1e-160 * 1e-160);
    rejected({"demo", "--replay-nearest=1", "--prepare-radius=2"}, 4, "preparation radius requires preparation");
    rejected({"demo", "--prepare-radius=2"}, 4, "preparation radius alone requires preparation");
    rejected({"demo", "--replay-nearest=1", "--prepare-nearest", "--prepare-radius=2", "--prepare-radius=3"}, 4,
             "duplicate preparation radius rejected");
    for (const char* invalid : {"--prepare-radius", "--prepare-radius=", "--prepare-radius=0",
                                "--prepare-radius=-0", "--prepare-radius=-1", "--prepare-radius=+1",
                                "--prepare-radius=nan", "--prepare-radius=inf", "--prepare-radius=-inf",
                                "--prepare-radius=1x", "--prepare-radius=1.2.3", "--prepare-radius= 1",
                                "--prepare-radius=1 ", "--prepare-radius=1e200", "--prepare-radius=1e-200",
                                "--prepare-radius=1e9999", "--prepare-radius=1e-9999"})
        rejected({"demo", "--replay-nearest=1", "--prepare-nearest", invalid}, 4, "invalid preparation radius rejected");
    rejected({"demo", "--replay-nearest=1", "--prepare-radius=2", "--", "--prepare-nearest"}, 4,
             "terminator does not satisfy preparation radius dependency");
    accepted({"demo", "--", "--prepare-radius=0"}, 4, 0, false, "terminator ignores preparation radius");
    accepted({"demo", "--prepare-nearest", "--replay-nearest=1", "--prepare-radius=2", "--", "--prepare-radius=0"},
             4, 0, false, "terminator preserves preparation radius", 1, 0, std::numeric_limits<double>::infinity(), true, false, 4);
    rejected({"demo", "--prepare-nearest"}, 4, "preparation requires nearest");
    accepted({"demo", "--prepare-lookahead=0", "--prepare-nearest", "--replay-nearest=2"}, 4,
             0, false, "explicit zero lookahead before both dependencies", 2, 0,
             std::numeric_limits<double>::infinity(), true, false, std::nullopt, 0);
    accepted({"demo", "--replay-nearest=2", "--prepare-lookahead=2.5e0", "--prepare-nearest"}, 4,
             0, false, "exponent lookahead between dependencies", 2, 0,
             std::numeric_limits<double>::infinity(), true, false, std::nullopt, 2.5);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=2", "--prepare-lookahead=1e1"}, 4,
             0, false, "maximum lookahead after dependencies", 2, 0,
             std::numeric_limits<double>::infinity(), true, false, std::nullopt, 10);
    accepted({"demo", "--prepare-nearest", "--replay-nearest=2", "--replay-radius=3",
              "--prepare-radius=4", "--prepare-lookahead=0.5", "--replay-bounds"}, 4,
             0, false, "lookahead leaves replay radius and bounds independent", 2, 0, 9, true, true, 16, 0.5);
    rejected({"demo", "--replay-nearest=1", "--prepare-lookahead=0"}, 4,
             "lookahead requires preparation even at zero");
    rejected({"demo", "--prepare-lookahead=1"}, 4, "lookahead alone requires preparation");
    rejected({"demo", "--prepare-nearest", "--prepare-lookahead=1"}, 4,
             "lookahead retains nearest dependency");
    rejected({"demo", "--prepare-nearest", "--replay-nearest=1", "--prepare-lookahead=0", "--prepare-lookahead=0"}, 4,
             "duplicate zero lookahead rejected");
    rejected({"demo", "--prepare-nearest", "--replay-nearest=1", "--prepare-lookahead=0", "--prepare-lookahead=1"}, 4,
             "duplicate lookahead after zero rejected");
    for (const char* invalid : {"--prepare-lookahead", "--prepare-lookahead=", "--prepare-lookahead=-0",
                                "--prepare-lookahead=-1", "--prepare-lookahead=+1", "--prepare-lookahead=nan",
                                "--prepare-lookahead=inf", "--prepare-lookahead=-inf", "--prepare-lookahead=10.0001",
                                "--prepare-lookahead=1x", "--prepare-lookahead=1.2.3", "--prepare-lookahead= 1",
                                "--prepare-lookahead=1 ", "--prepare-lookahead=1e9999", "--prepare-lookahead=1e-9999"})
        rejected({"demo", "--replay-nearest=1", "--prepare-nearest", invalid}, 4,
                 "invalid lookahead rejected");
    rejected({"demo", "--replay-nearest=1", "--prepare-lookahead=0", "--", "--prepare-nearest"}, 4,
             "terminator does not satisfy lookahead dependency");
    accepted({"demo", "--", "--prepare-lookahead=invalid"}, 4, 0, false, "terminator ignores lookahead");
    accepted({"demo", "--prepare-nearest", "--replay-nearest=1", "--prepare-lookahead=2",
              "--", "--prepare-lookahead=invalid"}, 4, 0, false, "terminator preserves lookahead", 1, 0,
             std::numeric_limits<double>::infinity(), true, false, std::nullopt, 2);
    rejected({"demo", "--prepare-nearest", "--prepare-radius=2"}, 4, "preparation radius retains nearest dependency");
    rejected({"demo", "--replay-window=1", "--prepare-nearest"}, 4, "preparation with window requires nearest");
    rejected({"demo", "--replay-nearest=1", "--prepare-nearest", "--prepare-nearest"}, 4, "duplicate preparation rejected");
    rejected({"demo", "--replay-nearest=1", "--prepare-nearest=1"}, 4, "preparation value rejected");
    rejected({"demo", "--replay-nearest=1", "--prepare-nearest="}, 4, "empty preparation value rejected");
    rejected({"demo", "--replay-nearest=1", "--prepare-nearest", "--release-dormant"}, 4, "preparation retains release conflict");
    rejected({"demo", "--prepare-nearest", "--", "--replay-nearest=1"}, 4, "terminator does not satisfy preparation dependency");
    accepted({"demo", "--", "--prepare-nearest"}, 4, 0, false, "terminator ignores preparation");
    accepted({"demo", "--prepare-nearest", "--replay-nearest=1", "--", "--prepare-nearest"}, 4, 0, false,
             "terminator preserves preparation", 1, 0, std::numeric_limits<double>::infinity(), true);
    accepted({"demo", "--replay-nearest=2", "--replay-radius=1.5"}, 4, 0, false,
             "decimal radius after nearest", 2, 0, 2.25);
    accepted({"demo", "--replay-radius=2e1", "--replay-nearest=2", "--replay-hysteresis=10"}, 4, 0, false,
             "exponent radius before nearest", 2, 10, 400);
    rejected({"demo", "--replay-radius=1"}, 4, "radius requires nearest");
    rejected({"demo", "--replay-window=1", "--replay-radius=1"}, 4, "radius with window requires nearest");
    rejected({"demo", "--replay-nearest=1", "--replay-radius=1", "--replay-radius=2"}, 4, "duplicate radius rejected");
    for (const char* invalid : {"--replay-radius", "--replay-radius=", "--replay-radius=0",
                                "--replay-radius=-0", "--replay-radius=-1", "--replay-radius=+1", "--replay-radius=nan",
                                "--replay-radius=inf", "--replay-radius=-inf", "--replay-radius=1x",
                                "--replay-radius= 1", "--replay-radius=1 ",
                                "--replay-radius=1e200", "--replay-radius=1e-200",
                                "--replay-radius=1e9999", "--replay-radius=1e-9999"})
        rejected({"demo", "--replay-nearest=1", invalid}, 4, "invalid radius rejected");
    accepted({"demo", "--replay-nearest=2", "--replay-hysteresis=0"}, 4, 0, false,
             "zero hysteresis after nearest accepted", 2, 0);
    accepted({"demo", "--replay-hysteresis=0", "--replay-nearest=2"}, 4, 0, false,
             "zero hysteresis before nearest accepted", 2, 0);
    accepted({"demo", "--replay-nearest=2", "--replay-hysteresis=10"}, 4, 0, false,
             "hysteresis after nearest accepted", 2, 10);
    accepted({"demo", "--replay-hysteresis=10", "--replay-nearest=2"}, 4, 0, false,
             "hysteresis before nearest accepted", 2, 10);
    accepted({"demo", "--replay-nearest=2", "--replay-hysteresis=50"}, 4, 0, false,
             "maximum hysteresis after nearest accepted", 2, 50);
    accepted({"demo", "--replay-hysteresis=50", "--replay-nearest=2"}, 4, 0, false,
             "maximum hysteresis before nearest accepted", 2, 50);
    accepted({"demo", "--replay-nearest=2", "--replay-hysteresis=0010"}, 4, 0, false,
             "leading zeroes in hysteresis accepted", 2, 10);
    rejected({"demo", "--replay-hysteresis=0"}, 4, "zero hysteresis requires nearest");
    rejected({"demo", "--replay-hysteresis=10"}, 4, "hysteresis requires nearest");
    rejected({"demo", "--replay-window=2", "--replay-hysteresis=0"}, 4,
             "hysteresis with window requires nearest");
    rejected({"demo", "--replay-nearest=2", "--replay-hysteresis=0", "--replay-hysteresis=0"}, 4,
             "duplicate zero hysteresis rejected");
    rejected({"demo", "--replay-nearest=2", "--replay-hysteresis=0", "--replay-hysteresis=10"}, 4,
             "duplicate hysteresis after zero rejected");
    for (const char* invalid : {"--replay-hysteresis", "--replay-hysteresis=",
                                "--replay-hysteresis=51", "--replay-hysteresis=-1",
                                "--replay-hysteresis=+1", "--replay-hysteresis= 1",
                                "--replay-hysteresis=1 ", "--replay-hysteresis=1x"})
        rejected({"demo", "--replay-nearest=2", invalid}, 4, "invalid hysteresis rejected");
    const auto hysteresisOverflow = "--replay-hysteresis=" + std::string(100, '9');
    rejected({"demo", "--replay-nearest=2", hysteresisOverflow.c_str()}, 4,
             "overflowing hysteresis rejected");
    rejected({"demo", "--replay-nearest=2", "--replay-window=3"}, 4,
             "nearest then window rejected");
    rejected({"demo", "--replay-window=3", "--replay-nearest=2"}, 4,
             "window then nearest rejected");
    rejected({"demo", "--prepare-nearest", "--replay-nearest=1", "--replay-window=1"}, 4,
             "preparation retains window conflict");
    rejected({"demo", "--replay-bounds", "--replay-nearest=1", "--replay-window=1"}, 4,
             "bounds retain window conflict");
    rejected({"demo", "--replay-nearest=2", "--release-dormant"}, 4,
             "nearest then release rejected");
    rejected({"demo", "--release-dormant", "--replay-nearest=2"}, 4,
             "release then nearest rejected");
    rejected({"demo", "--replay-nearest=2", "--replay-nearest=3"}, 4,
             "duplicate nearest rejected");
    rejected({"demo", "--replay-nearest"}, 4, "nearest requires equals and value");
    rejected({"demo", "--replay-nearest="}, 4, "empty nearest rejected");
    rejected({"demo", "--replay-nearest=0"}, 4, "zero nearest rejected");
    rejected({"demo", "--replay-nearest=5"}, 4, "nearest above chunk count rejected");
    rejected({"demo", "--replay-nearest=1"}, 0, "nearest with no chunks rejected");
    rejected({"demo", "--replay-nearest=-1"}, 4, "negative nearest rejected");
    rejected({"demo", "--replay-nearest=+1"}, 4, "signed nearest rejected");
    rejected({"demo", "--replay-nearest= 1"}, 4, "whitespace nearest rejected");
    rejected({"demo", "--replay-nearest=1x"}, 4, "trailing nearest text rejected");
    const auto nearestOverflow = "--replay-nearest=" + std::string(100, '9');
    rejected({"demo", nearestOverflow.c_str()}, 4, "overflowing nearest rejected");
    rejected({"demo", "--release-dormant"}, 4, "release requires a window");
    rejected({"demo", "--release-dormant", "--release-dormant", "--replay-window=2"}, 4,
             "duplicate release rejected");
    rejected({"demo", "--replay-window=2", "--replay-window=3"}, 4, "duplicate window rejected");
    for (const char* invalid : {"--replay-window", "--replay-window=", "--replay-window=0",
                                "--replay-window=5", "--replay-window=-1", "--replay-window=+1",
                                "--replay-window= 1", "--replay-window=1x"})
        rejected({"demo", invalid}, 4, "bad or out-of-inventory window rejected");
    const auto overflow = "--replay-window=" + std::string(100, '9');
    rejected({"demo", overflow.c_str()}, 4, "overflowing window rejected");
    accepted({"demo", "--", "--release-dormant", "--replay-window=999", "--replay-nearest=999", "--replay-hysteresis=999", nullptr}, 4, 0, false,
             "terminator ignores later flags and entries");
    rejected({"demo", "--replay-hysteresis=0", "--", "--replay-nearest=2"}, 4,
             "terminator does not satisfy hysteresis dependency");
    rejected({"demo", "--replay-radius=1", "--", "--replay-nearest=2"}, 4,
             "terminator does not satisfy radius dependency");
    accepted({"demo", "--replay-nearest=1", "--replay-radius=2", "--", "--replay-radius=0"},
             4, 0, false, "terminator preserves prior radius", 1, 0, 4);
    accepted({"demo", "--", "--replay-radius=1"}, 4, 0, false,
             "terminator ignores later radius");
    accepted({"demo", "--replay-hysteresis=10", "--replay-nearest=1", "--", "--replay-hysteresis=99"},
             4, 0, false, "terminator preserves prior hysteresis", 1, 10);
    accepted({"demo", "--replay-nearest=1", "--", "--release-dormant"}, 4, 0, false,
             "terminator leaves prior nearest in effect", 1);
    accepted({"demo", "--replay-window=1", "--", "--release-dormant"}, 4, 1, false,
             "terminator leaves prior options in effect");
    const char* argv[] = {"demo", "--quality=high", "--replay-window=3"};
    const auto before = allocations;
    const auto parsed = parseStreamingOptions(3, argv, 4);
    check(before == allocations && parsed && parsed->replayWindowCapacity == 3 &&
          parsed->nearestReplayCapacity == 0 &&
          std::string_view(argv[1]) == "--quality=high" &&
          std::string_view(argv[2]) == "--replay-window=3", "unknown quality argument remains intact");
    check(!parseStreamingOptions(-1, nullptr, 4), "negative argc rejected");
    check(!parseStreamingOptions(1, nullptr, 4), "null argument array rejected");
    rejected({"demo", nullptr}, 4, "null argument before terminator rejected");
    std::cout << "streaming options contract passed\n";
}

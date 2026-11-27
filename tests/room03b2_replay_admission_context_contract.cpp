#include <array>
#include <cstddef>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "render/procedural2B/Room03B2ReplayAdmission.h"

namespace {
using mgfx::procedural2B::AdmissionFailure;
using mgfx::procedural2B::GenerationAdmissionError;
using mgfx::procedural2B::GenerationPolicy;
using mdojo::procedural2B::admitRoom03B2ReplayIncrement;

int checks = 0;
int failures = 0;

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << message << '\n';
    }
}

void contains(std::string_view message, std::string_view field) {
    ++checks;
    if (message.find(field) == std::string_view::npos) {
        ++failures;
        std::cerr << "[FAIL] missing '" << field << "' in: " << message << '\n';
    }
}

template<class Call>
std::string rejection(Call&& call) {
    try {
        call();
        require(false, "over-budget increment must reject");
    } catch (const GenerationAdmissionError& error) {
        require(error.reason == AdmissionFailure::ObjectBudget,
                "native replay rejection must retain its typed ObjectBudget reason");
        return error.what();
    }
    return {};
}

void replayBoundaries() {
    GenerationPolicy policy{}; // Independent fixture: replay96 / living4.
    std::size_t replay = 95;
    std::size_t living = 2;
    admitRoom03B2ReplayIncrement(policy, replay, living, 1, false, "court", "static");
    require(replay == 96 && living == 2, "exact replay boundary must admit without adding a living group");

    for (const auto bucket : std::array<std::string_view, 3>{"static", "dynamic", "living"}) {
        replay = 95;
        living = 2;
        const bool isLiving = bucket == "living";
        const auto index = isLiving ? std::optional<std::size_t>{1} : std::nullopt;
        const auto message = rejection([&] {
            admitRoom03B2ReplayIncrement(policy, replay, living, 2, isLiving,
                                        "sky", bucket, index);
        });
        require(replay == 97 && living == (isLiving ? 3u : 2u),
                "rejection must preserve the existing increment-before-admission order");
        contains(message, "replay items exceeds limit: 97 > 96");
        contains(message, "domain=sky");
        contains(message, std::string("bucket=") + std::string(bucket));
        contains(message, "replayPrevious=95");
        contains(message, "replayIncrement=2");
        contains(message, "replaySubtotal=97");
        contains(message, "replayLimit=96");
        contains(message, isLiving ? "livingGroups=3" : "livingGroups=2");
        contains(message, "livingLimit=4");
        if (isLiving) contains(message, "livingIndex=1");
        else require(message.find("livingIndex=") == std::string::npos,
                     "nonliving failure must not invent a living-group index");
    }
}

void livingBoundariesAndFailureOrder() {
    GenerationPolicy policy{};
    std::size_t replay = 1;
    std::size_t living = 3;
    admitRoom03B2ReplayIncrement(policy, replay, living, 1, true, "garden", "living", 0);
    require(replay == 2 && living == 4, "exact living boundary must admit");
    const auto message = rejection([&] {
        admitRoom03B2ReplayIncrement(policy, replay, living, 1, true, "garden", "living", 1);
    });
    require(replay == 3 && living == 5, "living rejection retains both counted increments");
    contains(message, "living groups exceeds limit: 5 > 4");
    contains(message, "domain=garden");
    contains(message, "bucket=living");
    contains(message, "replayPrevious=2");
    contains(message, "replayIncrement=1");
    contains(message, "replaySubtotal=3");
    contains(message, "replayLimit=96");
    contains(message, "livingGroups=5");
    contains(message, "livingLimit=4");
    contains(message, "livingIndex=1");

    replay = 96;
    living = 4;
    const auto both = rejection([&] {
        admitRoom03B2ReplayIncrement(policy, replay, living, 1, true, "architecture", "living", 0);
    });
    contains(both, "replay items exceeds limit: 97 > 96");
    contains(both, "livingGroups=5");
    require(both.find("living groups exceeds limit") == std::string::npos,
            "replay failure must remain first when both limits are exceeded");
}

void checkedArithmetic() {
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    GenerationPolicy policy{};
    policy.maxReplayItems = max;
    policy.maxLivingGroups = max;
    std::size_t replay = max - 1;
    std::size_t living = 3;
    admitRoom03B2ReplayIncrement(policy, replay, living, 1, false, "sky", "static");
    require(replay == max, "exact SIZE_MAX must not wrap or reject");
    try {
        admitRoom03B2ReplayIncrement(policy, replay, living, 1, true, "sky", "living", 0);
        require(false, "unrepresentable replay sum must reject");
    } catch (const std::overflow_error&) {
        require(replay == max && living == 3, "replay overflow must not wrap or increment living groups");
    }

    replay = 10;
    living = max;
    try {
        admitRoom03B2ReplayIncrement(policy, replay, living, 2, true, "garden", "living", 0);
        require(false, "unrepresentable living count must reject");
    } catch (const std::overflow_error&) {
        require(replay == 12 && living == max,
                "living overflow must preserve the earlier replay increment without wrapping");
    }
}
} // namespace

int main() {
    try {
        replayBoundaries();
        livingBoundariesAndFailureOrder();
        checkedArithmetic();
    } catch (const std::exception& error) {
        require(false, "unexpected exception");
        std::cerr << "  " << error.what() << '\n';
    }
    std::cout << "Room03B2 replay admission context: " << checks << " checks, "
              << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

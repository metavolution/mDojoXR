#include <array>
#include <cstddef>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string_view>

#include "render/Room03B2ReplacementBudget.h"

namespace {
using mdojo::Room03B2ImageResidency;
using mdojo::Room03B2ReplacementReservation;
using mdojo::reserveRoom03B2Replacement;
using mdojo::verifyRoom03B2Replacement;
using Tier = mdojo::room03b2::Tier;
constexpr std::size_t MiB = 1024u * 1024u;
int checks = 0;
int failures = 0;
const char* context = "initialization";

void require(bool condition, const char* message) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << context << ": " << message << '\n';
    }
}

template<class Exception = std::runtime_error, class Call>
void rejects(Call&& call, const char* message) {
    try {
        call();
        require(false, message);
    } catch (const Exception&) {
        require(true, message);
    } catch (const std::exception& error) {
        require(false, message);
        std::cerr << "  unexpected exception: " << error.what() << '\n';
    }
}

void accepts(const Room03B2ReplacementReservation& reservation,
             Room03B2ImageResidency candidate, std::size_t prepared) {
    try {
        verifyRoom03B2Replacement(reservation, candidate, prepared);
        require(true, "candidate within all ceilings must pass");
    } catch (const std::exception& error) {
        require(false, "candidate within all ceilings must pass");
        std::cerr << "  unexpected exception: " << error.what() << '\n';
    }
}

struct Pair {
    const char* name;
    Tier activeTier;
    Tier candidateTier;
    std::size_t activeLimitMiB;
    std::size_t candidateLimitMiB;
    std::size_t peakMiB;
    std::size_t maxActiveMiB;
    std::size_t candidatePreparedMiB;
    const char* activeLabel;
    const char* candidateLabel;
};

// Independent policy fixtures: payloads 8/24/96 MiB, images 20/52/196 MiB.
// Both the active-tier ceiling and the two-generation ceiling must hold.
constexpr std::array<Pair, 9> pairs{{
    {"low -> low", Tier::Low, Tier::Low, 20, 20, 28, 8, 8, "low", "low"},
    {"low -> med", Tier::Low, Tier::Med, 20, 52, 76, 20, 24, "low", "med"},
    {"low -> high", Tier::Low, Tier::High, 20, 196, 292, 20, 96, "low", "high"},
    {"med -> low", Tier::Med, Tier::Low, 52, 20, 76, 52, 8, "med", "low"},
    {"med -> med", Tier::Med, Tier::Med, 52, 52, 76, 24, 24, "med", "med"},
    {"med -> high", Tier::Med, Tier::High, 52, 196, 292, 52, 96, "med", "high"},
    {"high -> low", Tier::High, Tier::Low, 196, 20, 292, 196, 8, "high", "low"},
    {"high -> med", Tier::High, Tier::Med, 196, 52, 292, 196, 24, "high", "med"},
    {"high -> high", Tier::High, Tier::High, 196, 196, 292, 96, 96, "high", "high"},
}};

void pairContract(const Pair& pair) {
    context = pair.name;
    const auto oldLimit = pair.activeLimitMiB * MiB;
    const auto newLimit = pair.candidateLimitMiB * MiB;
    const auto prepared = pair.candidatePreparedMiB * MiB;
    const auto maxActive = pair.maxActiveMiB * MiB;
    const auto reserve = [&](std::size_t bytes, std::size_t declaredLimit) {
        return reserveRoom03B2Replacement(pair.activeTier, {bytes, declaredLimit},
                                         pair.candidateTier);
    };
    const auto empty = reserve(0, oldLimit);
    require(empty.activeImages == 0 && empty.activeImageLimit == oldLimit &&
            empty.candidateImages == newLimit && empty.peakImages == pair.peakMiB * MiB &&
            empty.candidatePreparedPayload == prepared &&
            std::string_view(empty.activeTier) == pair.activeLabel &&
            std::string_view(empty.candidateTier) == pair.candidateLabel,
            "reservation must bind independent tier and peak fixtures");
    accepts(empty, {0, newLimit}, 0);
    accepts(empty, {newLimit, newLimit}, prepared);

    const auto boundary = reserve(maxActive, oldLimit);
    require(boundary.activeImages == maxActive, "reservation must retain actual active bytes");
    accepts(boundary, {newLimit, newLimit}, prepared);
    rejects([&] { (void)reserve(maxActive + 1, oldLimit); },
            "one byte above the binding active/combined ceiling must reject");
    rejects([&] { (void)reserve(oldLimit + 1, oldLimit); },
            "active image overrun must reject independently of replacement headroom");
    for (const auto wrongLimit : {std::size_t{0}, oldLimit - 1, oldLimit + 1})
        rejects([&] { (void)reserve(0, wrongLimit); },
                "incorrect active declared allowance must reject");

    for (const auto wrongLimit : {std::size_t{0}, newLimit - 1, newLimit + 1})
        rejects([&] { verifyRoom03B2Replacement(boundary, {0, wrongLimit}, 0); },
                "incorrect candidate declared allowance must reject");
    rejects([&] { verifyRoom03B2Replacement(boundary, {newLimit + 1, newLimit}, prepared); },
            "candidate image overrun must reject");
    rejects([&] { verifyRoom03B2Replacement(boundary, {newLimit, newLimit}, prepared + 1); },
            "prepared-payload overrun must reject even if image bytes fit");
    // A rejection consumes no allowance or state; the original boundary still passes.
    accepts(boundary, {newLimit, newLimit}, prepared);
}

void combinedVerificationContract() {
    for (const auto& pair : pairs) {
        if (pair.activeTier != pair.candidateTier) continue;
        context = pair.name;
        const auto limit = pair.activeLimitMiB * MiB;
        const auto prepared = pair.candidatePreparedMiB * MiB;
        auto reservation = reserveRoom03B2Replacement(pair.activeTier,
            {pair.maxActiveMiB * MiB, limit}, pair.candidateTier);
        accepts(reservation, {limit, limit}, prepared);
        // Deliberately synthetic verification input, NOT a reserve() output:
        // isolate the combined check while both individual image ceilings fit.
        ++reservation.activeImages;
        require(reservation.activeImages <= limit, "combined fixture must fit active ceiling");
        rejects([&] { verifyRoom03B2Replacement(reservation, {limit, limit}, prepared); },
                "one byte above combined ceiling must reject despite valid individual costs");
        // One byte less candidate storage restores the exact combined boundary.
        accepts(reservation, {limit - 1, limit}, prepared);
    }
}

void invalidTierContract() {
    context = "invalid tiers";
    const auto invalid = static_cast<Tier>(255);
    rejects<std::invalid_argument>([&] {
        (void)reserveRoom03B2Replacement(invalid, {0, 20 * MiB}, Tier::Low);
    }, "invalid active tier must reject");
    rejects<std::invalid_argument>([&] {
        (void)reserveRoom03B2Replacement(Tier::Low, {0, 20 * MiB}, invalid);
    }, "invalid candidate tier must reject");
}

void overflowContract() {
    context = "checked combined arithmetic";
    constexpr auto max = std::numeric_limits<std::size_t>::max();
    // Synthetic arithmetic fixtures exercise the public verification boundary
    // without allocating any of the declared image storage.
    Room03B2ReplacementReservation reservation{max - 2, max, 2, max, 0, "test", "test"};
    accepts(reservation, {2, 2}, 0); // Exact SIZE_MAX must not wrap or reject.
    ++reservation.activeImages;
    rejects<std::overflow_error>([&] {
        verifyRoom03B2Replacement(reservation, {2, 2}, 0);
    }, "unrepresentable combined cost must throw rather than wrap");
    accepts(reservation, {1, 2}, 0);
}

void flowWorkloadContract() {
    context = "Flow environment overlap";
    // Independent small scalar fixture: source=100+20+10*4, partition=200+40,
    // single-adoption staging=300. No native resources need be allocated.
    const mdojo::Room05cReplacementLimits limits{100, 20, 4, 10, 200, 44, 40, 300};
    const auto facts = [&] {
        mdojo::Room03B2Facts result;
        result.nativeTextureByteLimit = 20 * MiB;
        result.preparedComposition = {100, 10, 20};
        result.logicalReplayUploads = {200, 44, 40, 300, 200, 44, 40, 300};
        result.nativeRetainedBufferRequestedBytes = 140;
        return result;
    };
    const auto images = reserveRoom03B2Replacement(Tier::Low, {0, 20 * MiB}, Tier::Low);
    const auto active = facts();
    const auto reservation = mdojo::reserveRoom05cReplacement(images, active, limits, limits);
    require(reservation.bufferOverlapLimit == 380 && reservation.activeBufferRequestedBytes == 140 &&
            reservation.reservedCharge == 20 * MiB + 1080 && reservation.chargeLimit == 28 * MiB + 1080,
            "reservation must include both native buffer generations and finite prepared/partition/staging charges");
    auto candidate = facts();
    candidate.nativeRetainedBufferRequestedBytes = 240;
    mdojo::verifyRoom05cReplacement(reservation, candidate);
    require(true, "exact two-generation buffer boundary must pass");
    auto tooLargeActive = active;
    ++tooLargeActive.nativeRetainedBufferRequestedBytes;
    rejects([&] { (void)mdojo::reserveRoom05cReplacement(images, tooLargeActive, limits, limits); },
            "one byte above finite old+new buffer overlap must reject before construction");
    auto wrongImages = active;
    ++wrongImages.nativeTextureBytes;
    rejects([&] { (void)mdojo::reserveRoom05cReplacement(images, wrongImages, limits, limits); },
            "active image reservation cannot be substituted independently from buffer facts");
    const auto checkCandidate = [&](auto mutate, const char* reason) {
        auto invalid = candidate;
        mutate(invalid);
        rejects([&] { mdojo::verifyRoom05cReplacement(reservation, invalid); }, reason);
    };
    checkCandidate([](auto& f) { ++f.nativeRetainedBufferRequestedBytes; }, "native buffer request cannot exceed upload charge");
    checkCandidate([](auto& f) { ++f.preparedComposition.geometryBytes; }, "prepared geometry overrun must reject");
    checkCandidate([](auto& f) { ++f.preparedComposition.uniqueTextureBytes; }, "prepared texture overrun must reject");
    checkCandidate([](auto& f) { ++f.preparedComposition.instances; }, "prepared instance overrun must reject");
    checkCandidate([](auto& f) { ++f.logicalReplayUploads.geometryBytes; }, "upload geometry overrun must reject");
    checkCandidate([](auto& f) { ++f.logicalReplayUploads.textureBytes; }, "upload texture overrun must reject");
    checkCandidate([](auto& f) { ++f.logicalReplayUploads.instanceBytes; }, "upload instance overrun must reject");
    checkCandidate([](auto& f) { ++f.logicalReplayUploads.maxAdoptionStagingBytes; }, "staging peak overrun must reject");
    checkCandidate([](auto& f) { --f.logicalReplayUploads.stagingByteLimit; }, "foreign resolved staging limit must reject");
    checkCandidate([](auto& f) { --f.logicalReplayUploads.geometryByteLimit; }, "foreign resolved geometry limit must reject");
    auto detailedLimits = limits;
    detailedLimits.preparedDerivativeBytes = 12;
    detailedLimits.partitionDerivativeBytes = 24;
    auto detailedActive = active;
    detailedActive.preparedComposition.derivativeBytes = 12;
    detailedActive.preparedComposition.instanceStreamBytes = 40;
    const auto detailed = mdojo::reserveRoom05cReplacement(images, detailedActive, detailedLimits, detailedLimits);
    require(detailed.reservedCharge == reservation.reservedCharge + 36 &&
            detailed.chargeLimit == reservation.chargeLimit + 36,
            "source and partition derivative elements must both be reserved");
    auto detailedCandidate = candidate;
    detailedCandidate.preparedComposition = detailedActive.preparedComposition;
    mdojo::verifyRoom05cReplacement(detailed, detailedCandidate);
    ++detailedCandidate.preparedComposition.derivativeBytes;
    rejects([&] { mdojo::verifyRoom05cReplacement(detailed, detailedCandidate); },
            "unbudgeted source derivatives must reject");
    detailedCandidate.preparedComposition = detailedActive.preparedComposition;
    ++detailedCandidate.preparedComposition.instanceStreamBytes;
    rejects([&] { mdojo::verifyRoom05cReplacement(detailed, detailedCandidate); },
            "all source instance streams must fit, even shadowed arrays");
    auto corruptReservation = reservation;
    --corruptReservation.bufferOverlapLimit;
    rejects([&] { mdojo::verifyRoom05cReplacement(corruptReservation, candidate); },
            "actual adopted overlap must be checked again before publication");
    auto overflowLimits = limits;
    overflowLimits.preparedInstances = std::numeric_limits<std::size_t>::max();
    rejects<std::overflow_error>([&] {
        (void)mdojo::reserveRoom05cReplacement(images, active, limits, overflowLimits);
    }, "unrepresentable candidate payload envelope must reject without allocation");
    mdojo::verifyRoom05cReplacement(reservation, candidate);
    require(true, "failed verification leaves original admitted reservation usable");
}
} // namespace

int main() {
    try {
        for (const auto& pair : pairs) pairContract(pair);
        combinedVerificationContract();
        invalidTierContract();
        overflowContract();
        flowWorkloadContract();
    } catch (const std::exception& error) {
        require(false, "unexpected contract exception");
        std::cerr << "  " << error.what() << '\n';
    }
    std::cout << "Room03B2 replacement budget: " << checks << " checks, "
              << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

#pragma once

// Pure CPU policy for simultaneous Room03B2 environment images. No renderer,
// native owner, recipe parsing or host-profile resolution belongs in this file.
#include <algorithm>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>

#include "app/Room03b2RecipeGrammar.h"
#include "render/procedural2B/Room03B2Facts.h"

namespace mdojo {

struct Room03B2ImageResidency {
    std::size_t bytes = 0;
    std::size_t limit = 0;
};

struct Room03B2ReplacementReservation {
    std::size_t activeImages;
    std::size_t activeImageLimit;
    std::size_t candidateImages;
    std::size_t peakImages;
    std::size_t candidatePreparedPayload;
    const char* activeTier;    // Static policy labels, never borrowed host data.
    const char* candidateTier;
};

namespace room03b2_replacement_detail {
struct TierBudget {
    std::size_t preparedPayload;
    const char* name;
};

[[nodiscard]] constexpr TierBudget tierBudget(room03b2::Tier tier) {
    constexpr std::size_t mib = 1024u * 1024u;
    switch (tier) {
        case room03b2::Tier::Low: return {8u * mib, "low"};
        case room03b2::Tier::Med: return {24u * mib, "med"};
        case room03b2::Tier::High: return {96u * mib, "high"};
    }
    throw std::invalid_argument("Room03B2 replacement has invalid tier");
}

[[nodiscard]] inline std::size_t checkedSum(std::size_t a, std::size_t b) {
    if (b > std::numeric_limits<std::size_t>::max() - a)
        throw std::overflow_error("Room03B2 replacement residency overflow");
    return a + b;
}

[[nodiscard]] inline std::size_t checkedProduct(std::size_t a, std::size_t b) {
    if (b && a > std::numeric_limits<std::size_t>::max() / b)
        throw std::overflow_error("Room03B2 replacement payload overflow");
    return a * b;
}

[[nodiscard]] inline std::size_t imageLimit(std::size_t preparedPayload) {
    return checkedSum(checkedSum(preparedPayload, preparedPayload), 4u * 1024u * 1024u);
}
} // namespace room03b2_replacement_detail

// Reserve before native retirement/construction. This is deliberately
// conservative: different engine generations cannot presume image-cache reuse.
// The ceiling covers environment images only, not staging, driver/global renderer
// storage, gameplay resources or whole-process peak residency.
[[nodiscard]] inline Room03B2ReplacementReservation reserveRoom03B2Replacement(
    room03b2::Tier activeTier, Room03B2ImageResidency active, room03b2::Tier candidateTier) {
    using namespace room03b2_replacement_detail;
    const auto oldBudget = tierBudget(activeTier);
    const auto newBudget = tierBudget(candidateTier);
    const auto oldImageLimit = imageLimit(oldBudget.preparedPayload);
    const auto newImageLimit = imageLimit(newBudget.preparedPayload);
    if (active.limit != oldImageLimit || active.bytes > oldImageLimit)
        throw std::runtime_error("Room03B2 active image accounting is invalid");

    // One full image allowance plus one prepared-payload allowance, using the
    // larger tier in each domain. A smaller actual candidate is not assumed.
    const auto peak = checkedSum(std::max(oldImageLimit, newImageLimit),
                                 std::max(oldBudget.preparedPayload, newBudget.preparedPayload));
    if (checkedSum(active.bytes, newImageLimit) > peak)
        throw std::runtime_error(std::string("Room03B2 replacement image reservation exceeds combined allowance: active tier=") +
            oldBudget.name + " actualBytes=" + std::to_string(active.bytes) +
            " activeLimitBytes=" + std::to_string(oldImageLimit) + " target tier=" + newBudget.name +
            " reservedLimitBytes=" + std::to_string(newImageLimit) + " combinedLimitBytes=" + std::to_string(peak));
    return {active.bytes, oldImageLimit, newImageLimit, peak, newBudget.preparedPayload,
            oldBudget.name, newBudget.name};
}

// Pass the unchanged reservation returned above. Verify actual adopted costs
// before publication; a successful reservation never substitutes for this step.
inline void verifyRoom03B2Replacement(const Room03B2ReplacementReservation& reservation,
                                      Room03B2ImageResidency candidate,
                                      std::size_t candidatePreparedPayload) {
    if (candidate.limit != reservation.candidateImages ||
        candidate.bytes > reservation.candidateImages ||
        candidatePreparedPayload > reservation.candidatePreparedPayload ||
        room03b2_replacement_detail::checkedSum(reservation.activeImages, candidate.bytes) > reservation.peakImages)
        throw std::runtime_error(std::string("Room03B2 replacement residency exceeds reservation: active tier=") +
            reservation.activeTier + " actualBytes=" + std::to_string(reservation.activeImages) +
            " activeLimitBytes=" + std::to_string(reservation.activeImageLimit) + " target tier=" +
            reservation.candidateTier + " actualBytes=" + std::to_string(candidate.bytes) +
            " reservedLimitBytes=" + std::to_string(reservation.candidateImages) +
            " combinedLimitBytes=" + std::to_string(reservation.peakImages));
}

// Extra admission for the opt-in Flow Sanctuary only. Resolve these scalar
// limits from GenerationPolicy/ReplayUploadBudget at the product boundary;
// this pure policy does not duplicate tier constants or own native resources.
struct Room05cReplacementLimits {
    std::size_t preparedGeometryBytes = 0;
    std::size_t preparedTextureBytes = 0;
    std::size_t instanceStride = 0;
    std::size_t preparedInstances = 0;
    std::size_t uploadGeometryBytes = 0;
    std::size_t uploadTextureBytes = 0;
    std::size_t uploadInstanceBytes = 0;
    std::size_t stagingBytes = 0;
    std::size_t preparedDerivativeBytes = 0;
    std::size_t partitionDerivativeBytes = 0;
};

struct Room05cReplacementReservation {
    Room05cReplacementLimits candidate;
    std::size_t activeBufferRequestedBytes = 0;
    std::size_t bufferOverlapLimit = 0;
    // The following charge combines explicitly named logical payload/staging
    // allowances and native requested-buffer/allocated-image observations.
    // It is not an estimate of RSS, VkDeviceMemory or the whole application.
    std::size_t reservedCharge = 0;
    std::size_t chargeLimit = 0;
};

namespace room03b2_replacement_detail {
inline std::size_t preparedInstanceBytes(const Room05cReplacementLimits& limits) {
    if (!limits.instanceStride || !limits.preparedGeometryBytes ||
        !limits.uploadGeometryBytes || !limits.stagingBytes)
        throw std::invalid_argument("Room05c replacement limits are unavailable");
    return checkedProduct(limits.preparedInstances, limits.instanceStride);
}
inline std::size_t bufferLimit(const Room05cReplacementLimits& limits) {
    return checkedSum(limits.uploadGeometryBytes, limits.uploadInstanceBytes);
}
inline std::size_t preparedLimit(const Room05cReplacementLimits& limits) {
    return checkedSum(checkedSum(limits.preparedGeometryBytes, limits.preparedTextureBytes),
                      checkedSum(preparedInstanceBytes(limits), limits.preparedDerivativeBytes));
}
inline void verifyWorkload(const Room03B2Facts& facts, const Room05cReplacementLimits& limits) {
    const auto& uploads = facts.logicalReplayUploads;
    const auto& prepared = facts.preparedComposition;
    if (uploads.geometryByteLimit != limits.uploadGeometryBytes ||
        uploads.textureByteLimit != limits.uploadTextureBytes ||
        uploads.instanceByteLimit != limits.uploadInstanceBytes ||
        uploads.stagingByteLimit != limits.stagingBytes ||
        uploads.geometryBytes > limits.uploadGeometryBytes ||
        uploads.textureBytes > limits.uploadTextureBytes ||
        uploads.instanceBytes > limits.uploadInstanceBytes ||
        uploads.maxAdoptionStagingBytes > limits.stagingBytes ||
        prepared.geometryBytes > limits.preparedGeometryBytes ||
        prepared.uniqueTextureBytes > limits.preparedTextureBytes ||
        prepared.instances > limits.preparedInstances ||
        prepared.derivativeBytes > limits.preparedDerivativeBytes ||
        prepared.instanceStreamBytes > preparedInstanceBytes(limits) ||
        facts.nativeRetainedBufferRequestedBytes > checkedSum(uploads.geometryBytes, uploads.instanceBytes))
        throw std::runtime_error("Room05c replacement workload exceeds its resolved limits");
    (void)preparedInstanceBytes(limits); // Check supplied stride/arithmetic as well.
}
} // namespace room03b2_replacement_detail

// Reserve before wait/construction while the accepted generation is untouched.
// There is one old native environment, one new native environment, the new CPU
// composition, one domain partition and one drained adoption's staging charge.
// No old compiled composition is retained by the presenter. Partition textures
// share immutable prepared payloads, so their storage is not charged twice.
[[nodiscard]] inline Room05cReplacementReservation reserveRoom05cReplacement(
    const Room03B2ReplacementReservation& images, const Room03B2Facts& active,
    const Room05cReplacementLimits& oldLimits, const Room05cReplacementLimits& newLimits) {
    using namespace room03b2_replacement_detail;
    verifyWorkload(active, oldLimits);
    if (active.nativeTextureBytes != images.activeImages ||
        active.nativeTextureByteLimit != images.activeImageLimit)
        throw std::runtime_error("Room05c replacement image reservation does not match active facts");
    const auto oldBuffers = bufferLimit(oldLimits);
    const auto newBuffers = bufferLimit(newLimits);
    const auto bufferPeak = checkedSum(std::max(oldBuffers, newBuffers),
        std::max(checkedSum(oldLimits.preparedGeometryBytes, preparedInstanceBytes(oldLimits)),
                 checkedSum(newLimits.preparedGeometryBytes, preparedInstanceBytes(newLimits))));
    const auto buffers = checkedSum(active.nativeRetainedBufferRequestedBytes, newBuffers);
    if (buffers > bufferPeak)
        throw std::runtime_error("Room05c replacement retained-buffer overlap exceeds allowance");
    const auto partition = checkedSum(newBuffers, newLimits.partitionDerivativeBytes);
    const auto transient = checkedSum(checkedSum(preparedLimit(newLimits), partition), newLimits.stagingBytes);
    const auto reserved = checkedSum(checkedSum(checkedSum(images.activeImages, images.candidateImages), buffers), transient);
    const auto limit = checkedSum(checkedSum(images.peakImages, bufferPeak), transient);
    if (reserved > limit)
        throw std::runtime_error("Room05c replacement combined charge exceeds allowance");
    return {newLimits, active.nativeRetainedBufferRequestedBytes, bufferPeak, reserved, limit};
}

inline void verifyRoom05cReplacement(const Room05cReplacementReservation& reservation,
                                     const Room03B2Facts& candidate) {
    using namespace room03b2_replacement_detail;
    verifyWorkload(candidate, reservation.candidate);
    if (checkedSum(reservation.activeBufferRequestedBytes, candidate.nativeRetainedBufferRequestedBytes) >
        reservation.bufferOverlapLimit)
        throw std::runtime_error("Room05c adopted retained buffers exceed replacement reservation");
}

} // namespace mdojo

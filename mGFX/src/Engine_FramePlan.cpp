// Per-frame temporal rigid admission and bounded predecessor indexing.
// Draw classification and playback ordering remain owned by FrameDrawIndex.
#include "mgfx/Engine.h"
#include "mgfx/Drawable.h"
#include "mgfx/DrawQueue.h"
#include "mgfx/TemporalMotionContract.h"
#include "mgfx/pbr/RenderSchema.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>
#include <vector>

namespace mgfx {
namespace {

[[nodiscard]] bool exactRigidTransformEqual(
        const math::mat4& a, const math::mat4& b) noexcept {
    // Compare mathematical components instead of object bytes. This treats
    // +0/-0 as the same transform and avoids making temporal identity depend
    // on representation padding while still rejecting NaN/changed values.
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            if (a[column][row] != b[column][row]) return false;
        }
    }
    return true;
}

} // namespace

void Engine::resetTemporalRigidIndex() noexcept {
    // Logical reset avoids clearing the construction-sized table on empty or
    // small frames. Clear explicitly before an epoch can alias an older one.
    if (m_temporalRigidIndexEpoch == std::numeric_limits<std::uint32_t>::max()) {
        std::fill(m_temporalRigidIndex.begin(), m_temporalRigidIndex.end(), TemporalRigidIndexEntry{});
        m_temporalRigidIndexEpoch = 1U;
    } else {
        ++m_temporalRigidIndexEpoch;
    }
}

Engine::TemporalRigidIndexEntry* Engine::findTemporalRigidIndexSlot(TemporalObjectId object) noexcept {
    if (m_temporalRigidIndex.empty() || m_temporalRigidIndexEpoch == 0U) return nullptr;
    // Mix high and low ID bits before masking a power-of-two table. Unsigned
    // wrap is intentional; exact identity, never the hash, resolves collisions.
    std::uint64_t hash = object.value;
    hash = (hash ^ (hash >> 30U)) * 0xbf58476d1ce4e5b9ULL;
    hash = (hash ^ (hash >> 27U)) * 0x94d049bb133111ebULL;
    hash ^= hash >> 31U;
    const std::size_t mask = m_temporalRigidIndex.size() - 1U;
    std::size_t slot = static_cast<std::size_t>(hash) & mask;
    // Occupancy is at most half by construction. Still bound probing so an
    // unavailable index degrades temporal admission rather than hanging.
    for (std::size_t probed = 0; probed < m_temporalRigidIndex.size(); ++probed) {
        auto& entry = m_temporalRigidIndex[slot];
        if (entry.epoch != m_temporalRigidIndexEpoch || entry.object.value == object.value) return &entry;
        slot = (slot + 1U) & mask;
    }
    return nullptr;
}

void Engine::prepareTemporalRigidFrame(
        std::uint32_t frameIndex,
        std::span<Drawable::Item> items,
        FrameRenderPlan& plan) {
    if (frameIndex >= m_pendingTemporalRigidFrames.size() ||
        frameIndex >= m_temporalRigidBuffers.size()) {
        throw std::logic_error("temporal rigid frame slot is unavailable");
    }

    auto& rigidCandidate = m_pendingTemporalRigidFrames[frameIndex];
    rigidCandidate.poses.clear();
    rigidCandidate.coherent = true;
    // Construction demand, never late TAA eligibility, owns predecessor work.
    // Keep camera/render-sequence settlement independent of this optional ledger.
    const bool prepareRigidHistory = m_presentationAttachmentPlan.velocityBuffer;
    // A mutable request cannot enlarge the construction-owned matrix buffer or
    // index. Lowering the limit remains conservative temporal pressure.
    const std::size_t maxRigidCandidateObjects = prepareRigidHistory ? std::min({
        static_cast<std::size_t>(m_cfg.maxTemporalRigidObjects),
        m_temporalRigidHistory.capacity(), m_temporalRigidPredecessorValid.size()}) : 0U;
    // History settles after synchronous preparation/recording, so every chunk
    // of an admitted pose observes the same accepted predecessor, hit or miss.
    const std::uint64_t predecessorSequence = m_lastAcceptedRenderSequence;
    math::mat4* previousRigidModels = nullptr;
    if (prepareRigidHistory) {
        resetTemporalRigidIndex();
        previousRigidModels = static_cast<math::mat4*>(
            m_temporalRigidBuffers[frameIndex]->mapped());
        if (!previousRigidModels) {
            throw std::logic_error("temporal rigid frame buffer is not host mapped");
        }
    }

    // The active plan supplies payload snapshots and remains the owner of all
    // classification and pass decisions. Retention can omit an optional payload
    // only for this frame if its bounded lease admission fails.
    // The frozen descriptor and its native owner enter the same frame lifetime.
    // Capacity pressure is ordinary observation admission: omit only this frame's
    // optional payload and leave the requested Engine state intact for a later retry.
    // Contract violations (for example inconsistent byte accounting) still throw.
    auto retainPayload = [this](auto& payload) {
        if (payload.descriptorSet != VK_NULL_HANDLE && payload.resourceOwner
            && !retainFramePayloadResources(payload.resourceOwner, payload.retainedResourceBytes)) {
            payload = {};
        }
    };
    retainPayload(plan.proceduralPayload);
    retainPayload(plan.environmentVolumePayload);
    plan.primaryKind = plan.proceduralPayload.kind();

    // Temporal color history is admitted only when the current frame can
    // prove that its motion/reprojection data describes a real predecessor.
    // Camera history alone does not prove object motion. Eligible rigid draws
    // use accepted object transforms below; joints, arbitrary instances and
    // deformed/external geometry still need richer predecessor contracts.
    // An explicit CPU instance contract may supply copied current world poses.
    // Implicit placeholders still do not prove accepted field correspondence.
    if (!prepareRigidHistory) {
        plan.temporalHistory.reject(TemporalHistoryRejection::NoVelocityConsumer);
    }
    if (prepareRigidHistory && plan.proceduralPayload.descriptorSet != VK_NULL_HANDLE) {
        plan.temporalHistory.reject(TemporalHistoryRejection::ProceduralWorld);
    }
    if (prepareRigidHistory && plan.environmentVolumePayload.valid()) {
        plan.temporalHistory.reject(TemporalHistoryRejection::VolumeObservation);
    }

    plan.writeVelocityBuffer = prepareRigidHistory;
    if (!prepareRigidHistory) {
        // No motion consumer: do not walk the draw list or touch temporal
        // scratch. Mesh playback ignores temporal fields in this configuration.
        return;
    }

    std::size_t windPilotDraws = 0;
    std::size_t instanceMatrixCount = 0;
    for (auto& it : items) {
        // Items may be prepared again. Never inherit readiness from an older plan.
        it.temporalTransformIndex = 0U;
        it.temporalRigidPredecessorValid = false;
        if (!(it.viewMask & kDrawViewMain)) continue;

        const bool hasWind = (it.featureFlags & pbr::kFeatureFlagWindSway) != 0U;
        // These emission controls can change appearance independently of the
        // accepted pose. Arc-length pulse also shares its bit with the
        // experimental color-observation encoding; interpret neither payload here.
        // Bit 13 means gusts when sway is active, otherwise path-travel emission.
        const auto unprovenColorFlags = pbr::kFeatureFlagArcLengthPulse |
            pbr::kFeatureFlagEmissiveScale |
            (hasWind ? 0U : pbr::kFeatureFlagPathTravel);
        if ((it.featureFlags & unprovenColorFlags) != 0U ||
            it.digitalPanelSet != VK_NULL_HANDLE || it.emissionCaptureId != 0U) {
            plan.temporalHistory.reject(TemporalHistoryRejection::UnprovenColorObservation);
        }

        // The current implicit producer writes a zero motion placeholder. A
        // velocity image alone does not prove correspondence to an accepted
        // prior field and view. Keep drawing it, but bypass temporal reuse.
        if (it.renderMode == pbr::RenderMode::ImplicitGBufferInjection) {
            plan.temporalHistory.reject(TemporalHistoryRejection::UnprovenImplicitMotion);
            continue;
        }

        // Blended color has neither its own depth nor a matching motion write.
        // An opaque predecessor behind it cannot justify the composed color.
        // Keep drawing, but use a cold resolve that cannot seed reusable history.
        if (it.translucent) {
            plan.temporalHistory.reject(TemporalHistoryRejection::UnprovenColorObservation);
            continue;
        }

        if (it.temporalInstances) {
            const auto copied = m_drawQueue->temporalInstancePoses();
            const std::size_t first = it.temporalInstanceFirst, count = it.instanceCount;
            const std::size_t instanceBase = m_temporalRigidHistory.capacity();
            // The copied CPU route binds its arena slice at a byte offset and
            // starts instance numbering at zero. A nonzero firstInstance would
            // shift gl_InstanceIndex beyond this batch's predecessor range.
            if (!m_temporalInstancesEnabled || !count || it.firstInstance != 0U ||
                it.isCompact || it.waterVertex || it.usesSceneDepthWater ||
                it.translucent || it.alphaTestedShadow || it.isIndirect || it.hasSkinning ||
                it.externalInstanceStream || it.externalVertexStream || it.featureFlags != 0U ||
                !it.mesh || it.mesh->chunks().size() != 1 || first > copied.size() ||
                count > copied.size() - first) {
                rigidCandidate.coherent = false;
                plan.temporalHistory.reject(TemporalHistoryRejection::InstancedMotion);
                continue;
            }
            if (count > maxRigidCandidateObjects - rigidCandidate.poses.size() ||
                count > instanceBase - instanceMatrixCount) {
                rigidCandidate.coherent = false;
                plan.temporalHistory.reject(TemporalHistoryRejection::RigidHistoryCapacity);
                continue;
            }
            const auto base = instanceBase + instanceMatrixCount;
            bool predecessorsValid = true;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& pose = copied[first + i];
                auto* slot = findTemporalRigidIndexSlot(pose.object);
                if (!pose.object.valid() || pose.object.revision == 0 || !slot ||
                    slot->epoch == m_temporalRigidIndexEpoch) {
                    // Instances have distinct logical identities, including
                    // across batches and direct draws. Equal poses do not make
                    // a reused ID unambiguous; different revisions still share
                    // the same logical ID within this accepted frame.
                    rigidCandidate.coherent = false;
                    predecessorsValid = false;
                    plan.temporalHistory.reject(TemporalHistoryRejection::ConflictingRigidObjectId);
                    continue;
                }
                const auto poseIndex = static_cast<std::uint32_t>(rigidCandidate.poses.size());
                rigidCandidate.poses.push_back(pose);
                *slot = TemporalRigidIndexEntry{pose.object, poseIndex, m_temporalRigidIndexEpoch, true};
                m_temporalRigidPredecessorValid[poseIndex] = 0;
                math::mat4 previous{1.0f};
                if (m_temporalRigidHistory.findPredecessor(pose.object, predecessorSequence, previous)) {
                    previousRigidModels[base + i] = previous;
                } else {
                    predecessorsValid = false;
                    plan.temporalHistory.reject(TemporalHistoryRejection::MissingRigidPredecessor);
                }
            }
            instanceMatrixCount += count;
            if (predecessorsValid) {
                it.temporalTransformIndex = static_cast<std::uint32_t>(base) | MGFX_TEMPORAL_INSTANCE_INDEX_BIT;
                it.temporalRigidPredecessorValid = true;
            }
            continue;
        }

        // The compact vertex stream has no accepted previous-model fetch; its
        // previous clip position uses the current world position. A stable ID
        // alone therefore cannot prove motion for this draw.
        if (it.isCompact) {
            plan.temporalHistory.reject(TemporalHistoryRejection::UnprovenRigidTransform);
            continue;
        }

        bool richerPredecessorRequired = false;
        if (it.instanceCount != 1U || it.isIndirect) {
            plan.temporalHistory.reject(TemporalHistoryRejection::InstancedMotion);
            richerPredecessorRequired = true;
        }
        if (it.hasSkinning ||
            (it.featureFlags & pbr::kFeatureFlagSkinning) != 0U) {
            plan.temporalHistory.reject(TemporalHistoryRejection::Skinning);
            richerPredecessorRequired = true;
        }
        // Admit at most one direct wind draw alongside independently proven rigid draws.
        if (hasWind) ++windPilotDraws;
        const std::uint32_t permittedWindFlags = pbr::kFeatureFlagWindSway |
            pbr::kFeatureFlagWindGust | pbr::kFeatureFlagNoShadows;
        const bool qualifiedWind = admitsTemporalWindPilot({
            .enabled = m_presentationAttachmentPlan.temporalWindPilot,
            .wind = hasWind,
            .firstWindDraw = windPilotDraws == 1,
            .opaque = !it.translucent && !it.alphaTestedShadow && !it.waterVertex,
            .canonicalMesh = !it.isCompact && it.mesh != nullptr,
            .oneChunk = it.mesh && it.mesh->chunks().size() == 1,
            .stableRevision = it.temporalObject.revision != 0,
            .permittedFlags = (it.featureFlags & ~permittedWindFlags) == 0U,
        });
        if ((hasWind && !qualifiedWind) ||
            (it.featureFlags & (pbr::kFeatureFlagEpiSculptKinetic |
                                pbr::kFeatureFlagInspectWetMask)) != 0U) {
            // The wet-mask presentation lift changes only the current vertex
            // position. A previous model cannot prove that surface's motion.
            plan.temporalHistory.reject(TemporalHistoryRejection::ProceduralDeformation);
            richerPredecessorRequired = true;
        }
        if (it.externalInstanceStream || it.externalVertexStream) {
            plan.temporalHistory.reject(TemporalHistoryRejection::ExternalGeometry);
            richerPredecessorRequired = true;
        }
        if (richerPredecessorRequired) {
            continue;
        }

        // The previous shader uses today's wind/gust flags to reconstruct the
        // prior surface. Detect changes automatically, including wind removal.
        // The caller's revision covers mesh/material/LOD and packed overrides.
        const std::uint32_t deformationSignature = hasWind
            ? it.featureFlags & (pbr::kFeatureFlagWindSway | pbr::kFeatureFlagWindGust)
            : 0U;

        // A rigid transform is useful only with caller-owned stable identity.
        // Mesh/material addresses are intentionally not used as a heuristic:
        // several objects may share both while moving independently.
        if (!it.temporalRigidCandidate || !it.temporalObject.valid()) {
            plan.temporalHistory.reject(TemporalHistoryRejection::UnprovenRigidTransform);
            continue;
        }

        // [EDUCATIONAL NOTE: Bounded Current-Frame Rigid Pose Index]
        // Multi-chunk meshes may share one direct-object ID and exact pose;
        // checked instance IDs may not alias another draw. The reused flat table
        // resolves both without sorted-vector insertion shifts. Direct poses
        // retain first-seen lower-half SSBO indices; instance ranges use the
        // disjoint upper half in draw order. Accepted history remains
        // a separate sorted ledger, committed only on successful submission.
        std::size_t poseIndex = rigidCandidate.poses.size();
        TemporalRigidIndexEntry* lookupSlot = findTemporalRigidIndexSlot(it.temporalObject);
        if (lookupSlot && lookupSlot->epoch == m_temporalRigidIndexEpoch)
            poseIndex = lookupSlot->poseIndex;

        if (poseIndex < rigidCandidate.poses.size()) {
            // One logical object may emit several mesh chunks. They must all
            // carry the same group transform; otherwise the ID is ambiguous.
            if (lookupSlot->instanced || lookupSlot->object != it.temporalObject ||
                rigidCandidate.poses[poseIndex].deformationSignature != deformationSignature ||
                !exactRigidTransformEqual(
                    rigidCandidate.poses[poseIndex].model, it.groupModel)) {
                rigidCandidate.coherent = false;
                plan.temporalHistory.reject(
                    TemporalHistoryRejection::ConflictingRigidObjectId);
                continue;
            }
        } else {
            if (!lookupSlot || rigidCandidate.poses.size() >= maxRigidCandidateObjects) {
                rigidCandidate.coherent = false;
                plan.temporalHistory.reject(
                    TemporalHistoryRejection::RigidHistoryCapacity);
                continue;
            }
            poseIndex = rigidCandidate.poses.size();
            rigidCandidate.poses.push_back({it.temporalObject, it.groupModel, deformationSignature});
            // Resolve once per pose, including cold-history misses. Initialize
            // before publishing the lookup index; fresh epochs/pose sets make
            // a full readiness-array clear unnecessary on frames or retries.
            m_temporalRigidPredecessorValid[poseIndex] = 0U;
            math::mat4 previousModel{1.0f};
            if (m_temporalRigidHistory.findPredecessor(
                    it.temporalObject, predecessorSequence, previousModel, deformationSignature)) {
                previousRigidModels[poseIndex] = previousModel;
                m_temporalRigidPredecessorValid[poseIndex] = 1U;
            }
            *lookupSlot = TemporalRigidIndexEntry{
                .object = it.temporalObject,
                .poseIndex = static_cast<std::uint32_t>(poseIndex),
                .epoch = m_temporalRigidIndexEpoch,
            };
        }

        // Duplicate transforms were checked above before using this result.
        if (!m_temporalRigidPredecessorValid[poseIndex]) {
            plan.temporalHistory.reject(TemporalHistoryRejection::MissingRigidPredecessor);
            continue;
        }

        it.temporalTransformIndex = static_cast<std::uint32_t>(poseIndex);
        it.temporalRigidPredecessorValid = true;
    }

}

} // namespace mgfx

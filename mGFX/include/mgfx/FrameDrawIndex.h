#pragma once

// Frame-local draw classification.
//
// Drawable::Item remains the authoritative render submission. This index stores
// only stable item addresses (vector indices) grouped by the bounded pipeline
// families that consume them. Engine rebuilds it once after draw collection and
// every pass borrows it until synchronous RenderGraph execution completes.
//
// The purpose is twofold:
//   1. keep draw-admission rules in one place so opaque/shadow/culling paths
//      cannot silently disagree; and
//   2. turn repeated O(N) pass scans into O(items-in-that-bucket) playback.
//
// It deliberately is not a scene database, render queue owner, or sorting
// framework. Construction prepares finite bucket storage; clear() retains it
// while the original draw list keeps object ownership.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <stdexcept>
#include <vector>

#include "mgfx/DrawCapacity.h"
#include "mgfx/Drawable.h"
#include "mgfx/FrameRenderTypes.h"
#include "mgfx/pbr/CullUniformPacker.h"
#include "mgfx/pbr/RenderSchema.h"

namespace mgfx {

class FrameDrawIndex {
public:
    using ItemIndex = std::uint32_t;
    static constexpr std::uint32_t kDefaultCullingDrawCapacity = 4096;

    explicit FrameDrawIndex(
            std::uint32_t maxDrawItems = kDefaultDrawItemCapacity,
            std::uint32_t maxCullingDraws = kDefaultCullingDrawCapacity,
            bool analyticGuideMaterialsPossible = true,
            bool texturedUnlitMaterialsPossible = false,
            bool digitalPanelsPossible = false,
            bool terrainLayersPossible = false,
            bool compactInstancePipelines = true,
            bool opaqueAlphaMaskPipelines = true,
            std::optional<std::uint32_t> opaqueAlphaMaskRecipeLanes = std::nullopt,
            std::optional<std::uint32_t> opaqueSolidRecipeLanes = std::nullopt)
        : m_drawItemCapacity(maxDrawItems),
          m_genericIndexCapacity(std::min(maxDrawItems, maxCullingDraws)),
          m_analyticGuideMaterialsPossible(analyticGuideMaterialsPossible),
          m_texturedUnlitMaterialsPossible(texturedUnlitMaterialsPossible),
          m_digitalPanelsPossible(digitalPanelsPossible),
          m_terrainLayersPossible(terrainLayersPossible),
          m_compactInstancePipelines(compactInstancePipelines),
          m_opaqueAlphaMaskPipelines(opaqueAlphaMaskPipelines),
          m_opaqueAlphaMaskRecipeLanes(opaqueAlphaMaskRecipeLanes),
          m_opaqueSolidRecipeLanes(opaqueSolidRecipeLanes) {
        if (opaqueSolidRecipeLanes && (*opaqueSolidRecipeLanes & ~0xfU) != 0U)
            throw std::invalid_argument("FrameDrawIndex: invalid opaque solid recipe lanes");
        if (opaqueAlphaMaskRecipeLanes && (*opaqueAlphaMaskRecipeLanes & ~0xfU) != 0U)
            throw std::invalid_argument("FrameDrawIndex: invalid opaque alpha-mask recipe lanes");
        // Reserve every finite bucket before frame work. Derive totals from
        // the tables so a new execution family cannot invalidate the byte guard.
        const std::size_t baseCount = m_texturedUnlitMaterialsPossible ? kOpaqueBucketCount-2u
            : m_analyticGuideMaterialsPossible ? kOpaqueBucketCount - 4u : kOpaqueBucketCount - 6u;
        const std::size_t opaqueCount = baseCount+(m_digitalPanelsPossible?2u:0u);
        const std::uint64_t slots =
            (opaqueCount + kShadowBucketCount + 1ull) * maxDrawItems +
            (opaqueCount + 1ull) * m_genericIndexCapacity;
        if (slots > std::numeric_limits<std::size_t>::max() / sizeof(ItemIndex)) {
            throw std::length_error("FrameDrawIndex: reservation byte count overflow");
        }
        for (std::size_t i = 0; i < kOpaqueBucketCount; ++i)
            if(i<baseCount||(m_digitalPanelsPossible&&i>=kOpaqueBucketCount-2u))m_opaqueEarly[i].reserve(maxDrawItems);
        for (auto& bucket : m_shadow) bucket.reserve(maxDrawItems);
        m_translucent.reserve(maxDrawItems);
        for (std::size_t i = 0; i < kOpaqueBucketCount; ++i)
            if(i<baseCount||(m_digitalPanelsPossible&&i>=kOpaqueBucketCount-2u))m_opaqueLate[i].reserve(m_genericIndexCapacity);
        m_genericCulling.reserve(m_genericIndexCapacity);
        m_runScratch.reserve(maxDrawItems);
        m_itemReorderScratch.reserve(maxDrawItems);
    }

    // Classification facts, not GPU submission or visibility evidence.
    struct CullingAdmission {
        std::uint32_t capacity = 0;
        std::uint32_t admittedIndirectDraws = 0;
        std::uint32_t directFallbackDraws = 0;
        std::uint32_t candidateDraws = 0;
        // Sum of indexCount * instanceCount, saturated at UINT64_MAX.
        std::uint64_t candidateIndices = 0;
        std::uint32_t policyBypassDraws = 0;

        [[nodiscard]] bool overflowed() const noexcept {
            return directFallbackDraws != 0;
        }
    };

    struct GenericHzbPolicy {
        bool adaptive = false;
        std::uint32_t minDraws = 128U;
        std::uint64_t minIndices = 196608ULL;
    };

    struct OpaqueBucketKey {
        MaterialExecutionClass executionClass = MaterialExecutionClass::CorePbr;
        bool doubleSided = false;
        bool compact = false;
    };

    struct ShadowBucketKey {
        bool doubleSided = false;
        bool alphaTested = false;
        bool compact = false;
    };

    enum class OpaqueBucket : std::uint8_t {
        CoreSingleFull,
        CoreDoubleFull,
        CoreSingleCompact,
        CoreDoubleCompact,
        ExtendedSingleFull,
        ExtendedDoubleFull,
        ExtendedSingleCompact,
        ExtendedDoubleCompact,
        UnlitSingleFull,
        UnlitDoubleFull,
        GuideSingleFull,
        GuideDoubleFull,
        TexturedUnlitSingleFull,
        TexturedUnlitDoubleFull,
        DigitalPanelSingleFull,
        DigitalPanelDoubleFull,
        Count,
    };
    static_assert(static_cast<std::size_t>(OpaqueBucket::GuideSingleFull) + 1u ==
                  static_cast<std::size_t>(OpaqueBucket::GuideDoubleFull) &&
                  static_cast<std::size_t>(OpaqueBucket::GuideDoubleFull) + 1u ==
                  static_cast<std::size_t>(OpaqueBucket::TexturedUnlitSingleFull),
                  "guide buckets must precede the optional textured buckets");

    enum class ShadowBucket : std::uint8_t {
        FullSingleOpaque,
        FullSingleAlphaTested,
        FullDoubleOpaque,
        FullDoubleAlphaTested,
        CompactSingleOpaque,
        CompactSingleAlphaTested,
        CompactDoubleOpaque,
        CompactDoubleAlphaTested,
        Count,
    };

    static constexpr std::array<OpaqueBucket,
        static_cast<std::size_t>(OpaqueBucket::Count)> opaqueBucketOrder() noexcept {
        // Early-Z / Adreno LRZ front-to-back bucket order:
        // Foreground CorePbr and ExtendedPbr geometry (court floors, pillars,
        // close props) primes depth and LRZ before distant OpaqueUnlitTextured
        // and OpaqueUnlit selectiveUnlitArchitecture backdrops shade.
        return {{
            OpaqueBucket::CoreSingleFull,
            OpaqueBucket::CoreDoubleFull,
            OpaqueBucket::CoreSingleCompact,
            OpaqueBucket::CoreDoubleCompact,
            OpaqueBucket::ExtendedSingleFull,
            OpaqueBucket::ExtendedDoubleFull,
            OpaqueBucket::ExtendedSingleCompact,
            OpaqueBucket::ExtendedDoubleCompact,
            OpaqueBucket::DigitalPanelSingleFull,
            OpaqueBucket::DigitalPanelDoubleFull,
            OpaqueBucket::GuideSingleFull,
            OpaqueBucket::GuideDoubleFull,
            OpaqueBucket::TexturedUnlitSingleFull,
            OpaqueBucket::TexturedUnlitDoubleFull,
            OpaqueBucket::UnlitSingleFull,
            OpaqueBucket::UnlitDoubleFull,
        }};
    }

    static constexpr std::array<ShadowBucket, 8> shadowBucketOrder() noexcept {
        return {{
            ShadowBucket::FullSingleOpaque,
            ShadowBucket::FullSingleAlphaTested,
            ShadowBucket::FullDoubleOpaque,
            ShadowBucket::FullDoubleAlphaTested,
            ShadowBucket::CompactSingleOpaque,
            ShadowBucket::CompactSingleAlphaTested,
            ShadowBucket::CompactDoubleOpaque,
            ShadowBucket::CompactDoubleAlphaTested,
        }};
    }

    static constexpr OpaqueBucketKey opaqueBucketKey(OpaqueBucket bucket) noexcept {
        switch (bucket) {
        case OpaqueBucket::CoreSingleFull:
            return {MaterialExecutionClass::CorePbr, false, false};
        case OpaqueBucket::CoreDoubleFull:
            return {MaterialExecutionClass::CorePbr, true, false};
        case OpaqueBucket::CoreSingleCompact:
            return {MaterialExecutionClass::CorePbr, false, true};
        case OpaqueBucket::CoreDoubleCompact:
            return {MaterialExecutionClass::CorePbr, true, true};
        case OpaqueBucket::ExtendedSingleFull:
            return {MaterialExecutionClass::ExtendedPbr, false, false};
        case OpaqueBucket::ExtendedDoubleFull:
            return {MaterialExecutionClass::ExtendedPbr, true, false};
        case OpaqueBucket::ExtendedSingleCompact:
            return {MaterialExecutionClass::ExtendedPbr, false, true};
        case OpaqueBucket::ExtendedDoubleCompact:
            return {MaterialExecutionClass::ExtendedPbr, true, true};
        case OpaqueBucket::UnlitSingleFull:
            return {MaterialExecutionClass::OpaqueUnlit, false, false};
        case OpaqueBucket::UnlitDoubleFull:
            return {MaterialExecutionClass::OpaqueUnlit, true, false};
        case OpaqueBucket::GuideSingleFull:
            return {MaterialExecutionClass::OpaqueUnlitGuide, false, false};
        case OpaqueBucket::GuideDoubleFull:
            return {MaterialExecutionClass::OpaqueUnlitGuide, true, false};
        case OpaqueBucket::TexturedUnlitSingleFull:
            return {MaterialExecutionClass::OpaqueUnlitTextured, false, false};
        case OpaqueBucket::TexturedUnlitDoubleFull:
            return {MaterialExecutionClass::OpaqueUnlitTextured, true, false};
        case OpaqueBucket::DigitalPanelSingleFull:
            return {MaterialExecutionClass::DigitalPanel,false,false};
        case OpaqueBucket::DigitalPanelDoubleFull:
            return {MaterialExecutionClass::DigitalPanel,true,false};
        case OpaqueBucket::Count:
            break;
        }
        return {};
    }

    static constexpr ShadowBucketKey shadowBucketKey(ShadowBucket bucket) noexcept {
        switch (bucket) {
        case ShadowBucket::FullSingleOpaque:
            return {false, false, false};
        case ShadowBucket::FullSingleAlphaTested:
            return {false, true, false};
        case ShadowBucket::FullDoubleOpaque:
            return {true, false, false};
        case ShadowBucket::FullDoubleAlphaTested:
            return {true, true, false};
        case ShadowBucket::CompactSingleOpaque:
            return {false, false, true};
        case ShadowBucket::CompactSingleAlphaTested:
            return {false, true, true};
        case ShadowBucket::CompactDoubleOpaque:
            return {true, false, true};
        case ShadowBucket::CompactDoubleAlphaTested:
            return {true, true, true};
        case ShadowBucket::Count:
            break;
        }
        return {};
    }

    static constexpr ShadowBucket shadowBucketFor(ShadowBucketKey key) noexcept {
        const std::uint8_t bits = static_cast<std::uint8_t>(
            (key.compact ? 4u : 0u) |
            (key.doubleSided ? 2u : 0u) |
            (key.alphaTested ? 1u : 0u));
        return static_cast<ShadowBucket>(bits);
    }

    void rebuild(std::span<Drawable::Item> items,
                 std::uint32_t cullingDrawCapacity = kDefaultCullingDrawCapacity,
                 std::optional<math::vec3> occluderReferenceOrigin = std::nullopt,
                 bool opaqueUnlitDedicated = false,
                 bool texturedUnlitDedicated = false,
                 std::optional<GenericHzbPolicy> genericHzbPolicy = std::nullopt) {
        // Capacity admission and enabled guide validation precede clear() and
        // item writes. MaterialLibrary cannot publish a guide material into a
        // disabled Engine; a standalone caller violating that promise is
        // rejected during traversal before its item enters any bucket.
        requireDrawCapacity(DrawCapacityStage::ClassificationItems,
                            items.size(), m_drawItemCapacity,
                            "FrameDrawIndex::rebuild");
        requireDrawCapacity(DrawCapacityStage::CullingIndices,
                            std::min<std::size_t>(items.size(), cullingDrawCapacity),
                            m_genericIndexCapacity, "FrameDrawIndex::rebuild");
        if (m_analyticGuideMaterialsPossible) {
            for (const auto& item : items) {
                if (item.executionClass == MaterialExecutionClass::OpaqueUnlitGuide &&
                    !DrawQueue::analyticGuideDrawSupported(item)) {
                    throw std::invalid_argument("unsupported analytic unlit guide draw");
                }
            }
        }

        clear();
        m_cullingAdmission.capacity = cullingDrawCapacity;

        std::array<pbr::BucketBoundsBuilder, kShadowBucketCount> shadowBoundsBuilders{};
        std::array<bool, kOpaqueBucketCount> opaqueAlreadySorted{};
        opaqueAlreadySorted.fill(true);
        std::array<bool, kShadowBucketCount> shadowAlreadySorted{};
        shadowAlreadySorted.fill(true);
        pbr::BucketBoundsBuilder translucentBoundsBuilder{};
        math::AffineSphereTransform boundsTransform{};
        const std::span<const Drawable::Item> constItems{items};

        for (std::size_t rawIndex = 0; rawIndex < items.size(); ++rawIndex) {
            auto& item = items[rawIndex];
            // Check the actual ABI before bucket classification or coalescing
            // can hide it behind an execution class's full-layout bucket.
            if (item.isCompact && !m_compactInstancePipelines) {
                clear();
                throw std::invalid_argument("compact instance draw requires enabled compact pipelines");
            }
            if (item.hasTerrainLayerBindings ||
                (item.featureFlags & pbr::kFeatureFlagLayeredTerrain) != 0u) {
                if (!m_terrainLayersPossible || !DrawQueue::terrainDrawSupported(item)) {
                    clear();
                    throw std::invalid_argument(
                        "terrain draw requires enabled recipe, complete frozen material and canonical opaque payload");
                }
            }
            // Engine material admission prevents this in a disabled generation;
            // standalone callers still fail closed if they violate that promise.
            if (!m_analyticGuideMaterialsPossible &&
                item.executionClass == MaterialExecutionClass::OpaqueUnlitGuide) {
                // Earlier items may already occupy buckets. Never expose that
                // incomplete classification after rejection; the caller must
                // discard the attempted frame's mutated item records as well.
                // This keeps the ordinary disabled-capability path scan-free.
                clear();
                throw std::invalid_argument("analytic unlit guide draw requires enabled capability");
            }
            if (!m_texturedUnlitMaterialsPossible &&
                item.executionClass == MaterialExecutionClass::OpaqueUnlitTextured) {
                clear();
                throw std::invalid_argument("textured unlit draw requires enabled capability");
            }
            const ItemIndex itemIndex = static_cast<ItemIndex>(rawIndex);
            if(item.executionClass==MaterialExecutionClass::DigitalPanel) {
                if(!m_digitalPanelsPossible||!DrawQueue::digitalPanelDrawSupported(item)||!item.digitalPanelSet) {
                    clear();throw std::invalid_argument("digital panel requires complete enabled frame packet and ordinary opaque surface");
                }
                item.cullingEligible=false;item.multiDrawPacketEligible=false;
            }
            item.cullingIndex = Drawable::Item::kNoCullingIndex;
            // Enforce authored visibility before any whole-bucket summary can
            // hide it. Cached/external submissions may supply their own bounds
            // eligibility; none can opt AlwaysRender back into CPU/GPU culling.
            if ((item.featureFlags & pbr::kFeatureFlagAlwaysRender) != 0u)
                item.cullingEligible = false;
            DrawQueue::prepareItemWorldBounds(item, boundsTransform);

            if (item.translucent) {
                if ((item.viewMask & kDrawViewMain) == 0u) continue;
                m_translucent.push_back(itemIndex);
                if (!m_translucentMayReadClusters && clusterReadingMode(item.renderMode))
                    m_translucentMayReadClusters = true;
                // Demand follows the actual main-view translucent playback set.
                if (requiresOpaqueSceneSample(item.usesRefraction,
                        (item.featureFlags & pbr::kFeatureFlagRefraction) != 0u,
                        (item.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0u)) {
                    m_hasRefractionConsumers = true;
                }
                if (requiresPlanarReflection(item.usesSceneDepthWater,
                        (item.featureFlags & pbr::kFeatureFlagPlanarReflection) != 0u,
                        item.renderMode == pbr::RenderMode::Full, item.usesRefraction,
                        (item.featureFlags & pbr::kFeatureFlagRefraction) != 0u,
                        (item.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0u)) {
                    m_hasPlanarReflectionConsumers = true;
                    if ((item.featureFlags & pbr::kFeatureFlagWaterSurfaceOnly) != 0u)
                        m_hasSurfaceOnlyPlanarConsumers = true;
                }
                translucentBoundsBuilder.add(
                    item.worldBounds, item.cullingEligible,
                    item.isIndirect, item.hasSkinning);
                continue;
            }

            if ((item.viewMask & kDrawViewMain) != 0u) {
                // Main masking is an independent pipeline family. Shadow-only
                // and reflected masks still use their own admitted pipelines.
                if (item.alphaTestedShadow && !m_opaqueAlphaMaskPipelines) {
                    clear();
                    throw std::invalid_argument("main-view masked opaque draw requires enabled opaque alpha-mask pipelines");
                }
                if (item.alphaTestedShadow && m_opaqueAlphaMaskRecipeLanes) {
                    const auto lane = (item.isCompact ? 2u : 0u) | (item.doubleSided ? 1u : 0u);
                    if ((*m_opaqueAlphaMaskRecipeLanes & (1u << lane)) == 0U) {
                        clear();
                        throw std::invalid_argument("main-view masked opaque draw requires a selected alpha-mask recipe lane");
                    }
                }
                const OpaqueBucket opaqueBucket = classifyOpaque(item);
                // Masked and implicit draws own separate pipeline families.
                // Unlit buckets fall back to Core unless the caller proves a
                // dedicated pipeline for this generation and attachment plan.
                if (m_opaqueSolidRecipeLanes && !item.alphaTestedShadow &&
                    item.renderMode != pbr::RenderMode::ImplicitGBufferInjection) {
                    const auto bucketKey = opaqueBucketKey(opaqueBucket);
                    const bool needsSolidLane =
                        bucketKey.executionClass == MaterialExecutionClass::CorePbr ||
                        bucketKey.executionClass == MaterialExecutionClass::ExtendedPbr ||
                        (bucketKey.executionClass == MaterialExecutionClass::OpaqueUnlit &&
                         !opaqueUnlitDedicated) ||
                        (bucketKey.executionClass == MaterialExecutionClass::OpaqueUnlitTextured &&
                         !texturedUnlitDedicated);
                    const auto lane = ((bucketKey.compact || item.isCompact) ? 2u : 0u) |
                                      (bucketKey.doubleSided ? 1u : 0u);
                    if (needsSolidLane && (*m_opaqueSolidRecipeLanes & (1u << lane)) == 0U) {
                        clear();
                        throw std::invalid_argument("main-view opaque draw requires a selected solid recipe lane");
                    }
                }
                if (!m_opaqueMayReadClusters &&
                    opaqueBucketKey(opaqueBucket).executionClass != MaterialExecutionClass::DigitalPanel &&
                    clusterReadingMode(item.renderMode))
                    m_opaqueMayReadClusters = true;
                const std::size_t oIdx = toIndex(opaqueBucket);
                auto& earlyBucket = m_opaqueEarly[oIdx];
                if (!earlyBucket.empty() && opaqueAlreadySorted[oIdx] &&
                    opaqueStateLess(constItems, itemIndex, earlyBucket.back())) {
                    opaqueAlreadySorted[oIdx] = false;
                }
                earlyBucket.push_back(itemIndex);
                if (DrawQueue::usesGenericCulling(item)) {
                    ++m_cullingAdmission.candidateDraws;
                    const auto work = static_cast<std::uint64_t>(item.indexCount) *
                                      static_cast<std::uint64_t>(item.instanceCount);
                    const auto max = std::numeric_limits<std::uint64_t>::max();
                    m_cullingAdmission.candidateIndices =
                        work > max - m_cullingAdmission.candidateIndices
                            ? max : m_cullingAdmission.candidateIndices + work;
                }
            }

            // Shadow visibility is independent of main-view visibility.
            if ((item.viewMask & kDrawViewShadow) != 0u &&
                (item.featureFlags & pbr::kFeatureFlagNoShadows) == 0u) {
                const ShadowBucket shadowBucket = classifyShadow(item);
                const std::size_t s = toIndex(shadowBucket);
                auto& sBucket = m_shadow[s];
                if (!sBucket.empty() && shadowAlreadySorted[s] &&
                    shadowStateLess(constItems, shadowBucketKey(shadowBucket).alphaTested,
                                    itemIndex, sBucket.back())) {
                    shadowAlreadySorted[s] = false;
                }
                sBucket.push_back(itemIndex);
                shadowBoundsBuilders[s].add(
                    item.worldBounds, DrawQueue::usesGenericCulling(item),
                    item.isIndirect, item.hasSkinning);
            }
        }
        m_translucentBounds = translucentBoundsBuilder.finalize();

        // Either threshold admits HZB; zero for either retains eager admission.
        // Capacity overflow remains a separate direct-playback reason.
        const bool bypassGenericHzb = genericHzbPolicy && genericHzbPolicy->adaptive &&
            m_cullingAdmission.candidateDraws < genericHzbPolicy->minDraws &&
            m_cullingAdmission.candidateIndices < genericHzbPolicy->minIndices;

        // State-coherent batching within each opaque pipeline bucket:
        // Group by (material, mesh, instanceBuf/offset, dynamicVbo/offset,
        // renderMode, featureFlags, hasSkinning, jointOffset) with itemIndex as
        // a strict total-order tie-breaker (zero heap allocation, stable order).
        // Assigning generic culling indices AFTER sorting ensures adjacent
        // state-compatible draws also receive contiguous `cullingIndex` slots
        // (`next.cullingIndex == first.cullingIndex + 1`) so MeshPass can
        // coalesce them into multi-draw indirect packets.
        const bool reorderRunsFrontToBack =
            occluderReferenceOrigin.has_value() &&
            std::isfinite(occluderReferenceOrigin->x) &&
            std::isfinite(occluderReferenceOrigin->y) &&
            std::isfinite(occluderReferenceOrigin->z);

        for (const OpaqueBucket bucket : opaqueBucketOrder()) {
            const std::size_t b = toIndex(bucket);
            auto& earlyBucket = m_opaqueEarly[b];
            if (earlyBucket.size() > 1u && !opaqueAlreadySorted[b]) {
                std::sort(earlyBucket.begin(), earlyBucket.end(),
                          [constItems](ItemIndex lhs, ItemIndex rhs) noexcept {
                              return opaqueStateLess(constItems, lhs, rhs);
                          });
            }
            if (reorderRunsFrontToBack && earlyBucket.size() > 1u) {
                reorderOpaqueStateRunsFrontToBack(
                    constItems, *occluderReferenceOrigin, earlyBucket);
            }
            pbr::BucketBoundsBuilder earlyBoundsBuilder{};
            pbr::BucketBoundsBuilder lateBoundsBuilder{};
            for (const ItemIndex itemIndex : earlyBucket) {
                auto& item = items[itemIndex];
                const bool usesGenCull = DrawQueue::usesGenericCulling(item);
                earlyBoundsBuilder.add(
                    item.worldBounds, usesGenCull, item.isIndirect, item.hasSkinning);
                if (usesGenCull) {
                    if (bypassGenericHzb) {
                        ++m_cullingAdmission.policyBypassDraws;
                    } else if (m_genericCulling.size() < cullingDrawCapacity) {
                        item.cullingIndex =
                            static_cast<std::uint32_t>(m_genericCulling.size());
                        m_genericCulling.push_back(itemIndex);
                        m_opaqueLate[b].push_back(itemIndex);
                        lateBoundsBuilder.add(
                            item.worldBounds, usesGenCull, item.isIndirect, item.hasSkinning);
                        ++m_cullingAdmission.admittedIndirectDraws;
                    } else {
                        // Culling is an optimization, not permission to display.
                        // kNoCullingIndex selects MeshPass's direct Early draw;
                        // excluding it from Late prevents duplicate playback.
                        ++m_cullingAdmission.directFallbackDraws;
                    }
                }
            }
            m_opaqueEarlyBounds[b] = earlyBoundsBuilder.finalize();
            m_opaqueLateBounds[b] = lateBoundsBuilder.finalize();
        }

        for (const ShadowBucket bucket : shadowBucketOrder()) {
            const std::size_t s = toIndex(bucket);
            auto& shadowBucket = m_shadow[s];
            if (shadowBucket.size() > 1u && !shadowAlreadySorted[s]) {
                const bool alphaTested = shadowBucketKey(bucket).alphaTested;
                std::sort(shadowBucket.begin(), shadowBucket.end(),
                          [constItems, alphaTested](ItemIndex lhs, ItemIndex rhs) noexcept {
                              return shadowStateLess(constItems, alphaTested, lhs, rhs);
                          });
            }
            m_shadowBounds[s] = shadowBoundsBuilders[s].finalize();
        }
        // The index borrows this frame's item storage; consumers must not
        // substitute another span or mutate it before playback completes.
        m_indexedItems = items.data();
        m_indexedItemCount = items.size();
    }

    [[nodiscard]] bool referencesItems(std::span<const Drawable::Item> items) const noexcept {
        return items.size() == m_indexedItemCount &&
               (items.empty() || items.data() == m_indexedItems);
    }

    [[nodiscard]] bool hasOpaque() const noexcept {
        return !allBucketsEmpty(m_opaqueEarly);
    }

    [[nodiscard]] bool hasGenericCulling() const noexcept {
        return !m_genericCulling.empty();
    }

    [[nodiscard]] CullingAdmission cullingAdmission() const noexcept {
        return m_cullingAdmission;
    }

    [[nodiscard]] bool hasTranslucent() const noexcept {
        return !m_translucent.empty();
    }

    // Conservative shader demand for the actual main-view playback sets.
    // General materials remain possible readers even if their UBO is unlit.
    [[nodiscard]] bool opaqueMayReadClusters() const noexcept { return m_opaqueMayReadClusters; }
    [[nodiscard]] bool translucentMayReadClusters() const noexcept { return m_translucentMayReadClusters; }

    // Demand facts, not visibility or a promise that resources are admitted.
    [[nodiscard]] bool hasRefractionConsumers() const noexcept {
        return m_hasRefractionConsumers;
    }
    [[nodiscard]] bool hasPlanarReflectionConsumers() const noexcept {
        return m_hasPlanarReflectionConsumers;
    }
    [[nodiscard]] bool hasSurfaceOnlyPlanarConsumers() const noexcept {
        return m_hasSurfaceOnlyPlanarConsumers;
    }

    // Submission demand, not camera visibility. Off-camera, skinned and
    // GPU-authored casters remain relevant to the shadow producer.
    [[nodiscard]] bool hasShadowCasters() const noexcept {
        return !allBucketsEmpty(m_shadow);
    }

    [[nodiscard]] std::span<const ItemIndex> opaqueIndices(
            OpaqueDrawPhase phase, OpaqueBucket bucket) const noexcept {
        const auto& buckets = phase == OpaqueDrawPhase::Late ? m_opaqueLate : m_opaqueEarly;
        return buckets[toIndex(bucket)];
    }

    [[nodiscard]] const pbr::BucketBoundsSummary& opaqueBucketBounds(
            OpaqueDrawPhase phase, OpaqueBucket bucket) const noexcept {
        const auto& bounds =
            phase == OpaqueDrawPhase::Late ? m_opaqueLateBounds : m_opaqueEarlyBounds;
        return bounds[toIndex(bucket)];
    }

    [[nodiscard]] std::span<const ItemIndex> shadowIndices(
            ShadowBucket bucket) const noexcept {
        return m_shadow[toIndex(bucket)];
    }

    [[nodiscard]] const pbr::BucketBoundsSummary& shadowBucketBounds(
            ShadowBucket bucket) const noexcept {
        return m_shadowBounds[toIndex(bucket)];
    }

    [[nodiscard]] std::span<const ItemIndex> genericCullingIndices() const noexcept {
        return m_genericCulling;
    }

    [[nodiscard]] std::span<const ItemIndex> translucentIndices() const noexcept {
        return m_translucent;
    }

    [[nodiscard]] const pbr::BucketBoundsSummary& translucentBucketBounds() const noexcept {
        return m_translucentBounds;
    }

    // Computes a deterministic 64-bit packed sort key for an opaque draw item:
    //   [63..60] (4b)  : OpaqueBucket pipeline family
    //   [59]     (1b)  : Non-major-occluder bit (0 = major occluder >= 2.5m drawn first, 1 = regular)
    //   [58..44] (15b) : Quantized front-to-back camera distance band (0.5m bands; 0x7FFFu if unknown)
    //   [43..28] (16b) : Material handle ID (lower 16 bits)
    //   [27..12] (16b) : Mesh pointer / skinning state hash (16 bits)
    //   [11..0]  (12b) : Stable item submission order tie-breaker
    // Quantizes nearest distance into 4 coarse front-to-back bands (<6m, 6..18m,
    // 18..45m, >45m) so state runs sort front-to-back without splitting contiguous
    // multi-draw-indirect spans.
    [[nodiscard]] static constexpr std::uint32_t quantizeCoarseDepthBand(
            float nearestMeters) noexcept {
        if (!(nearestMeters >= 0.0f)) return 0u;
        if (nearestMeters < 6.0f) return 0u;
        if (nearestMeters < 18.0f) return 1u;
        if (nearestMeters < 45.0f) return 2u;
        return 3u;
    }

    [[nodiscard]] static std::uint64_t computeOpaqueSortKey(
            const Drawable::Item& item,
            OpaqueBucket bucket,
            std::optional<math::vec3> occluderReferenceOrigin = std::nullopt,
            ItemIndex itemOrder = 0u) noexcept {
        const std::uint64_t familyBits =
            static_cast<std::uint64_t>(static_cast<std::uint8_t>(bucket) & 0x0Fu);
        bool majorOccluder = false;
        std::uint64_t depthBand = 0x7FFFu;
        if (item.worldBoundsValid && item.worldBounds.radius > 0.0f &&
            std::isfinite(item.worldBounds.radius)) {
            majorOccluder = (item.worldBounds.radius >= 2.5f);
            if (occluderReferenceOrigin &&
                std::isfinite(occluderReferenceOrigin->x) &&
                std::isfinite(occluderReferenceOrigin->y) &&
                std::isfinite(occluderReferenceOrigin->z)) {
                const math::vec3 delta = item.worldBounds.center - *occluderReferenceOrigin;
                const float distSq = glm::dot(delta, delta);
                if (std::isfinite(distSq)) {
                    const float nearest = std::max(0.0f, std::sqrt(distSq) - item.worldBounds.radius);
                    depthBand = static_cast<std::uint64_t>(quantizeCoarseDepthBand(nearest)) & 0x7FFFu;
                }
            } else {
                depthBand = 0u;
            }
        } else if (!occluderReferenceOrigin) {
            depthBand = 0u;
        }
        const std::uint64_t nonMajorBit = majorOccluder ? 0ull : 1ull;
        const std::uint64_t matBits = static_cast<std::uint64_t>(item.material) & 0xFFFFull;
        const auto meshAddr = reinterpret_cast<std::uintptr_t>(item.mesh);
        const std::uint64_t meshHash =
            (((static_cast<std::uint64_t>(meshAddr) >> 4u) ^
              (static_cast<std::uint64_t>(meshAddr) >> 20u)) & 0xFFFEull) |
            (item.hasSkinning ? 1ull : 0ull);
        const std::uint64_t orderBits = static_cast<std::uint64_t>(itemOrder) & 0x0FFFull;
        return (familyBits << 60u) |
               (nonMajorBit << 59u) |
               (depthBand << 44u) |
               (matBits << 28u) |
               (meshHash << 12u) |
               orderBits;
    }

private:
    static constexpr std::size_t kOpaqueBucketCount =
        static_cast<std::size_t>(OpaqueBucket::Count);
    static constexpr std::size_t kShadowBucketCount =
        static_cast<std::size_t>(ShadowBucket::Count);

    template <typename Bucket>
    static constexpr std::size_t toIndex(Bucket bucket) noexcept {
        return static_cast<std::size_t>(bucket);
    }

    static OpaqueBucket classifyOpaque(const Drawable::Item& item) noexcept {
        // Keep family dispatch explicit: a third class cannot be represented
        // by the old Core/Extended boolean. Compact/deformed candidates have
        // already resolved to Core via the shared draw eligibility rule.
        switch (DrawQueue::opaqueExecutionClass(item)) {
        case MaterialExecutionClass::DigitalPanel:
            return item.doubleSided?OpaqueBucket::DigitalPanelDoubleFull:OpaqueBucket::DigitalPanelSingleFull;
        case MaterialExecutionClass::OpaqueUnlitGuide:
            return item.doubleSided ? OpaqueBucket::GuideDoubleFull
                                    : OpaqueBucket::GuideSingleFull;
        case MaterialExecutionClass::OpaqueUnlitTextured:
            return item.doubleSided ? OpaqueBucket::TexturedUnlitDoubleFull
                                    : OpaqueBucket::TexturedUnlitSingleFull;
        case MaterialExecutionClass::OpaqueUnlit:
            return item.doubleSided ? OpaqueBucket::UnlitDoubleFull
                                    : OpaqueBucket::UnlitSingleFull;
        case MaterialExecutionClass::ExtendedPbr:
            if (item.isCompact) {
                return item.doubleSided ? OpaqueBucket::ExtendedDoubleCompact
                                        : OpaqueBucket::ExtendedSingleCompact;
            }
            return item.doubleSided ? OpaqueBucket::ExtendedDoubleFull
                                    : OpaqueBucket::ExtendedSingleFull;
        case MaterialExecutionClass::CorePbr:
        case MaterialExecutionClass::TranslucentUnlit:
            break;
        }
        if (item.isCompact) {
            return item.doubleSided ? OpaqueBucket::CoreDoubleCompact
                                    : OpaqueBucket::CoreSingleCompact;
        }
        return item.doubleSided ? OpaqueBucket::CoreDoubleFull
                                : OpaqueBucket::CoreSingleFull;
    }

    static ShadowBucket classifyShadow(const Drawable::Item& item) noexcept {
        return shadowBucketFor({
            .doubleSided = item.doubleSided,
            .alphaTested = item.alphaTestedShadow,
            .compact = item.isCompact,
        });
    }

    [[nodiscard]] static VkBuffer effectiveVertexBuffer(const Drawable::Item& item) noexcept {
        if (item.dynamicVbo != VK_NULL_HANDLE) return item.dynamicVbo;
        return item.mesh ? item.mesh->vertexBuffer() : VK_NULL_HANDLE;
    }

    [[nodiscard]] static VkBuffer effectiveIndexBuffer(const Drawable::Item& item) noexcept {
        return item.mesh ? item.mesh->indexBuffer() : VK_NULL_HANDLE;
    }

    [[nodiscard]] static bool sameSuballocatedMeshBuffers(
            const Drawable::Item& lhs,
            const Drawable::Item& rhs) noexcept {
        if (lhs.mesh == rhs.mesh) return true;
        if (!lhs.mesh || !rhs.mesh ||
            lhs.dynamicVbo != VK_NULL_HANDLE || rhs.dynamicVbo != VK_NULL_HANDLE) {
            return false;
        }
        const VkBuffer vbo = lhs.mesh->vertexBuffer();
        const VkBuffer ibo = lhs.mesh->indexBuffer();
        return vbo != VK_NULL_HANDLE && ibo != VK_NULL_HANDLE &&
               vbo == rhs.mesh->vertexBuffer() && ibo == rhs.mesh->indexBuffer();
    }

    [[nodiscard]] static bool opaqueStateLess(
            std::span<const Drawable::Item> items,
            ItemIndex lhsIndex,
            ItemIndex rhsIndex) noexcept {
        if (lhsIndex == rhsIndex) return false;
        const auto& lhs = items[lhsIndex];
        const auto& rhs = items[rhsIndex];
        if (lhs.domainArrayMaterial != rhs.domainArrayMaterial) {
            return lhs.domainArrayMaterial < rhs.domainArrayMaterial;
        }
        if (lhs.material != rhs.material) return lhs.material < rhs.material;
        if (lhs.isCompact != rhs.isCompact) {
            return lhs.isCompact < rhs.isCompact;
        }
        if (lhs.rigid32Vertex != rhs.rigid32Vertex) {
            return lhs.rigid32Vertex < rhs.rigid32Vertex;
        }
        if (lhs.affine64Instance != rhs.affine64Instance) {
            return lhs.affine64Instance < rhs.affine64Instance;
        }
        const VkBuffer lhsVbo = effectiveVertexBuffer(lhs);
        const VkBuffer rhsVbo = effectiveVertexBuffer(rhs);
        if (lhsVbo != rhsVbo) {
            return std::less<VkBuffer>{}(lhsVbo, rhsVbo);
        }
        const VkBuffer lhsIbo = effectiveIndexBuffer(lhs);
        const VkBuffer rhsIbo = effectiveIndexBuffer(rhs);
        if (lhsIbo != rhsIbo) {
            return std::less<VkBuffer>{}(lhsIbo, rhsIbo);
        }
        if (lhs.instanceBuf != rhs.instanceBuf) {
            return std::less<VkBuffer>{}(lhs.instanceBuf, rhs.instanceBuf);
        }
        if (lhs.instanceOffset != rhs.instanceOffset) {
            return lhs.instanceOffset < rhs.instanceOffset;
        }
        if (lhs.dynamicVbo != rhs.dynamicVbo) {
            return std::less<VkBuffer>{}(lhs.dynamicVbo, rhs.dynamicVbo);
        }
        if (lhs.dynamicVboOffset != rhs.dynamicVboOffset) {
            return lhs.dynamicVboOffset < rhs.dynamicVboOffset;
        }
        if (lhs.renderMode != rhs.renderMode) {
            return static_cast<std::uint32_t>(lhs.renderMode) <
                   static_cast<std::uint32_t>(rhs.renderMode);
        }
        if (lhs.featureFlags != rhs.featureFlags) {
            return lhs.featureFlags < rhs.featureFlags;
        }
        if (lhs.hasSkinning != rhs.hasSkinning) {
            return lhs.hasSkinning < rhs.hasSkinning;
        }
        if (lhs.jointOffset != rhs.jointOffset) {
            return lhs.jointOffset < rhs.jointOffset;
        }
        if (lhs.mesh != rhs.mesh) {
            return std::less<const vk::Mesh*>{}(lhs.mesh, rhs.mesh);
        }
        return lhsIndex < rhsIndex;
    }

    [[nodiscard]] static bool shadowStateLess(
            std::span<const Drawable::Item> items,
            bool alphaTested,
            ItemIndex lhsIndex,
            ItemIndex rhsIndex) noexcept {
        if (lhsIndex == rhsIndex) return false;
        const auto& lhs = items[lhsIndex];
        const auto& rhs = items[rhsIndex];
        if (alphaTested && lhs.material != rhs.material) {
            return lhs.material < rhs.material;
        }
        if (lhs.rigid32Vertex != rhs.rigid32Vertex) {
            return lhs.rigid32Vertex < rhs.rigid32Vertex;
        }
        if (lhs.affine64Instance != rhs.affine64Instance) {
            return lhs.affine64Instance < rhs.affine64Instance;
        }
        const VkBuffer lhsVbo = effectiveVertexBuffer(lhs);
        const VkBuffer rhsVbo = effectiveVertexBuffer(rhs);
        if (lhsVbo != rhsVbo) {
            return std::less<VkBuffer>{}(lhsVbo, rhsVbo);
        }
        const VkBuffer lhsIbo = effectiveIndexBuffer(lhs);
        const VkBuffer rhsIbo = effectiveIndexBuffer(rhs);
        if (lhsIbo != rhsIbo) {
            return std::less<VkBuffer>{}(lhsIbo, rhsIbo);
        }
        if (lhs.instanceBuf != rhs.instanceBuf) {
            return std::less<VkBuffer>{}(lhs.instanceBuf, rhs.instanceBuf);
        }
        if (lhs.instanceOffset != rhs.instanceOffset) {
            return lhs.instanceOffset < rhs.instanceOffset;
        }
        if (lhs.dynamicVbo != rhs.dynamicVbo) {
            return std::less<VkBuffer>{}(lhs.dynamicVbo, rhs.dynamicVbo);
        }
        if (lhs.dynamicVboOffset != rhs.dynamicVboOffset) {
            return lhs.dynamicVboOffset < rhs.dynamicVboOffset;
        }
        if (lhs.hasSkinning != rhs.hasSkinning) {
            return lhs.hasSkinning < rhs.hasSkinning;
        }
        if (lhs.mesh != rhs.mesh) {
            return std::less<const vk::Mesh*>{}(lhs.mesh, rhs.mesh);
        }
        return lhsIndex < rhsIndex;
    }

    struct OpaqueStateRun {
        std::uint64_t sortKey = 0;
        std::uint32_t start = 0;
        std::uint32_t count = 0;
        std::uint32_t quantizedDepthBand = std::numeric_limits<std::uint32_t>::max();
        MaterialHandle material = 0;
        std::uint32_t originalOrder = 0;
        bool majorOccluder = false;
    };

    [[nodiscard]] static bool sameOpaqueStateRun(
            const Drawable::Item& lhs,
            const Drawable::Item& rhs) noexcept {
        return lhs.domainArrayMaterial == rhs.domainArrayMaterial &&
               lhs.material == rhs.material &&
               lhs.isCompact == rhs.isCompact &&
               lhs.rigid32Vertex == rhs.rigid32Vertex &&
               lhs.affine64Instance == rhs.affine64Instance &&
               sameSuballocatedMeshBuffers(lhs, rhs) &&
               lhs.instanceBuf == rhs.instanceBuf &&
               lhs.instanceOffset == rhs.instanceOffset &&
               lhs.dynamicVbo == rhs.dynamicVbo &&
               lhs.dynamicVboOffset == rhs.dynamicVboOffset &&
               lhs.renderMode == rhs.renderMode &&
               lhs.featureFlags == rhs.featureFlags &&
               lhs.hasSkinning == rhs.hasSkinning &&
               lhs.jointOffset == rhs.jointOffset;
    }

    // Reorders contiguous state runs front-to-back across 4 coarse depth bands
    // (<6m, 6..18m, 18..45m, >45m) with major architectural occluder priority
    // (radius >= 2.5m), while keeping every item within a state run contiguous
    // and in ascending itemIndex order so MeshPass direct-index/instance coalescing
    // and multi-draw indirect cullingIndex packets remain 100% preserved with
    // zero heap allocations.
    void reorderOpaqueStateRunsFrontToBack(
            std::span<const Drawable::Item> items,
            const math::vec3& origin,
            std::vector<ItemIndex>& bucket) {
        m_runScratch.clear();
        std::uint32_t cursor = 0;
        const auto total = static_cast<std::uint32_t>(bucket.size());
        while (cursor < total) {
            const auto& first = items[bucket[cursor]];
            std::uint32_t end = cursor + 1u;
            while (end < total && sameOpaqueStateRun(first, items[bucket[end]])) {
                ++end;
            }
            float minNearestDist = std::numeric_limits<float>::infinity();
            float maxRadius = 0.0f;
            for (std::uint32_t i = cursor; i < end; ++i) {
                const auto& it = items[bucket[i]];
                if (it.worldBoundsValid && it.worldBounds.radius > 0.0f &&
                    std::isfinite(it.worldBounds.radius)) {
                    maxRadius = std::max(maxRadius, it.worldBounds.radius);
                    const math::vec3 delta = it.worldBounds.center - origin;
                    const float distSq = glm::dot(delta, delta);
                    if (std::isfinite(distSq)) {
                        const float nearest =
                            std::max(0.0f, std::sqrt(distSq) - it.worldBounds.radius);
                        minNearestDist = std::min(minNearestDist, nearest);
                    }
                }
            }
            std::uint32_t depthBand = std::numeric_limits<std::uint32_t>::max();
            if (std::isfinite(minNearestDist)) {
                depthBand = quantizeCoarseDepthBand(minNearestDist);
            }
            const auto origOrder = static_cast<std::uint32_t>(m_runScratch.size());
            const bool isMajor = (maxRadius >= 2.5f);
            const std::uint64_t clampedBand = std::min<std::uint64_t>(depthBand, 0x7FFFu);
            const std::uint64_t packedKey =
                ((isMajor ? 0ull : 1ull) << 59u) |
                (clampedBand << 44u) |
                ((static_cast<std::uint64_t>(first.material) & 0xFFFFull) << 28u) |
                (static_cast<std::uint64_t>(origOrder) & 0x0FFFFFFFull);
            m_runScratch.push_back(OpaqueStateRun{
                .sortKey = packedKey,
                .start = cursor,
                .count = end - cursor,
                .quantizedDepthBand = depthBand,
                .material = first.material,
                .originalOrder = origOrder,
                .majorOccluder = isMajor,
            });
            cursor = end;
        }
        if (m_runScratch.size() <= 1u) return;

        std::sort(m_runScratch.begin(), m_runScratch.end(),
                  [](const OpaqueStateRun& a, const OpaqueStateRun& b) noexcept {
                      if (a.sortKey != b.sortKey) {
                          return a.sortKey < b.sortKey;
                      }
                      if (a.majorOccluder != b.majorOccluder) {
                          return a.majorOccluder > b.majorOccluder;
                      }
                      if (a.quantizedDepthBand != b.quantizedDepthBand) {
                          return a.quantizedDepthBand < b.quantizedDepthBand;
                      }
                      if (a.material != b.material) {
                          return a.material < b.material;
                      }
                      return a.originalOrder < b.originalOrder;
                  });

        m_itemReorderScratch.clear();
        for (const auto& run : m_runScratch) {
            for (std::uint32_t k = 0; k < run.count; ++k) {
                m_itemReorderScratch.push_back(bucket[run.start + k]);
            }
        }
        std::copy(m_itemReorderScratch.begin(), m_itemReorderScratch.end(), bucket.begin());
    }

    template <std::size_t N>
    static bool allBucketsEmpty(
            const std::array<std::vector<ItemIndex>, N>& buckets) noexcept {
        for (const auto& bucket : buckets) {
            if (!bucket.empty()) return false;
        }
        return true;
    }

    static constexpr bool clusterReadingMode(pbr::RenderMode mode) noexcept {
        return mode != pbr::RenderMode::Unlit &&
               mode != pbr::RenderMode::DiffuseOnly &&
               mode != pbr::RenderMode::ImplicitGBufferInjection;
    }

    void clear() noexcept {
        m_indexedItems = nullptr;
        m_indexedItemCount = 0;
        for (auto& bucket : m_opaqueEarly) bucket.clear();
        for (auto& bucket : m_opaqueLate) bucket.clear();
        for (auto& bucket : m_shadow) bucket.clear();
        m_opaqueEarlyBounds.fill(pbr::BucketBoundsSummary{});
        m_opaqueLateBounds.fill(pbr::BucketBoundsSummary{});
        m_shadowBounds.fill(pbr::BucketBoundsSummary{});
        m_translucentBounds = pbr::BucketBoundsSummary{};
        m_genericCulling.clear();
        m_translucent.clear();
        m_hasRefractionConsumers = false;
        m_hasPlanarReflectionConsumers = false;
        m_hasSurfaceOnlyPlanarConsumers = false;
        m_opaqueMayReadClusters = false;
        m_translucentMayReadClusters = false;
        m_runScratch.clear();
        m_itemReorderScratch.clear();
        m_cullingAdmission = {};
    }

    const std::uint32_t m_drawItemCapacity;
    const std::uint32_t m_genericIndexCapacity;
    const bool m_analyticGuideMaterialsPossible;
    const bool m_texturedUnlitMaterialsPossible;
    const bool m_digitalPanelsPossible;
    const bool m_terrainLayersPossible;
    const bool m_compactInstancePipelines;
    const bool m_opaqueAlphaMaskPipelines;
    const std::optional<std::uint32_t> m_opaqueAlphaMaskRecipeLanes;
    // Engine publishes additive admission only after the matching native slots
    // and metadata are staged. CPU users must be quiescent at that boundary.
    friend class Engine;
    void publishOpaqueSolidRecipeLanes(std::uint32_t lanes) noexcept {
        m_opaqueSolidRecipeLanes = lanes;
    }
    std::optional<std::uint32_t> m_opaqueSolidRecipeLanes;
    const Drawable::Item* m_indexedItems = nullptr; // borrowed until frame playback completes
    std::size_t m_indexedItemCount = 0;
    std::array<std::vector<ItemIndex>, kOpaqueBucketCount> m_opaqueEarly;
    std::array<std::vector<ItemIndex>, kOpaqueBucketCount> m_opaqueLate;
    std::array<std::vector<ItemIndex>, kShadowBucketCount> m_shadow;
    std::array<pbr::BucketBoundsSummary, kOpaqueBucketCount> m_opaqueEarlyBounds{};
    std::array<pbr::BucketBoundsSummary, kOpaqueBucketCount> m_opaqueLateBounds{};
    std::array<pbr::BucketBoundsSummary, kShadowBucketCount> m_shadowBounds{};
    pbr::BucketBoundsSummary m_translucentBounds{};
    std::vector<ItemIndex> m_genericCulling;
    std::vector<ItemIndex> m_translucent;
    bool m_hasRefractionConsumers = false;
    bool m_hasPlanarReflectionConsumers = false;
    bool m_hasSurfaceOnlyPlanarConsumers = false;
    bool m_opaqueMayReadClusters = false;
    bool m_translucentMayReadClusters = false;
    std::vector<OpaqueStateRun> m_runScratch;
    std::vector<ItemIndex> m_itemReorderScratch;
    CullingAdmission m_cullingAdmission{};
};

using OpaqueBucket = FrameDrawIndex::OpaqueBucket;
using ShadowBucket = FrameDrawIndex::ShadowBucket;

} // namespace mgfx

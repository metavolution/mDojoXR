#include <cstdint>
#include <iostream>
#include <limits>
#include <vector>

#include "mgfx/math/Bounds.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/SceneOptimizationPolicy.h"
#include "mgfx/scene/SceneReplayData.h"

namespace {

int g_checks = 0;
int g_failures = 0;
const char* g_context = "init";

void require(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cerr << "[FAIL] " << g_context << ": " << message << '\n';
    }
}

// ── 1. Policy Invariants ────────────────────────────────────────────────────

void testPolicyInvariants() {
    g_context = "SceneOptimizationPolicy invariants";

    // spatialDirectDefault()
    constexpr auto spatial = mgfx::scene::SceneOptimizationPolicy::spatialDirectDefault();
    require(spatial.preferStaticChunkReplay == true, "spatialDirectDefault preferStaticChunkReplay must be true");
    require(spatial.preferCompactRigidVertices == true, "spatialDirectDefault preferCompactRigidVertices must be true");
    require(spatial.preferDomainArrayCoalescing == true, "spatialDirectDefault preferDomainArrayCoalescing must be true");
    require(spatial.staticBatchRadiusScale == 3.0f, "spatialDirectDefault staticBatchRadiusScale must be 3.0f");
    require(spatial.minChunkReplayRadius == 3.5f, "spatialDirectDefault minChunkReplayRadius must be 3.5f");
    require(spatial.maxCoalescedBatchRadius == 5.5f, "spatialDirectDefault maxCoalescedBatchRadius must be 5.5f");

    // compactDirectDefault()
    constexpr auto compact = mgfx::scene::SceneOptimizationPolicy::compactDirectDefault();
    require(compact.preferStaticChunkReplay == false, "compactDirectDefault preferStaticChunkReplay must be false");
    require(compact.preferCompactRigidVertices == true, "compactDirectDefault preferCompactRigidVertices must be true");
    require(compact.preferDomainArrayCoalescing == true, "compactDirectDefault preferDomainArrayCoalescing must be true");
    require(compact.staticBatchRadiusScale == 16.0f, "compactDirectDefault staticBatchRadiusScale must be 16.0f");
    require(compact.minChunkReplayRadius == 0.0f, "compactDirectDefault minChunkReplayRadius must be 0.0f");
    require(compact.maxCoalescedBatchRadius == 0.0f, "compactDirectDefault maxCoalescedBatchRadius must be 0.0f");

    // applyTo helper
    struct MockScene {
        bool preferStaticChunkReplay = false;
        bool preferCompactRigidVertices = false;
        bool preferDomainArrayCoalescing = false;
        float staticBatchRadiusScale = 0.0f;
        float minChunkReplayRadius = -1.0f;
        float maxCoalescedBatchRadius = -1.0f;
    } mock;

    mgfx::scene::SceneOptimizationPolicy::applyTo(mock, spatial);
    require(mock.preferStaticChunkReplay == true, "applyTo spatial preferStaticChunkReplay");
    require(mock.preferCompactRigidVertices == true, "applyTo spatial preferCompactRigidVertices");
    require(mock.preferDomainArrayCoalescing == true, "applyTo spatial preferDomainArrayCoalescing");
    require(mock.staticBatchRadiusScale == 3.0f, "applyTo spatial staticBatchRadiusScale");
    require(mock.minChunkReplayRadius == 3.5f, "applyTo spatial minChunkReplayRadius");
    require(mock.maxCoalescedBatchRadius == 5.5f, "applyTo spatial maxCoalescedBatchRadius");

    mgfx::scene::SceneOptimizationPolicy::applyTo(mock, compact);
    require(mock.preferStaticChunkReplay == false, "applyTo compact preferStaticChunkReplay");
    require(mock.preferCompactRigidVertices == true, "applyTo compact preferCompactRigidVertices");
    require(mock.preferDomainArrayCoalescing == true, "applyTo compact preferDomainArrayCoalescing");
    require(mock.staticBatchRadiusScale == 16.0f, "applyTo compact staticBatchRadiusScale");
    require(mock.minChunkReplayRadius == 0.0f, "applyTo compact minChunkReplayRadius");
    require(mock.maxCoalescedBatchRadius == 0.0f, "applyTo compact maxCoalescedBatchRadius");
}

// ── 2. Prune Small Static Chunk Batches ──────────────────────────────────────

void testPruneSmallStaticChunkBatches() {
    g_context = "pruneSmallStaticChunkBatches";

    using Batch = mgfx::scene::StaticReplayBatch;
    std::vector<Batch> batches;

    // Batch 0: Coarse batch with no chunk bounds (should stay empty and not be pruned)
    Batch b0;
    b0.meshIndex = 0;
    b0.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 1.0f};
    batches.push_back(b0);

    // Batch 1: Large chunked batch (radius 4.0 >= 3.5, should keep chunks)
    Batch b1;
    b1.meshIndex = 1;
    b1.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 4.0f};
    b1.chunkBounds.resize(4, mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 1.0f});
    batches.push_back(b1);

    // Batch 2: Tiny chunked batch (radius 2.0 < 3.5, should drop chunks)
    Batch b2;
    b2.meshIndex = 2;
    b2.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 2.0f};
    b2.chunkBounds.resize(3, mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 0.5f});
    batches.push_back(b2);

    // Batch 3: Invalid radius chunked batch (inf, should drop chunks)
    Batch b3;
    b3.meshIndex = 3;
    b3.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), std::numeric_limits<float>::infinity()};
    b3.chunkBounds.resize(2, mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 0.5f});
    batches.push_back(b3);

    const std::size_t pruned = mgfx::scene::pruneSmallStaticChunkBatches(batches, 3.5f);
    require(pruned == 2u, "pruned count must be exactly 2");
    require(batches[0].chunkBounds.empty(), "b0 chunkBounds must remain empty");
    require(batches[1].chunkBounds.size() == 4u, "b1 chunkBounds must remain preserved");
    require(batches[2].chunkBounds.empty(), "b2 tiny chunkBounds must be cleared");
    require(batches[3].chunkBounds.empty(), "b3 non-finite chunkBounds must be cleared");

    // Invalid minChunkBatchRadius should return 0 and make no changes
    const std::size_t noop1 = mgfx::scene::pruneSmallStaticChunkBatches(batches, 0.0f);
    require(noop1 == 0u, "prune with radius 0.0f must return 0");
    const std::size_t noop2 = mgfx::scene::pruneSmallStaticChunkBatches(batches, -1.0f);
    require(noop2 == 0u, "prune with negative radius must return 0");
    const std::size_t noop3 = mgfx::scene::pruneSmallStaticChunkBatches(batches, std::numeric_limits<float>::quiet_NaN());
    require(noop3 == 0u, "prune with NaN radius must return 0");
}

// ── 3. Coalesce Contiguous Static Batches ───────────────────────────────────

void testCoalesceContiguousStaticBatches() {
    g_context = "coalesceContiguousStaticBatches";

    using Batch = mgfx::scene::StaticReplayBatch;

    // Test A: Wind batches with coalesceWindBatches = false vs true
    {
        std::vector<Batch> windBatches;
        Batch wb0;
        wb0.meshIndex = 1;
        wb0.materialIndex = 2;
        wb0.firstInstance = 0;
        wb0.instanceCount = 4;
        wb0.windSway = true;
        wb0.affine64 = true;
        wb0.domainArrayMaterialIndex = 5;
        wb0.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f, 0.0f, 0.0f), 1.0f};
        windBatches.push_back(wb0);

        Batch wb1;
        wb1.meshIndex = 1;
        wb1.materialIndex = 2;
        wb1.firstInstance = 4;
        wb1.instanceCount = 4;
        wb1.windSway = true;
        wb1.affine64 = true;
        wb1.domainArrayMaterialIndex = 5;
        wb1.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(1.0f, 0.0f, 0.0f), 1.0f};
        windBatches.push_back(wb1);

        // When coalesceWindBatches == false, wind batches must NOT coalesce
        auto copyBatches = windBatches;
        std::size_t merged = mgfx::scene::coalesceContiguousStaticBatches(
            copyBatches, 5.5f, /*coalesceWindBatches=*/false);
        require(merged == 0u, "wind batches must not coalesce when coalesceWindBatches is false");
        require(copyBatches.size() == 2u, "wind batches size must remain 2");

        // When coalesceWindBatches == true, wind batches MUST coalesce
        merged = mgfx::scene::coalesceContiguousStaticBatches(
            windBatches, 5.5f, /*coalesceWindBatches=*/true);
        require(merged == 1u, "wind batches must coalesce when coalesceWindBatches is true");
        require(windBatches.size() == 1u, "coalesced wind batches size must become 1");
        require(windBatches[0].firstInstance == 0u, "merged firstInstance must be 0");
        require(windBatches[0].instanceCount == 8u, "merged instanceCount must be 8");
        require(windBatches[0].windSway == true, "merged windSway must be true");
        require(windBatches[0].affine64 == true, "merged affine64 must be true");
        require(windBatches[0].domainArrayMaterialIndex == 5u, "merged domainArrayMaterialIndex must be 5");
        require(windBatches[0].bounds.radius >= 1.0f, "merged bounding sphere radius must be conservative");
    }

    // Test B: Never merge across affine64 mismatch
    {
        std::vector<Batch> batches;
        Batch b0;
        b0.meshIndex = 1;
        b0.materialIndex = 2;
        b0.firstInstance = 0;
        b0.instanceCount = 4;
        b0.affine64 = true;
        b0.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 1.0f};
        batches.push_back(b0);

        Batch b1;
        b1.meshIndex = 1;
        b1.materialIndex = 2;
        b1.firstInstance = 4;
        b1.instanceCount = 4;
        b1.affine64 = false;
        b1.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(1.0f, 0.0f, 0.0f), 1.0f};
        batches.push_back(b1);

        const std::size_t merged = mgfx::scene::coalesceContiguousStaticBatches(
            batches, 5.5f, /*coalesceWindBatches=*/true);
        require(merged == 0u, "batches with mismatched affine64 must not coalesce");
        require(batches.size() == 2u, "batches size must remain 2 on affine64 mismatch");
    }

    // Test C: Never merge across domainArrayMaterialIndex mismatch
    {
        std::vector<Batch> batches;
        Batch b0;
        b0.meshIndex = 1;
        b0.materialIndex = 2;
        b0.firstInstance = 0;
        b0.instanceCount = 4;
        b0.affine64 = true;
        b0.domainArrayMaterialIndex = 1u;
        b0.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f), 1.0f};
        batches.push_back(b0);

        Batch b1;
        b1.meshIndex = 1;
        b1.materialIndex = 2;
        b1.firstInstance = 4;
        b1.instanceCount = 4;
        b1.affine64 = true;
        b1.domainArrayMaterialIndex = 2u;
        b1.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(1.0f, 0.0f, 0.0f), 1.0f};
        batches.push_back(b1);

        const std::size_t merged = mgfx::scene::coalesceContiguousStaticBatches(
            batches, 5.5f, /*coalesceWindBatches=*/true);
        require(merged == 0u, "batches with mismatched domainArrayMaterialIndex must not coalesce");
        require(batches.size() == 2u, "batches size must remain 2 on domainArrayMaterialIndex mismatch");
    }

    // Test D: Never merge when merged radius exceeds maxMergedRadius
    {
        std::vector<Batch> batches;
        Batch b0;
        b0.meshIndex = 1;
        b0.materialIndex = 2;
        b0.firstInstance = 0;
        b0.instanceCount = 4;
        b0.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(0.0f, 0.0f, 0.0f), 2.0f};
        batches.push_back(b0);

        Batch b1;
        b1.meshIndex = 1;
        b1.materialIndex = 2;
        b1.firstInstance = 4;
        b1.instanceCount = 4;
        // Placed 20 meters away: merged sphere radius will be > 10.0m > 5.5m limit
        b1.bounds = mgfx::math::BoundingSphere{mgfx::math::vec3(20.0f, 0.0f, 0.0f), 2.0f};
        batches.push_back(b1);

        const std::size_t merged = mgfx::scene::coalesceContiguousStaticBatches(
            batches, 5.5f, /*coalesceWindBatches=*/false);
        require(merged == 0u, "batches exceeding maxMergedRadius must not coalesce");
        require(batches.size() == 2u, "batches size must remain 2 when exceeding maxMergedRadius");
    }
}

// ── 4. SceneHandle::hasDomainArrayStaticBatches ─────────────────────────────

void testHasDomainArrayStaticBatches() {
    g_context = "SceneHandle::hasDomainArrayStaticBatches";

    using Batch = mgfx::scene::StaticReplayBatch;

    // Case A: Empty SceneHandle
    {
        mgfx::scene::SceneHandle handle;
        require(!handle.hasDomainArrayStaticBatches(), "empty SceneHandle must return false");
    }

    // Case B: Standard unlit batches only (affine64 = false, kNoDomainArrayMaterial)
    {
        mgfx::scene::SceneHandle handle;
        Batch b0;
        b0.meshIndex = 0;
        b0.materialIndex = 0;
        b0.affine64 = false;
        b0.domainArrayMaterialIndex = Batch::kNoDomainArrayMaterial;
        handle.staticOpaqueBatches.push_back(b0);

        Batch b1;
        b1.meshIndex = 1;
        b1.materialIndex = 1;
        b1.affine64 = false;
        b1.domainArrayMaterialIndex = Batch::kNoDomainArrayMaterial;
        handle.staticOpaqueBatches.push_back(b1);

        require(!handle.hasDomainArrayStaticBatches(), "standard batches must return false");
    }

    // Case C: Batch has domainArrayMaterialIndex set but affine64 is false
    {
        mgfx::scene::SceneHandle handle;
        Batch b0;
        b0.meshIndex = 0;
        b0.materialIndex = 0;
        b0.affine64 = false;
        b0.domainArrayMaterialIndex = 3u;
        handle.staticOpaqueBatches.push_back(b0);

        require(!handle.hasDomainArrayStaticBatches(), "non-affine64 batch with domain index must return false");
    }

    // Case D: Batch has affine64 = true but domainArrayMaterialIndex is kNoDomainArrayMaterial
    {
        mgfx::scene::SceneHandle handle;
        Batch b0;
        b0.meshIndex = 0;
        b0.materialIndex = 0;
        b0.affine64 = true;
        b0.domainArrayMaterialIndex = Batch::kNoDomainArrayMaterial;
        handle.staticOpaqueBatches.push_back(b0);

        require(!handle.hasDomainArrayStaticBatches(), "affine64 batch without domain index must return false");
    }

    // Case E: Mixed batches with at least one affine64 + domain array batch
    {
        mgfx::scene::SceneHandle handle;
        // Standard unlit batch
        Batch b0;
        b0.meshIndex = 0;
        b0.materialIndex = 0;
        b0.affine64 = false;
        b0.domainArrayMaterialIndex = Batch::kNoDomainArrayMaterial;
        handle.staticOpaqueBatches.push_back(b0);

        // Domain array batch
        Batch b1;
        b1.meshIndex = 1;
        b1.materialIndex = 1;
        b1.affine64 = true;
        b1.domainArrayMaterialIndex = 2u;
        handle.staticOpaqueBatches.push_back(b1);

        require(handle.hasDomainArrayStaticBatches(), "mixed batches with affine64 domain batch must return true");
    }
}

} // namespace

// Weak fallback stub in case MaterialLibrary is not linked in lightweight contract runner:
namespace mgfx {
__attribute__((weak)) void MaterialLibrary::releaseMaterial(MaterialHandle) noexcept {}
}

int main() {
    testPolicyInvariants();
    testPruneSmallStaticChunkBatches();
    testCoalesceContiguousStaticBatches();
    testHasDomainArrayStaticBatches();

    std::cout << "scene_optimization_policy_contract: " << g_checks << " checks passed ("
              << g_failures << " failures)\n";
    return (g_failures == 0) ? 0 : 1;
}

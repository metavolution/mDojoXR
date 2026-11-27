#ifndef MGFX_CLUSTER_LIGHT_CONTRACT_GLSL
#define MGFX_CLUSTER_LIGHT_CONTRACT_GLSL

// Cluster.count is the exact number of intersecting occupied slots. Counts up
// to this capacity index the compact list; larger counts require a full slot
// span walk. UINT_MAX instead signals an unexpected list allocation failure.
// Neither fallback may index the list. The slot span is bounded separately.
const uint kClusterLightListCapacity = 128u;
const uint kClusterLightListAllocationFailure = 0xffffffffu;

bool clusterRequiresDirectLightSpan(uint count) {
    return count > kClusterLightListCapacity;
}
#endif

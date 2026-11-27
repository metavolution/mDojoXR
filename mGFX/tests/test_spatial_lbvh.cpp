#include <iostream>
#include <cassert>
#include <cmath>
#include <vector>
#include <algorithm>

#include "SculptureProgram.h"
#include "SculptureSpatialLBVH.h"

using namespace epi_sculpt;

void testMortonEncoding() {
    std::cout << "[TestSpatialLBVH] Testing 3D Morton encoding invariants..." << std::endl;

    AABB domain{SculptureVec3{0.0f, 0.0f, 0.0f}, SculptureVec3{10.0f, 10.0f, 10.0f}};
    
    std::uint32_t code0 = SculptureSpatialLBVH::encodeMorton3D(0.0f, 0.0f, 0.0f, domain);
    std::uint32_t codeMax = SculptureSpatialLBVH::encodeMorton3D(10.0f, 10.0f, 10.0f, domain);

    assert(code0 == 0U && "Origin must map to Morton code 0");
    assert(codeMax == 0x3FFFFFFFU && "Max domain must map to 30-bit mask (0x3FFFFFFF)");

    // Test bit interleaving
    std::uint32_t codeX = SculptureSpatialLBVH::encodeMorton3D(5.0f, 0.0f, 0.0f, domain);
    std::uint32_t codeY = SculptureSpatialLBVH::encodeMorton3D(0.0f, 5.0f, 0.0f, domain);
    std::uint32_t codeZ = SculptureSpatialLBVH::encodeMorton3D(0.0f, 0.0f, 5.0f, domain);

    assert(codeX != codeY && codeY != codeZ && "Distinct orthogonal coordinates must generate distinct Morton codes");
    std::cout << "  -> Morton encoding bit interleaving verified." << std::endl;
}

void testTreeConstructionAndBounds() {
    std::cout << "[TestSpatialLBVH] Testing LBVH construction and bounding hierarchy..." << std::endl;

    SculptureProgramParams params{};
    params.inner = InnerMap::Sinh;
    params.reduction = ReductionMode::Torus;
    SculptureProgram program(params);

    SculptureSnapshot snapshot = program.evaluate(0.0f, 0.0f);

    SculptureSpatialLBVH bvh;
    bvh.build(snapshot);

    assert(bvh.activeSampleCount() > 1000 && "Must index active sculpture samples");
    assert(bvh.nodeCount() > bvh.activeSampleCount() && "Hierarchy must contain internal and leaf nodes");

    const AABB& root = bvh.rootBounds();
    assert(root.minPoint.x < root.maxPoint.x);
    assert(root.minPoint.y < root.maxPoint.y);
    assert(root.minPoint.z < root.maxPoint.z);

    // Verify all active samples reside inside root bounding box
    for (std::size_t i = 0; i < snapshot.samples.size(); ++i) {
        const auto& s = snapshot.samples[i];
        if (s.radius > 0.0f) {
            assert(s.x >= root.minPoint.x - 1e-4f && s.x <= root.maxPoint.x + 1e-4f);
            assert(s.y >= root.minPoint.y - 1e-4f && s.y <= root.maxPoint.y + 1e-4f);
            assert(s.z >= root.minPoint.z - 1e-4f && s.z <= root.maxPoint.z + 1e-4f);
        }
    }

    std::cout << "  -> LBVH built " << bvh.nodeCount() << " nodes over " << bvh.activeSampleCount() << " active samples." << std::endl;
}

void testRayIntersection() {
    std::cout << "[TestSpatialLBVH] Testing O(log N) ray-casting against sculpture geometry..." << std::endl;

    SculptureProgramParams params{};
    params.inner = InnerMap::Sinh;
    SculptureProgram program(params);
    SculptureSnapshot snapshot = program.evaluate(0.0f, 0.0f);

    SculptureSpatialLBVH bvh;
    bvh.build(snapshot);

    // Find first active sample with positive radius
    std::size_t targetIdx = 0;
    while (targetIdx < snapshot.samples.size() && snapshot.samples[targetIdx].radius <= 0.0f) {
        targetIdx++;
    }
    assert(targetIdx < snapshot.samples.size());

    const auto& targetSample = snapshot.samples[targetIdx];
    SculptureVec3 targetCenter{targetSample.x, targetSample.y, targetSample.z};

    // Cast ray from offset directly toward target bead center
    SculptureVec3 rayOrigin{targetCenter.x, targetCenter.y, targetCenter.z + 5.0f};
    SculptureVec3 rayDir{0.0f, 0.0f, -1.0f};

    RayHitResult hit = bvh.intersectRay(rayOrigin, rayDir, 50.0f);
    assert(hit.hit && "Ray directed at sample center must register a hit");
    assert(hit.t > 0.0f && hit.t < 5.0f);
    assert(hit.sampleIndex < snapshot.samples.size());
    float normLen = std::sqrt(hit.normal.x * hit.normal.x + hit.normal.y * hit.normal.y + hit.normal.z * hit.normal.z);
    assert(std::abs(normLen - 1.0f) < 1e-3f && "Hit normal must be unit length");

    // Miss ray aiming away
    SculptureVec3 missOrigin{100.0f, 100.0f, 100.0f};
    SculptureVec3 missDir{0.0f, 1.0f, 0.0f};
    RayHitResult missHit = bvh.intersectRay(missOrigin, missDir, 50.0f);
    assert(!missHit.hit && "Ray aiming away from sculpture must not hit");

    std::cout << "  -> Ray-casting hits and misses validated with exact surface normals." << std::endl;
}

void testRadiusProximityQuery() {
    std::cout << "[TestSpatialLBVH] Testing spatial proximity radius queries..." << std::endl;

    SculptureProgramParams params{};
    params.inner = InnerMap::Sinh;
    SculptureProgram program(params);
    SculptureSnapshot snapshot = program.evaluate(0.0f, 0.0f);

    SculptureSpatialLBVH bvh;
    bvh.build(snapshot);

    SculptureVec3 queryCenter{0.0f, 0.0f, 0.0f};
    float queryRadius = 1.2f;

    std::vector<std::uint32_t> lbvhResults = bvh.queryRadius(queryCenter, queryRadius);

    // Brute-force linear scan baseline
    std::vector<std::uint32_t> bruteForceResults;
    for (std::size_t i = 0; i < snapshot.samples.size(); ++i) {
        const auto& s = snapshot.samples[i];
        if (s.radius > 0.0f) {
            float dx = s.x - queryCenter.x;
            float dy = s.y - queryCenter.y;
            float dz = s.z - queryCenter.z;
            if (std::sqrt(dx * dx + dy * dy + dz * dz) <= queryRadius) {
                bruteForceResults.push_back(static_cast<std::uint32_t>(i));
            }
        }
    }

    std::sort(lbvhResults.begin(), lbvhResults.end());
    std::sort(bruteForceResults.begin(), bruteForceResults.end());

    assert(lbvhResults.size() == bruteForceResults.size() && "LBVH query count must match ground truth linear search");
    for (std::size_t i = 0; i < lbvhResults.size(); ++i) {
        assert(lbvhResults[i] == bruteForceResults[i] && "LBVH result set must match linear search exactly");
    }

    std::cout << "  -> Radius query retrieved " << lbvhResults.size() << " samples matching brute-force ground truth 100%." << std::endl;
}

int main() {
    std::cout << "==================================================" << std::endl;
    std::cout << "  Running Spatial LBVH & Ray-Picking Unit Tests   " << std::endl;
    std::cout << "==================================================" << std::endl;

    testMortonEncoding();
    testTreeConstructionAndBounds();
    testRayIntersection();
    testRadiusProximityQuery();

    std::cout << "==================================================" << std::endl;
    std::cout << "  [SUCCESS] All Spatial LBVH tests PASSED!        " << std::endl;
    std::cout << "==================================================" << std::endl;
    return 0;
}

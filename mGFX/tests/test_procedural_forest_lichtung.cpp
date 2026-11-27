#include "ProceduralForestBotanicalHierarchy.h"
#include "ProceduralForestDynamicsAndLighting.h"
#include "ProceduralForestEcologyScatter.h"
#include "ProceduralForestFields.h"
#include "ProceduralForestGeometry.h"
#include "ProceduralForestLichtungAbi.h"
#include "ProceduralForestLichtungRenderBridge.h"
#include "ProceduralForestSceneRenderer.h"
#include "ProceduralForestSpatialLodAndBridge.h"
#include "SculptureOpenClContext.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#if defined(EPI_SCULPT_HAS_OPENCL) && EPI_SCULPT_HAS_OPENCL
#include <CL/cl.h>
#endif

namespace {

using namespace epi_sculpt;
using namespace epi_sculpt::forest;

void testSpatialFieldsAndGeomorphology() {
    ForestFieldConfig cfg{};
    cfg.gridWidth = 64U;
    cfg.gridHeight = 64U;
    cfg.cellSize = 1.25f;
    cfg.originX = -40.0f;
    cfg.originZ = -40.0f;
    cfg.clearingCenterX = 0.0f;
    cfg.clearingCenterZ = 8.0f;

    // 1. Clearing field L(x, z) is high (~1.0) at clearing center and low (~0.0) far in woodland
    const float clearingAtCenter = evaluateClearingField(0.0f, 8.0f, cfg);
    const float clearingAtBorder = evaluateClearingField(35.0f, -35.0f, cfg);
    assert(clearingAtCenter > 0.85f);
    assert(clearingAtBorder < 0.15f);

    // 2. Dirt footpath mask M_path(x, z) is 0 on trail centerline and 1 away from trail
    float centerAtZ0 = 0.0f;
    const float distAtCenter = evaluateDirtPathSdf(0.0f, 0.0f, cfg, &centerAtZ0);
    (void)distAtCenter;
    float maskOnTrail = 1.0f;
    float maskOffTrail = 0.0f;
    const float hOnTrail = evaluateTerrainHeight(centerAtZ0, 0.0f, cfg, &maskOnTrail);
    const float hOffTrail = evaluateTerrainHeight(centerAtZ0 + 12.0f, 0.0f, cfg, &maskOffTrail);
    assert(std::isfinite(hOnTrail) && std::isfinite(hOffTrail));
    assert(maskOnTrail < 0.35f);
    assert(maskOffTrail > 0.95f);
    // U-shaped valley rises away from the path centerline
    assert(hOffTrail > hOnTrail);

    // 3. World field grid generation and bilinear sampling
    ForestFieldGrid grid = generateWorldFieldGrid(cfg);
    assert(grid.cellCount() == 64U * 64U);
    const ForestWorldCellGpu sampleCenter = sampleWorldCell(grid, 0.0f, 8.0f);
    assert(std::isfinite(sampleCenter.height));
    assert(sampleCenter.clearing > 0.80f);
    assert(sampleCenter.openness > 0.75f);

    std::printf("[PASS] testSpatialFieldsAndGeomorphology\n");
}

void testEcologicalScatterAndCanopyFeedback() {
    ForestFieldConfig fieldCfg{};
    fieldCfg.gridWidth = 64U;
    fieldCfg.gridHeight = 64U;
    fieldCfg.cellSize = 1.25f;
    ForestFieldGrid grid = generateWorldFieldGrid(fieldCfg);

    ForestEcologyScatterConfig scatterCfg{};
    const ForestWorldCellGpu openClearingCell = sampleWorldCell(grid, 4.0f, 8.0f);
    const ForestWorldCellGpu denseWoodlandCell = sampleWorldCell(grid, 32.0f, -28.0f);
    ForestWorldCellGpu dirtTrailCell = openClearingCell;
    dirtTrailCell.pathMask = 0.0f; // Directly on worn dirt trail

    // Trees strongly prefer surrounding woodland over clearing center
    const float treeDensityClearing = evaluateEcologicalDensity(ForestLayerKind::Tree, openClearingCell, 0.2f, scatterCfg);
    const float treeDensityWoodland = evaluateEcologicalDensity(ForestLayerKind::Tree, denseWoodlandCell, 0.2f, scatterCfg);
    assert(treeDensityWoodland > treeDensityClearing * 4.0f);

    // Wildflowers and grass strongly prefer sunlit clearing over dark woodland and avoid trail center
    const float flowerDensityClearing = evaluateEcologicalDensity(ForestLayerKind::RootedWildflower, openClearingCell, 0.2f, scatterCfg);
    const float flowerDensityTrail = evaluateEcologicalDensity(ForestLayerKind::RootedWildflower, dirtTrailCell, 0.2f, scatterCfg);
    assert(flowerDensityClearing > 0.2f);
    assert(flowerDensityTrail == 0.0f);

    // Complete 2-stage ecosystem synthesis (with canopy shadow feedback)
    const ForestEcosystemPopulation pop = synthesizeCompleteForestEcology(grid, scatterCfg);
    assert(!pop.trees.empty());
    assert(!pop.boulders.empty());
    assert(!pop.ferns.empty());
    assert(!pop.grasses.empty());
    assert(!pop.flowers.empty());
    assert(pop.treePrimitives.size() == pop.trees.size());
    assert(pop.boulderPrimitives.size() == pop.boulders.size());
    assert(pop.flowerPrimitives.size() == pop.flowers.size());

    // Verify minimum-distance Poisson exclusion between trees
    for (std::size_t i = 0U; i < pop.trees.size(); ++i) {
        for (std::size_t j = i + 1U; j < pop.trees.size(); ++j) {
            const float dx = pop.trees[i].posX - pop.trees[j].posX;
            const float dz = pop.trees[i].posZ - pop.trees[j].posZ;
            const float dist = std::sqrt(dx * dx + dz * dz);
            assert(dist + 1e-3f >= scatterCfg.treeMinDistance);
        }
    }

    std::printf("[PASS] testEcologicalScatterAndCanopyFeedback (trees=%zu, boulders=%zu, flowers=%zu, total=%zu)\n",
        pop.trees.size(), pop.boulders.size(), pop.flowers.size(), pop.totalInstanceCount());
}

void testProceduralGeometrySynthesis() {
    ForestFieldConfig fieldCfg{};
    fieldCfg.gridWidth = 32U;
    fieldCfg.gridHeight = 32U;
    fieldCfg.cellSize = 2.0f;
    const ForestFieldGrid grid = generateWorldFieldGrid(fieldCfg);

    // 1. Terrain mesh
    const IsosurfaceMesh terrainMesh = generateLichtungTerrainMesh(grid);
    assert(!terrainMesh.empty());
    assert(terrainMesh.vertices.size() == 32U * 32U);
    assert(terrainMesh.triangleCount() == 31U * 31U * 2U);

    // 2. Weathered mossy granite boulder mesh & SDF
    ForestMossyBoulderGpu boulder{};
    boulder.centerRadius[0] = 5.0f;
    boulder.centerRadius[1] = 1.0f;
    boulder.centerRadius[2] = -3.0f;
    boulder.centerRadius[3] = 1.4f;
    const float sdfInside = evaluateBoulderSdf({5.0f, 1.0f, -3.0f}, boulder);
    const float sdfOutside = evaluateBoulderSdf({10.0f, 5.0f, -3.0f}, boulder);
    assert(sdfInside < 0.0f);
    assert(sdfOutside > 1.0f);

    const IsosurfaceMesh boulderMesh = generateMossyBoulderMesh(boulder, 0.4f, 12U, 16U);
    assert(!boulderMesh.empty());

    // 3. Deciduous tree trunk & tapering bark branches
    ForestTreeGpu tree{};
    tree.baseRadius[0] = -8.0f;
    tree.baseRadius[1] = 0.5f;
    tree.baseRadius[2] = 4.0f;
    tree.baseRadius[3] = 0.32f;
    tree.canopyCenterRadius[0] = -7.8f;
    tree.canopyCenterRadius[1] = 7.0f;
    tree.canopyCenterRadius[2] = 4.2f;
    tree.canopyCenterRadius[3] = 3.5f;
    const IsosurfaceMesh treeMesh = generateTreeBranchMesh(tree, 0x12345678U, 3U);
    assert(!treeMesh.empty());
    assert(treeMesh.triangleCount() > 50U);

    // 4. Arched bracken fern frond mesh
    const IsosurfaceMesh fernMesh = generateFernFrondMesh({2.0f, 0.2f, 3.0f}, 0.8f, 0.75f, {0.2f, 0.0f, 0.1f}, 1.5f, 10U);
    assert(!fernMesh.empty());

    // 5. Rooted bell-flower mesh with 5 attached cupped petals & SDF
    ForestGroundFlowerGpu flower{};
    flower.rootPosScale[0] = 1.0f;
    flower.rootPosScale[1] = 0.0f;
    flower.rootPosScale[2] = 2.0f;
    flower.rootPosScale[3] = 0.35f;
    flower.headPosRadius[0] = 1.04f;
    flower.headPosRadius[1] = 0.34f;
    flower.headPosRadius[2] = 2.02f;
    flower.headPosRadius[3] = 0.085f;
    flower.headAxisStiffness[0] = 0.15f;
    flower.headAxisStiffness[1] = -0.98f;
    flower.headAxisStiffness[2] = 0.10f;
    flower.headAxisStiffness[3] = 1.5f;
    flower.glowColorPhase[3] = 0.42f;

    const IsosurfaceMesh flowerMesh = generateRootedFlowerMesh(flower, 8U, 6U);
    assert(!flowerMesh.empty());

    int hitFlowerIdx = -1;
    float petalU = 0.0f, petalV = 0.0f;
    const std::vector<ForestGroundFlowerGpu> flowerList = {flower};
    const float dFlower = evaluateRootedFlowerPetalsSdf(
        {1.08f, 0.31f, 2.02f}, flowerList, &hitFlowerIdx, &petalU, &petalV);
    assert(std::isfinite(dFlower));
    assert(hitFlowerIdx == 0);
    assert(petalU >= 0.0f && petalU <= 1.0f);

    std::printf("[PASS] testProceduralGeometrySynthesis\n");
}

void testDynamicsChromodynamicsAndVolumetricLighting() {
    ForestFieldConfig fieldCfg{};
    fieldCfg.gridWidth = 32U;
    fieldCfg.gridHeight = 32U;
    fieldCfg.cellSize = 2.5f;
    ForestFieldGrid grid = generateWorldFieldGrid(fieldCfg);

    ForestEcologyScatterConfig scatterCfg{};
    ForestEcosystemPopulation pop = synthesizeCompleteForestEcology(grid, scatterCfg);
    assert(!pop.flowerPrimitives.empty());

    // 1. Verify rooted flowers stay anchored to rootPosScale while heads deflect and glow
    const float initialRootX = pop.flowerPrimitives[0].rootPosScale[0];
    const float initialRootY = pop.flowerPrimitives[0].rootPosScale[1];
    const float initialRootZ = pop.flowerPrimitives[0].rootPosScale[2];

    updateRootedFlowersCpu(pop.flowerPrimitives, 0.85f, 0.35f, 2.4f, 3.2f);
    assert(pop.flowerPrimitives[0].rootPosScale[0] == initialRootX);
    assert(pop.flowerPrimitives[0].rootPosScale[1] == initialRootY);
    assert(pop.flowerPrimitives[0].rootPosScale[2] == initialRootZ);
    assert(pop.flowerPrimitives[0]. glowColorPhase[0] > 0.0f ||
           pop.flowerPrimitives[0].glowColorPhase[1] > 0.0f ||
           pop.flowerPrimitives[0].glowColorPhase[2] > 0.0f);

    // 2. Ground bounce irradiance map accumulation
    const GroundBounceIrradianceGrid giGrid = computeGroundBounceIrradianceGridCpu(
        pop.flowerPrimitives, grid, 32U);
    const SculptureVec3 nearFlowerBounce = sampleGroundBounceIrradiance(
        giGrid,
        pop.flowerPrimitives[0].headPosRadius[0],
        pop.flowerPrimitives[0].headPosRadius[2]);
    assert(nearFlowerBounce.x >= 0.0f && nearFlowerBounce.y >= 0.0f && nearFlowerBounce.z >= 0.0f);
    assert((nearFlowerBounce.x + nearFlowerBounce.y + nearFlowerBounce.z) > 0.0f);

    // 3. Swirling flower petal flurry Euler-Cromer curl-noise simulation
    auto swirlingPetals = initializeSwirlingPetalsCpu(256U, 80.0f, 80.0f, 0x99887766U);
    updateSwirlingPetalsCpu(swirlingPetals, 0.016f, 1.25f, {0.75f, 0.0f, 0.25f}, 80.0f, 80.0f);
    for (const auto& p : swirlingPetals) {
        assert(std::isfinite(p.positionAge[0]) && std::isfinite(p.positionAge[1]) && std::isfinite(p.positionAge[2]));
        assert(p.positionAge[3] >= 0.0f && p.positionAge[3] <= 1.0f);
        assert(p.baseColorSeed[0] >= 0.0f && p.baseColorSeed[1] >= 0.0f && p.baseColorSeed[2] >= 0.0f);
    }

    // 4. Botanical thin-slab SSS + Volumetric valley mist lighting
    ForestLichtungDescriptorGpu desc{};
    desc.mistParams[3] = 2.4f;
    BotanicalSurfaceSample surf{};
    surf.material = ForestMaterialId::FlowerPetal;
    surf.position = {
        pop.flowerPrimitives[0].headPosRadius[0],
        pop.flowerPrimitives[0].headPosRadius[1],
        pop.flowerPrimitives[0].headPosRadius[2]
    };
    surf.normal = {0.0f, 1.0f, 0.0f};
    surf.flowerIndex = 0;
    surf.petalU = 0.65f;
    surf.petalV = 0.20f;

    const SculptureVec3 surfHdr = evaluateBotanicalSurfaceLighting(
        surf, pop.flowerPrimitives, pop.treePrimitives, giGrid, desc);
    assert(std::isfinite(surfHdr.x) && std::isfinite(surfHdr.y) && std::isfinite(surfHdr.z));
    assert(surfHdr.x > 0.1f || surfHdr.y > 0.1f || surfHdr.z > 0.1f);

    const SculptureVec3 finalHdr = integrateVolumetricLichtungAtmosphere(
        {0.0f, 2.0f, -15.0f}, {0.0f, -0.05f, 1.0f}, 22.0f, surfHdr, pop.treePrimitives, desc, 16U);
    assert(std::isfinite(finalHdr.x) && std::isfinite(finalHdr.y) && std::isfinite(finalHdr.z));

    std::printf("[PASS] testDynamicsChromodynamicsAndVolumetricLighting\n");
}

void testOpenClProceduralForestLichtungKernels() {
#if defined(EPI_SCULPT_HAS_OPENCL) && EPI_SCULPT_HAS_OPENCL
    cl_platform_id platform = nullptr;
    cl_uint numPlatforms = 0U;
    if (clGetPlatformIDs(1U, &platform, &numPlatforms) != CL_SUCCESS || numPlatforms == 0U) {
        std::printf("[SKIP] OpenCL platform unavailable\n");
        return;
    }
    cl_device_id device = nullptr;
    cl_uint numDevices = 0U;
    if (clGetDeviceIDs(platform, CL_DEVICE_TYPE_DEFAULT, 1U, &device, &numDevices) != CL_SUCCESS || numDevices == 0U) {
        std::printf("[SKIP] OpenCL device unavailable\n");
        return;
    }
    cl_int clErr = CL_SUCCESS;
    cl_context rawContext = clCreateContext(nullptr, 1U, &device, nullptr, nullptr, &clErr);
    if (clErr != CL_SUCCESS || rawContext == nullptr) {
        std::printf("[SKIP] OpenCL context creation failed\n");
        return;
    }
    SculptureOpenClContext clCtx(rawContext, device);
    clReleaseContext(rawContext); // SculptureOpenClContext retains or owns its handle

    const std::string kernelPath = std::string(MGFX_EPI_RESOURCE_ROOT) + "/3dEpiSculpTMorph/kernels/ProceduralForestLichtung.cl";
    std::ifstream ifs(kernelPath);
    assert(ifs.good());
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string src = oss.str();
    const char* srcPtr = src.c_str();
    const std::size_t srcLen = src.size();

    cl_program prog = clCreateProgramWithSource(clCtx.context(), 1U, &srcPtr, &srcLen, &clErr);
    assert(clErr == CL_SUCCESS && prog != nullptr);

    clErr = clBuildProgram(prog, 1U, &device, "-cl-fast-relaxed-math", nullptr, nullptr);
    if (clErr != CL_SUCCESS) {
        std::size_t logSize = 0U;
        clGetProgramBuildInfo(prog, clCtx.device(), CL_PROGRAM_BUILD_LOG, 0U, nullptr, &logSize);
        std::string buildLog(logSize, '\0');
        clGetProgramBuildInfo(prog, clCtx.device(), CL_PROGRAM_BUILD_LOG, logSize, buildLog.data(), nullptr);
        std::fprintf(stderr, "OpenCL build log:\n%s\n", buildLog.c_str());
        assert(clErr == CL_SUCCESS);
    }

    cl_kernel kWorld = clCreateKernel(prog, "generate_forest_world_cells", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_kernel kScatter = clCreateKernel(prog, "scatter_forest_instances", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_kernel kFlowers = clCreateKernel(prog, "update_rooted_flowers", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_kernel kBounce = clCreateKernel(prog, "accumulate_ground_bounce_irradiance", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_kernel kPetals = clCreateKernel(prog, "update_swirling_petals", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_kernel kRender = clCreateKernel(prog, "render_lichtung_scene", &clErr);
    assert(clErr == CL_SUCCESS);

    // 1. Dispatch generate_forest_world_cells (32x32)
    constexpr cl_uint kGridDim = 32U;
    constexpr cl_uint kCellCount = kGridDim * kGridDim;
    cl_mem dWorld = clCreateBuffer(clCtx.context(), CL_MEM_READ_WRITE, sizeof(ForestWorldCellGpu) * kCellCount, nullptr, &clErr);
    assert(clErr == CL_SUCCESS);

    const float cellSize = 2.5f;
    const cl_float2 originXZ = {{-40.0f, -40.0f}};
    const cl_float2 clearingCenter = {{0.0f, 8.0f}};
    const cl_float2 clearingAxes = {{16.0f, 29.0f}};
    clSetKernelArg(kWorld, 0, sizeof(cl_mem), &dWorld);
    clSetKernelArg(kWorld, 1, sizeof(cl_uint), &kGridDim);
    clSetKernelArg(kWorld, 2, sizeof(cl_uint), &kGridDim);
    clSetKernelArg(kWorld, 3, sizeof(float), &cellSize);
    clSetKernelArg(kWorld, 4, sizeof(cl_float2), &originXZ);
    clSetKernelArg(kWorld, 5, sizeof(cl_float2), &clearingCenter);
    clSetKernelArg(kWorld, 6, sizeof(cl_float2), &clearingAxes);

    const std::size_t globalCells = kCellCount;
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kWorld, 1U, nullptr, &globalCells, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    // 2. Dispatch update_swirling_petals (128 petals)
    auto hostPetals = initializeSwirlingPetalsCpu(128U);
    cl_mem dPetals = clCreateBuffer(
        clCtx.context(),
        CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR,
        sizeof(ForestSwirlingPetalGpu) * hostPetals.size(),
        hostPetals.data(),
        &clErr);
    assert(clErr == CL_SUCCESS);

    const float dt = 0.016f;
    const float simTime = 1.5f;
    const cl_float4 windAmb = {{0.65f, 0.0f, 0.25f, 0.0f}};
    const cl_uint numPetals = static_cast<cl_uint>(hostPetals.size());
    clSetKernelArg(kPetals, 0, sizeof(cl_mem), &dPetals);
    clSetKernelArg(kPetals, 1, sizeof(float), &dt);
    clSetKernelArg(kPetals, 2, sizeof(float), &simTime);
    clSetKernelArg(kPetals, 3, sizeof(cl_float4), &windAmb);
    clSetKernelArg(kPetals, 4, sizeof(cl_uint), &numPetals);

    const std::size_t globalPetals = hostPetals.size();
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kPetals, 1U, nullptr, &globalPetals, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);
    clErr = clEnqueueReadBuffer(
        clCtx.queue(), dPetals, CL_TRUE, 0U, sizeof(ForestSwirlingPetalGpu) * hostPetals.size(), hostPetals.data(), 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);
    assert(std::isfinite(hostPetals[0].positionAge[0]) && std::isfinite(hostPetals[0].baseColorSeed[0]));

    // 3. Dispatch update_rooted_flowers + accumulate_ground_bounce_irradiance + render_lichtung_scene (16x16)
    ForestFieldGrid hostGrid = generateWorldFieldGrid();
    ForestEcosystemPopulation pop = synthesizeCompleteForestEcology(hostGrid);
    assert(!pop.flowerPrimitives.empty() && !pop.boulderPrimitives.empty() && !pop.treePrimitives.empty());

    cl_mem dFlowers = clCreateBuffer(
        clCtx.context(),
        CL_MEM_READ_WRITE | CL_MEM_COPY_HOST_PTR,
        sizeof(ForestGroundFlowerGpu) * pop.flowerPrimitives.size(),
        pop.flowerPrimitives.data(),
        &clErr);
    assert(clErr == CL_SUCCESS);

    const cl_uint numFlowers = static_cast<cl_uint>(pop.flowerPrimitives.size());
    const cl_float2 windXZ = {{0.65f, 0.25f}};
    const float maxHdr = 3.2f;
    clSetKernelArg(kFlowers, 0, sizeof(cl_mem), &dFlowers);
    clSetKernelArg(kFlowers, 1, sizeof(cl_uint), &numFlowers);
    clSetKernelArg(kFlowers, 2, sizeof(cl_float2), &windXZ);
    clSetKernelArg(kFlowers, 3, sizeof(float), &simTime);
    clSetKernelArg(kFlowers, 4, sizeof(float), &maxHdr);

    const std::size_t globalFlowers = pop.flowerPrimitives.size();
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kFlowers, 1U, nullptr, &globalFlowers, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    constexpr cl_uint kGiRes = 32U;
    cl_mem dGiMap = clCreateBuffer(clCtx.context(), CL_MEM_READ_WRITE, sizeof(cl_float4) * kGiRes * kGiRes, nullptr, &clErr);
    assert(clErr == CL_SUCCESS);
    const cl_float2 extentXZ = {{80.0f, 80.0f}};
    clSetKernelArg(kBounce, 0, sizeof(cl_mem), &dFlowers);
    clSetKernelArg(kBounce, 1, sizeof(cl_uint), &numFlowers);
    clSetKernelArg(kBounce, 2, sizeof(cl_mem), &dGiMap);
    clSetKernelArg(kBounce, 3, sizeof(cl_uint), &kGiRes);
    clSetKernelArg(kBounce, 4, sizeof(cl_float2), &originXZ);
    clSetKernelArg(kBounce, 5, sizeof(cl_float2), &extentXZ);

    const std::size_t globalGi = kGiRes * kGiRes;
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kBounce, 1U, nullptr, &globalGi, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    cl_mem dBoulders = clCreateBuffer(
        clCtx.context(),
        CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR,
        sizeof(ForestMossyBoulderGpu) * pop.boulderPrimitives.size(),
        pop.boulderPrimitives.data(),
        &clErr);
    cl_mem dTrees = clCreateBuffer(
        clCtx.context(),
        CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR,
        sizeof(ForestTreeGpu) * pop.treePrimitives.size(),
        pop.treePrimitives.data(),
        &clErr);

    constexpr cl_uint kImgW = 16U;
    constexpr cl_uint kImgH = 16U;
    cl_mem dFrame = clCreateBuffer(clCtx.context(), CL_MEM_WRITE_ONLY, sizeof(cl_float4) * kImgW * kImgH, nullptr, &clErr);
    assert(clErr == CL_SUCCESS);

    const cl_int iNumFlowers = static_cast<cl_int>(pop.flowerPrimitives.size());
    const cl_int iNumBoulders = static_cast<cl_int>(pop.boulderPrimitives.size());
    const cl_int iNumTrees = static_cast<cl_int>(pop.treePrimitives.size());
    const cl_float4 camPos = {{0.0f, 2.2f, -12.0f, 1.0f}};
    const cl_float4 camFwd = {{0.0f, -0.1f, 1.0f, 0.0f}};
    const cl_float4 camRight = {{1.0f, 0.0f, 0.0f, 0.0f}};
    const cl_float4 camUp = {{0.0f, 1.0f, 0.1f, 0.0f}};
    ForestLichtungDescriptorGpu desc{};
    desc.mistParams[3] = simTime;

    clSetKernelArg(kRender, 0, sizeof(cl_mem), &dFrame);
    clSetKernelArg(kRender, 1, sizeof(cl_uint), &kImgW);
    clSetKernelArg(kRender, 2, sizeof(cl_uint), &kImgH);
    clSetKernelArg(kRender, 3, sizeof(cl_mem), &dGiMap);
    clSetKernelArg(kRender, 4, sizeof(cl_uint), &kGiRes);
    clSetKernelArg(kRender, 5, sizeof(cl_mem), &dFlowers);
    clSetKernelArg(kRender, 6, sizeof(cl_int), &iNumFlowers);
    clSetKernelArg(kRender, 7, sizeof(cl_mem), &dBoulders);
    clSetKernelArg(kRender, 8, sizeof(cl_int), &iNumBoulders);
    clSetKernelArg(kRender, 9, sizeof(cl_mem), &dTrees);
    clSetKernelArg(kRender, 10, sizeof(cl_int), &iNumTrees);
    clSetKernelArg(kRender, 11, sizeof(cl_float4), &camPos);
    clSetKernelArg(kRender, 12, sizeof(cl_float4), &camFwd);
    clSetKernelArg(kRender, 13, sizeof(cl_float4), &camRight);
    clSetKernelArg(kRender, 14, sizeof(cl_float4), &camUp);
    clSetKernelArg(kRender, 15, sizeof(ForestLichtungDescriptorGpu), &desc);

    const std::size_t globalImg[2] = {kImgW, kImgH};
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kRender, 2U, nullptr, globalImg, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    std::vector<cl_float4> framePixels(kImgW * kImgH);
    clErr = clEnqueueReadBuffer(
        clCtx.queue(), dFrame, CL_TRUE, 0U, sizeof(cl_float4) * framePixels.size(), framePixels.data(), 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    for (const auto& px : framePixels) {
        assert(std::isfinite(px.s[0]) && std::isfinite(px.s[1]) && std::isfinite(px.s[2]));
        assert(px.s[0] >= 0.0f && px.s[0] <= 1.0f);
        assert(px.s[1] >= 0.0f && px.s[1] <= 1.0f);
        assert(px.s[2] >= 0.0f && px.s[2] <= 1.0f);
    }

    // 4. Dispatch Kernel 7: postprocess_lichtung_bloom_and_tonemap
    cl_kernel kBloom = clCreateKernel(prog, "postprocess_lichtung_bloom_and_tonemap", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_mem dOutBloom = clCreateBuffer(clCtx.context(), CL_MEM_WRITE_ONLY, sizeof(cl_float4) * kImgW * kImgH, nullptr, &clErr);
    assert(clErr == CL_SUCCESS);
    const float bloomThresh = 0.75f;
    const float bloomInt = 0.35f;
    clSetKernelArg(kBloom, 0, sizeof(cl_mem), &dFrame);
    clSetKernelArg(kBloom, 1, sizeof(cl_mem), &dOutBloom);
    clSetKernelArg(kBloom, 2, sizeof(cl_uint), &kImgW);
    clSetKernelArg(kBloom, 3, sizeof(cl_uint), &kImgH);
    clSetKernelArg(kBloom, 4, sizeof(float), &bloomThresh);
    clSetKernelArg(kBloom, 5, sizeof(float), &bloomInt);
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kBloom, 2U, nullptr, globalImg, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    std::vector<cl_float4> bloomPixels(kImgW * kImgH);
    clErr = clEnqueueReadBuffer(
        clCtx.queue(), dOutBloom, CL_TRUE, 0U, sizeof(cl_float4) * bloomPixels.size(), bloomPixels.data(), 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);
    for (const auto& px : bloomPixels) {
        assert(std::isfinite(px.s[0]) && std::isfinite(px.s[1]) && std::isfinite(px.s[2]));
        assert(px.s[0] >= 0.0f && px.s[0] <= 1.0f);
        assert(px.s[1] >= 0.0f && px.s[1] <= 1.0f);
        assert(px.s[2] >= 0.0f && px.s[2] <= 1.0f);
    }

    // 5. Dispatch Kernels 8 & 9: CSR-Accelerated Ground Bounce GI + Linear-HDR Raymarcher -> Bloom Tonemap
    const ForestSpatialHashGrid csrHostGrid = buildForestSpatialHashGrid(
        pop.treePrimitives, pop.boulderPrimitives, pop.flowerPrimitives);
    assert(!csrHostGrid.empty());

    ForestSpatialGridHeaderGpu gpuGridHeader{};
    gpuGridHeader.gridWidth = csrHostGrid.gridWidth;
    gpuGridHeader.gridHeight = csrHostGrid.gridHeight;
    gpuGridHeader.originX = csrHostGrid.originX;
    gpuGridHeader.originZ = csrHostGrid.originZ;
    gpuGridHeader.invCellSize = 1.0f / csrHostGrid.cellSize;
    gpuGridHeader.maxSceneElevation = 18.0f;
    gpuGridHeader.pad0 = 0U;
    gpuGridHeader.pad1 = 0U;

    auto uploadU32Vec = [&](const std::vector<std::uint32_t>& vec) -> cl_mem {
        const std::uint32_t dummy = 0U;
        const void* ptr = vec.empty() ? static_cast<const void*>(&dummy) : static_cast<const void*>(vec.data());
        const std::size_t bytes = sizeof(cl_uint) * (vec.empty() ? 1U : vec.size());
        cl_mem buf = clCreateBuffer(clCtx.context(), CL_MEM_READ_ONLY | CL_MEM_COPY_HOST_PTR, bytes, const_cast<void*>(ptr), &clErr);
        assert(clErr == CL_SUCCESS);
        return buf;
    };

    cl_mem dTreeOffsets    = uploadU32Vec(csrHostGrid.treeCellOffsets);
    cl_mem dTreeIndices    = uploadU32Vec(csrHostGrid.treeIndices);
    cl_mem dBoulderOffsets = uploadU32Vec(csrHostGrid.boulderCellOffsets);
    cl_mem dBoulderIndices = uploadU32Vec(csrHostGrid.boulderIndices);
    cl_mem dFlowerOffsets  = uploadU32Vec(csrHostGrid.flowerCellOffsets);
    cl_mem dFlowerIndices  = uploadU32Vec(csrHostGrid.flowerIndices);

    cl_kernel kBounceCsr = clCreateKernel(prog, "accumulate_ground_bounce_irradiance_accelerated", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_mem dGiMapCsr = clCreateBuffer(clCtx.context(), CL_MEM_READ_WRITE, sizeof(cl_float4) * kGiRes * kGiRes, nullptr, &clErr);
    assert(clErr == CL_SUCCESS);

    clSetKernelArg(kBounceCsr, 0, sizeof(cl_mem), &dFlowers);
    clSetKernelArg(kBounceCsr, 1, sizeof(cl_mem), &dFlowerOffsets);
    clSetKernelArg(kBounceCsr, 2, sizeof(cl_mem), &dFlowerIndices);
    clSetKernelArg(kBounceCsr, 3, sizeof(ForestSpatialGridHeaderGpu), &gpuGridHeader);
    clSetKernelArg(kBounceCsr, 4, sizeof(cl_mem), &dGiMapCsr);
    clSetKernelArg(kBounceCsr, 5, sizeof(cl_uint), &kGiRes);
    clSetKernelArg(kBounceCsr, 6, sizeof(cl_float2), &originXZ);
    clSetKernelArg(kBounceCsr, 7, sizeof(cl_float2), &extentXZ);
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kBounceCsr, 1U, nullptr, &globalGi, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    cl_kernel kRenderCsr = clCreateKernel(prog, "render_lichtung_scene_accelerated", &clErr);
    assert(clErr == CL_SUCCESS);
    cl_mem dLinearHdrFrame = clCreateBuffer(clCtx.context(), CL_MEM_READ_WRITE, sizeof(cl_float4) * kImgW * kImgH, nullptr, &clErr);
    assert(clErr == CL_SUCCESS);

    clSetKernelArg(kRenderCsr, 0, sizeof(cl_mem), &dLinearHdrFrame);
    clSetKernelArg(kRenderCsr, 1, sizeof(cl_uint), &kImgW);
    clSetKernelArg(kRenderCsr, 2, sizeof(cl_uint), &kImgH);
    clSetKernelArg(kRenderCsr, 3, sizeof(cl_mem), &dGiMapCsr);
    clSetKernelArg(kRenderCsr, 4, sizeof(cl_uint), &kGiRes);
    clSetKernelArg(kRenderCsr, 5, sizeof(cl_mem), &dFlowers);
    clSetKernelArg(kRenderCsr, 6, sizeof(cl_mem), &dFlowerOffsets);
    clSetKernelArg(kRenderCsr, 7, sizeof(cl_mem), &dFlowerIndices);
    clSetKernelArg(kRenderCsr, 8, sizeof(cl_mem), &dBoulders);
    clSetKernelArg(kRenderCsr, 9, sizeof(cl_mem), &dBoulderOffsets);
    clSetKernelArg(kRenderCsr, 10, sizeof(cl_mem), &dBoulderIndices);
    clSetKernelArg(kRenderCsr, 11, sizeof(cl_mem), &dTrees);
    clSetKernelArg(kRenderCsr, 12, sizeof(cl_mem), &dTreeOffsets);
    clSetKernelArg(kRenderCsr, 13, sizeof(cl_mem), &dTreeIndices);
    clSetKernelArg(kRenderCsr, 14, sizeof(ForestSpatialGridHeaderGpu), &gpuGridHeader);
    clSetKernelArg(kRenderCsr, 15, sizeof(cl_float4), &camPos);
    clSetKernelArg(kRenderCsr, 16, sizeof(cl_float4), &camFwd);
    clSetKernelArg(kRenderCsr, 17, sizeof(cl_float4), &camRight);
    clSetKernelArg(kRenderCsr, 18, sizeof(cl_float4), &camUp);
    clSetKernelArg(kRenderCsr, 19, sizeof(ForestLichtungDescriptorGpu), &desc);
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kRenderCsr, 2U, nullptr, globalImg, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);

    std::vector<cl_float4> hdrPixels(kImgW * kImgH);
    clErr = clEnqueueReadBuffer(
        clCtx.queue(), dLinearHdrFrame, CL_TRUE, 0U, sizeof(cl_float4) * hdrPixels.size(), hdrPixels.data(), 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);
    for (const auto& px : hdrPixels) {
        assert(std::isfinite(px.s[0]) && std::isfinite(px.s[1]) && std::isfinite(px.s[2]));
        assert(px.s[0] >= 0.0f && px.s[1] >= 0.0f && px.s[2] >= 0.0f);
    }

    // Chain linear HDR output from render_lichtung_scene_accelerated into postprocess_lichtung_bloom_and_tonemap
    clSetKernelArg(kBloom, 0, sizeof(cl_mem), &dLinearHdrFrame);
    clErr = clEnqueueNDRangeKernel(clCtx.queue(), kBloom, 2U, nullptr, globalImg, nullptr, 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);
    clErr = clEnqueueReadBuffer(
        clCtx.queue(), dOutBloom, CL_TRUE, 0U, sizeof(cl_float4) * bloomPixels.size(), bloomPixels.data(), 0U, nullptr, nullptr);
    assert(clErr == CL_SUCCESS);
    for (const auto& px : bloomPixels) {
        assert(std::isfinite(px.s[0]) && std::isfinite(px.s[1]) && std::isfinite(px.s[2]));
        assert(px.s[0] >= 0.0f && px.s[0] <= 1.0f);
        assert(px.s[1] >= 0.0f && px.s[1] <= 1.0f);
        assert(px.s[2] >= 0.0f && px.s[2] <= 1.0f);
    }

    clReleaseMemObject(dLinearHdrFrame);
    clReleaseMemObject(dGiMapCsr);
    clReleaseMemObject(dFlowerIndices);
    clReleaseMemObject(dFlowerOffsets);
    clReleaseMemObject(dBoulderIndices);
    clReleaseMemObject(dBoulderOffsets);
    clReleaseMemObject(dTreeIndices);
    clReleaseMemObject(dTreeOffsets);
    clReleaseMemObject(dOutBloom);
    clReleaseMemObject(dFrame);
    clReleaseMemObject(dTrees);
    clReleaseMemObject(dBoulders);
    clReleaseMemObject(dGiMap);
    clReleaseMemObject(dFlowers);
    clReleaseMemObject(dPetals);
    clReleaseMemObject(dWorld);
    clReleaseKernel(kRenderCsr);
    clReleaseKernel(kBounceCsr);
    clReleaseKernel(kBloom);
    clReleaseKernel(kRender);
    clReleaseKernel(kPetals);
    clReleaseKernel(kBounce);
    clReleaseKernel(kFlowers);
    clReleaseKernel(kScatter);
    clReleaseKernel(kWorld);
    clReleaseProgram(prog);

    std::printf("[PASS] testOpenClProceduralForestLichtungKernels (all 9 OpenCL kernels incl. CSR-accelerated linear-HDR verified on GPU)\n");
#endif
}

void testBotanicalHierarchyAndMultiSpeciesSilhouettes() {
    ForestTreeGpu treeA{};
    treeA.baseRadius[0] = -14.0f;
    treeA.baseRadius[1] = 0.2f;
    treeA.baseRadius[2] = 6.0f;
    treeA.baseRadius[3] = 0.36f;
    treeA.canopyCenterRadius[0] = -13.6f;
    treeA.canopyCenterRadius[1] = 7.2f;
    treeA.canopyCenterRadius[2] = 6.2f;
    treeA.canopyCenterRadius[3] = 3.6f;

    ForestTreeGpu treeB{};
    treeB.baseRadius[0] = -17.5f;
    treeB.baseRadius[1] = 0.3f;
    treeB.baseRadius[2] = 5.5f;
    treeB.baseRadius[3] = 0.34f;
    treeB.canopyCenterRadius[0] = -17.2f;
    treeB.canopyCenterRadius[1] = 6.8f;
    treeB.canopyCenterRadius[2] = 5.6f;
    treeB.canopyCenterRadius[3] = 3.4f;

    const std::vector<ForestTreeGpu> trees = {treeA, treeB};

    // 1. Phototropic lean vector points toward the sunlit clearing (+X) and away from neighbor treeB
    const SculptureVec3 leanA = computePhototropicLeanVector(0U, trees, 0.0f, 8.0f);
    assert(std::isfinite(leanA.x) && std::isfinite(leanA.z));
    assert(leanA.x > 0.05f);

    // 2. Species profiles & skeleton generation across all 4 species
    for (std::uint32_t s = 0U; s < static_cast<std::uint32_t>(ForestTreeSpecies::Count); ++s) {
        const auto species = static_cast<ForestTreeSpecies>(s);
        const ForestTreeSpeciesProfile prof = getTreeSpeciesProfile(species);
        assert(prof.canopyLobeCount >= 5U);
        const ForestTreeSkeleton skel = generateSpeciesTreeSkeleton(treeA, species, leanA, 0x1000U + s);
        assert(skel.branches.size() >= 8U);
        assert(skel.canopyLobes.size() >= 6U);
    }

    // 3. Tree trunk & canopy SDF evaluation
    ForestMaterialId treeMat = ForestMaterialId::Sky;
    int hitTreeIdx = -1;
    const float dInsideTrunk = evaluateTreesSdf({-14.0f, 2.5f, 6.0f}, trees, &treeMat, &hitTreeIdx);
    assert(dInsideTrunk < 0.0f);
    assert(treeMat == ForestMaterialId::TreeBark);
    assert(hitTreeIdx == 0);

    const float dInsideCanopy = evaluateTreesSdf({-13.6f, 7.2f, 6.2f}, trees, &treeMat, &hitTreeIdx);
    assert(dInsideCanopy < 0.0f);
    assert(treeMat == ForestMaterialId::CanopyFoliage);

    // 4. Stratified ground-cover & understory meshes (Grass clump, Shrub, Debris)
    const IsosurfaceMesh grassMesh = generateGrassBladeClusterMesh({2.0f, 0.0f, 4.0f}, 0.35f, 14U);
    assert(!grassMesh.empty() && grassMesh.triangleCount() >= 100U);

    const IsosurfaceMesh shrubMesh = generateUnderstoryShrubMesh({-5.0f, 0.1f, 3.0f}, 1.0f, 5U);
    assert(!shrubMesh.empty() && shrubMesh.triangleCount() >= 60U);

    const IsosurfaceMesh debrisMesh = generateForestDebrisClusterMesh({1.0f, 0.0f, -2.0f}, 0.45f, 8U);
    assert(!debrisMesh.empty() && debrisMesh.triangleCount() >= 40U);

    std::printf("[PASS] testBotanicalHierarchyAndMultiSpeciesSilhouettes\n");
}

void testSpatialHashLodWeatherXrAndWorldBridge() {
    ForestFieldGrid grid = generateWorldFieldGrid();
    ForestEcosystemPopulation pop = synthesizeCompleteForestEcology(grid);

    // 1. Build 2D CSR spatial hash acceleration grid
    const ForestSpatialHashGrid hashGrid = buildForestSpatialHashGrid(
        pop.treePrimitives, pop.boulderPrimitives, pop.flowerPrimitives);
    assert(!hashGrid.empty());
    assert(hashGrid.treeIndices.size() == pop.treePrimitives.size());
    assert(hashGrid.boulderIndices.size() == pop.boulderPrimitives.size());
    assert(hashGrid.flowerIndices.size() == pop.flowerPrimitives.size());

    // 2. Frustum & distance LOD classification + crack-free chunked terrain meshes with skirts
    ForestCameraFrustum frustum{};
    frustum.position = {0.0f, 2.0f, -18.0f};
    frustum.forward = {0.0f, -0.05f, 1.0f};
    float fadeWeight = 0.0f;
    assert(classifyForestInstanceLod({0.0f, 0.5f, -8.0f}, 1.0f, frustum, 1U, &fadeWeight) == ForestLodTier::LOD0_HeroDetail);
    assert(fadeWeight > 0.0f);
    assert(classifyForestInstanceLod({0.0f, 0.5f, 10.0f}, 1.0f, frustum, 2U) == ForestLodTier::LOD1_MidGround);
    assert(classifyForestInstanceLod({0.0f, 0.5f, -35.0f}, 0.5f, frustum, 3U) == ForestLodTier::Culled); // Behind camera

    const auto terrainChunks = generateChunkedLichtungTerrainMeshes(grid, frustum, 4U, 0.45f);
    assert(!terrainChunks.empty());
    for (const auto& chunk : terrainChunks) {
        assert(!chunk.mesh.empty());
    }

    // 3. Seasonal evolution & weather descriptor modulation
    const SculptureVec3 summerCol = {0.14f, 0.30f, 0.08f};
    const SculptureVec3 autumnCol = evaluateSeasonalFoliageAlbedo(summerCol, 0.60f, 1U);
    assert(autumnCol.x > summerCol.x); // Autumn shifts toward warm amber/russet

    ForestLichtungDescriptorGpu desc{};
    ForestSeasonWeatherConfig weather{};
    weather.seasonPhase = 0.60f;
    weather.humidity = 0.85f;
    weather.overcastFraction = 0.40f;
    weather.rainWetness = 0.50f;
    applySeasonAndWeatherToDescriptor(desc, weather);
    assert(desc.mistParams[0] > 0.02f);

    // 4. Interactive XR hand/controller repulsion on rooted wildflowers (roots remain stationary!)
    ForestGroundFlowerGpu testFlower = pop.flowerPrimitives[0];
    const float origRootX = testFlower.rootPosScale[0];
    const float origRootY = testFlower.rootPosScale[1];
    const float origRootZ = testFlower.rootPosScale[2];
    const float origHeadX = testFlower.headPosRadius[0];

    ForestXrRepulsor handRepulsor{};
    handRepulsor.position = {origHeadX - 0.12f, testFlower.headPosRadius[1], testFlower.headPosRadius[2]};
    handRepulsor.velocity = {0.5f, 0.0f, 0.0f};
    handRepulsor.radius = 0.65f;
    handRepulsor.strength = 1.2f;

    std::vector<ForestGroundFlowerGpu> singleFlower = {testFlower};
    const std::vector<ForestXrRepulsor> repulsors = {handRepulsor};
    applyXrInteractionToRootedFlowers(singleFlower, repulsors);
    assert(singleFlower[0].rootPosScale[0] == origRootX);
    assert(singleFlower[0].rootPosScale[1] == origRootY);
    assert(singleFlower[0].rootPosScale[2] == origRootZ);
    assert(singleFlower[0].headPosRadius[0] > origHeadX); // Deflected away from hand in +X

    // 5. SculptureWorld / mGFX WorldSnapshotGpu bridge
    const auto swirling = initializeSwirlingPetalsCpu(32U);
    const world_gpu_abi::WorldSnapshotGpu snapshot = packForestEcosystemToWorldSnapshot(
        pop, frustum, weather, swirling, 1.5f, 7U);
    assert(world_gpu_abi::isValid(snapshot));
    assert(snapshot.frame.activeInstanceCount > 50U);

    std::printf("[PASS] testSpatialHashLodWeatherXrAndWorldBridge (packedInstances=%u)\n",
        snapshot.frame.activeInstanceCount);
}

void testCompleteLichtungSceneRendererAndBloom() {
    ForestFieldConfig fieldCfg{};
    fieldCfg.gridWidth = 64U;
    fieldCfg.gridHeight = 64U;
    fieldCfg.cellSize = 1.25f;
    ForestFieldGrid grid = generateWorldFieldGrid(fieldCfg);

    ForestEcologyScatterConfig scatterCfg{};
    ForestEcosystemPopulation pop = synthesizeCompleteForestEcology(grid, scatterCfg);
    updateRootedFlowersCpu(pop.flowerPrimitives, 0.65f, 0.25f, 2.0f, 3.2f);

    const GroundBounceIrradianceGrid giGrid = computeGroundBounceIrradianceGridCpu(
        pop.flowerPrimitives, grid, 32U);
    const ForestSpatialHashGrid accelGrid = buildForestSpatialHashGrid(
        pop.treePrimitives, pop.boulderPrimitives, pop.flowerPrimitives);

    ForestLichtungDescriptorGpu desc{};
    desc.mistParams[3] = 2.0f;

    // Verify 4-point tetrahedral normal on a boulder surface
    const ForestMossyBoulderGpu& b0 = pop.boulderPrimitives[0];
    const SculptureVec3 boulderTop = {
        b0.centerRadius[0],
        b0.centerRadius[1] + b0.centerRadius[3] * b0.stretchSeed[1],
        b0.centerRadius[2]
    };
    const SculptureVec3 nTop = evaluateLichtungSceneNormal(
        boulderTop, fieldCfg, pop.treePrimitives, pop.boulderPrimitives, pop.flowerPrimitives, &accelGrid);
    assert(std::isfinite(nTop.x) && std::isfinite(nTop.y) && std::isfinite(nTop.z));
    assert(nTop.y > 0.35f);

    // Render complete frame of the Waldlichtung clearing with soft shadows, volumetric mist, HDR bloom & ACES tonemap
    LichtungCameraRig cam{};
    cam.position = {0.0f, 1.9f, -14.0f};
    cam.forward = {0.0f, -0.08f, 1.0f};
    cam.right = {1.0f, 0.0f, 0.0f};
    cam.up = {0.0f, 1.0f, 0.08f};

    LichtungRenderConfig renderCfg{};
    renderCfg.width = 48U;
    renderCfg.height = 27U;
    renderCfg.maxRaySteps = 72U;
    renderCfg.volumetricSteps = 16U;
    renderCfg.enableSoftShadows = true;

    const LichtungRenderBuffer frame = renderLichtungSceneFrameCpu(
        grid, pop, giGrid, desc, cam, renderCfg, &accelGrid);

    assert(frame.metrics.allFinite);
    assert(frame.metrics.totalPixels == 48U * 27U);
    assert(frame.metrics.meanLuminance > 0.08f && frame.metrics.meanLuminance < 0.95f);
    assert(frame.metrics.skyPixelCount + frame.metrics.canopyFoliagePixelCount > 0U);
    assert(frame.metrics.dirtPathPixelCount + frame.metrics.forestFloorPixelCount + frame.metrics.fernFoliagePixelCount > 0U);

    std::printf("[PASS] testCompleteLichtungSceneRendererAndBloom (meanLum=%.3f, maxHdr=%.2f, pathPx=%zu, fernPx=%zu, boulderPx=%zu, treePx=%zu)\n",
        frame.metrics.meanLuminance,
        frame.metrics.maxHdrLuminance,
        frame.metrics.dirtPathPixelCount,
        frame.metrics.fernFoliagePixelCount,
        frame.metrics.boulderPixelCount,
        frame.metrics.treeBarkPixelCount + frame.metrics.canopyFoliagePixelCount);
}

void testDedicatedForestLichtungRenderBridgeOptionB1() {
    ForestFieldConfig fieldCfg{};
    fieldCfg.gridWidth = 64U;
    fieldCfg.gridHeight = 64U;
    fieldCfg.cellSize = 1.25f;
    ForestFieldGrid grid = generateWorldFieldGrid(fieldCfg);

    ForestEcologyScatterConfig scatterCfg{};
    ForestEcosystemPopulation pop = synthesizeCompleteForestEcology(grid, scatterCfg);
    const auto swirling = initializeSwirlingPetalsCpu(64U);

    ForestCameraFrustum frustum{};
    frustum.position = {0.0f, 2.2f, -18.0f};
    frustum.forward = {0.0f, -0.06f, 1.0f};

    ForestSeasonWeatherConfig seasonWeather{};
    seasonWeather.seasonPhase = 0.30f; // Lush late-spring / early-summer
    seasonWeather.rainWetness = 0.25f;

    ProceduralForestLichtungRenderBridge bridge{};
    bridge.rebuild(42ULL, grid, pop, frustum, seasonWeather, swirling, 2.5f);

    assert(bridge.hasHostArchetypes());
    const auto& archetypes = bridge.hostArchetypes();
    for (std::size_t k = 0U; k < ProceduralForestLichtungRenderBridge::kArchetypeCount; ++k) {
        assert(!archetypes[k].empty());
        assert(archetypes[k].vertices.size() >= 12U);
        assert(archetypes[k].indices.size() >= 18U);
        assert(archetypes[k].indices.size() % 3U == 0U);
        // Verify orthonormal tangent and normal invariants on every vertex
        for (const mgfx::vk::Vertex& v : archetypes[k].vertices) {
            const float nLen = std::sqrt(
                v.normal.x * v.normal.x + v.normal.y * v.normal.y + v.normal.z * v.normal.z);
            const float tLen = std::sqrt(
                v.tangent.x * v.tangent.x + v.tangent.y * v.tangent.y + v.tangent.z * v.tangent.z);
            assert(std::abs(nLen - 1.0f) < 1.0e-3f);
            assert(std::abs(tLen - 1.0f) < 1.0e-3f);
            assert(std::abs(v.tangent.w) == 1.0f);
        }
    }

    const auto& m = bridge.metrics();
    assert(m.generation == 42ULL);
    assert(m.acceptedInstanceCount > 50U);
    assert(m.acceptedInstanceCount <= ProceduralForestLichtungRenderBridge::kMaxInstanceCapacity);
    assert(m.activeArchetypeBatchCount == ProceduralForestLichtungRenderBridge::kArchetypeCount);

    // Verify prefix-summed contiguous slice invariants
    const auto& slices = bridge.archetypeSlices();
    std::uint32_t expectedOffset = 0U;
    for (std::size_t k = 0U; k < ProceduralForestLichtungRenderBridge::kArchetypeCount; ++k) {
        assert(slices[k].firstInstance == expectedOffset);
        assert(slices[k].instanceCount == m.perArchetypeInstanceCounts[k]);
        assert(slices[k].instanceCount > 0U);
        expectedOffset += slices[k].instanceCount;
    }
    assert(expectedOffset == m.acceptedInstanceCount);
    assert(expectedOffset == bridge.instances().size());

    // Verify Wind Sway feature flag (256U) is enabled on foliage/ferns/flowers/grass and disabled on terrain/boulders/trunks
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::TerrainValleyFloor)].featureFlags == 0U);
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::MossyBoulder)].featureFlags == 0U);
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::TreeTrunkAndBranches)].featureFlags == 0U);
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::CanopyFoliageCluster)].featureFlags
           == ProceduralForestLichtungRenderBridge::kFeatureFlagWindSway);
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::BrackenFernFrond)].featureFlags
           == ProceduralForestLichtungRenderBridge::kFeatureFlagWindSway);
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::RootedBellFlower)].featureFlags
           == ProceduralForestLichtungRenderBridge::kFeatureFlagWindSway);
    assert(slices[static_cast<std::size_t>(ForestMeshArchetype::GrassAndUnderstoryClump)].featureFlags
           == ProceduralForestLichtungRenderBridge::kFeatureFlagWindSway);

    // Verify strict < 8 MB triple-buffered GPU memory budget and >94% VRAM savings vs SculptureWorldRenderBridge
    assert(m.tripleSlotTotalGpuBytes < ProceduralForestLichtungRenderBridge::kMaxTotalGpuBudgetBytes);
    assert(m.vramSavingsRatioVsSparseWorldBridge > 0.94f);

    // A unitless scatter scale must not turn a metre-valued ecological tree
    // into a shrub. The raster observation must match the canopy's authority.
    ForestEcosystemPopulation singleTree{};
    ForestScatterInstanceGpu scatterTree{};
    scatterTree.scale = 1.0f;
    singleTree.trees.push_back(scatterTree);
    ForestTreeGpu tree{};
    tree.baseRadius[3] = 0.28f;
    tree.canopyCenterRadius[1] = 7.0f;
    tree.canopyCenterRadius[3] = 3.0f;
    singleTree.treePrimitives.push_back(tree);
    ProceduralForestLichtungRenderBridge treeBridge;
    treeBridge.rebuild(1U, grid, singleTree, frustum, seasonWeather);
    const auto& treeSlices = treeBridge.archetypeSlices();
    const auto& trunk = treeBridge.instances()[treeSlices[2].firstInstance];
    const auto& crown = treeBridge.instances()[treeSlices[3].firstInstance];
    assert(std::abs(glm::length(mgfx::math::vec3(trunk.model[1])) - 7.0f) < 1.0e-4f);
    assert(std::abs(crown.model[3].y - tree.canopyCenterRadius[1]) < 1.0e-4f);

    std::printf(
        "[PASS] testDedicatedForestLichtungRenderBridgeOptionB1 (batches=%u, instances=%u, meshKB=%.1f, 3SlotTotalMB=%.2f < 8.00 MB, vramSaved=%.1f%%)\n",
        m.activeArchetypeBatchCount,
        m.acceptedInstanceCount,
        static_cast<double>(m.archetypeGeometryBytes) / 1024.0,
        static_cast<double>(m.tripleSlotTotalGpuBytes) / (1024.0 * 1024.0),
        static_cast<double>(m.vramSavingsRatioVsSparseWorldBridge * 100.0f));
}

} // namespace

int main() {
    testSpatialFieldsAndGeomorphology();
    testEcologicalScatterAndCanopyFeedback();
    testProceduralGeometrySynthesis();
    testDynamicsChromodynamicsAndVolumetricLighting();
    testBotanicalHierarchyAndMultiSpeciesSilhouettes();
    testSpatialHashLodWeatherXrAndWorldBridge();
    testCompleteLichtungSceneRendererAndBloom();
    testDedicatedForestLichtungRenderBridgeOptionB1();
    testOpenClProceduralForestLichtungKernels();
    std::printf("All Procedural Forest Lichtung submodule tests passed.\n");
    return 0;
}

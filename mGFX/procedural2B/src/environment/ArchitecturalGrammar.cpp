#include "mgfx/procedural2B/environment/ArchitecturalGrammar.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/geometry/TubeSweeper.h"
#include "mgfx/procedural2B/patterns/CircuitRouter.h"
#include "mgfx/procedural2B/patterns/MyceliumNetwork.h"

namespace mgfx::procedural2B::environment {

ArchitecturalBuildOutput synthesizeSanctuaryArchitecture(
    SceneCompiler& compiler,
    const ArchitecturalGrammarParams& params,
    const ArchitecturalMaterialSet& materials,
    const surfaces::SculpturalLightRig& baseLightRig,
    const SeedTree& seed,
    const ISpatialKeepoutField* keepout) {
    ArchitecturalBuildOutput out{};

    const PerformanceTier tier = compiler.budget().tier;
    const float rho = compiler.budget().clampedDensity;

    const float deckY = params.floorY;
    const float gardenY = deckY - std::max(0.08f, params.sunkenGardenDepth);
    const float ceilY = deckY + std::max(2.8f, params.ceilingHeight);
    const float cz = params.centerZ;

    // Ensure central deck spans at least outside any gameplay keepout zone:
    float deckHX = std::max(2.4f, params.deckHalfWidthX);
    const float deckHZ = std::max(3.2f, params.deckHalfDepthZ);
    if (keepout != nullptr) {
        // Probe X clearance so architectural curbs never intrude on play deck:
        while (deckHX < params.hallHalfWidthX - 1.2f &&
               keepout->signedClearance({deckHX, deckY + 0.5f, cz}) < 0.25f) {
            deckHX += 0.35f;
        }
    }

    const float hallHX = std::max(deckHX + 2.2f, params.hallHalfWidthX);
    const float hallHZ = std::max(deckHZ + 2.2f, params.hallHalfDepthZ);
    out.gardenMinXZ = {-hallHX + 0.25f, cz - hallHZ + 0.25f};
    out.gardenMaxXZ = { hallHX - 0.25f, cz + hallHZ - 0.25f};
    out.gardenBedY = gardenY;

    const std::uint32_t bays = std::clamp(params.sideBayCount, 3u, 8u);
    const float baySpanZ = (2.0f * hallHZ) / static_cast<float>(bays);

    // 1. Pre-populate sanctuary lantern / Kumiko screen sculptural bounce emitters
    //    so all architectural geometry receives warm placement-aware GI halos!
    surfaces::SculpturalLightRig rig = baseLightRig;
    rig.floorY = gardenY;

    for (std::uint32_t b = 0; b < bays; ++b) {
        const float zBay = (cz - hallHZ) + (static_cast<float>(b) + 0.5f) * baySpanZ;
        for (float side : {-1.0f, 1.0f}) {
            surfaces::SculpturalEmitter lantern{};
            lantern.position = {
                side * (hallHX - 0.45f),
                deckY + (params.enclosedSanctuaryDetail ? 2.25f : 1.85f),
                zBay};
            lantern.linearColor = materials.hasLivingConduits
                ? glm::normalize(materials.livingConduitBank.channels[b % 4u].baseEmissive + math::vec3(0.25f))
                : math::vec3(1.0f, 0.78f, 0.46f);
            lantern.radius = 4.6f;
            lantern.intensity = 0.44f;
            out.emitters.push_back(lantern);
            rig.bounceEmitters.push_back(lantern);
        }
    }
    // Focal Torii / Altar sanctuary beacon at -Z:
    {
        const float altarZ = cz - deckHZ - 0.85f;
        surfaces::SculpturalEmitter altarGlow{};
        altarGlow.position = {0.0f, deckY + 2.1f, altarZ};
        altarGlow.linearColor = materials.hasLivingConduits
            ? glm::normalize(materials.livingConduitBank.channels[0].baseEmissive + math::vec3(0.18f))
            : math::vec3(0.35f, 0.92f, 0.85f);
        altarGlow.radius = 6.2f;
        altarGlow.intensity = 0.55f;
        out.emitters.push_back(altarGlow);
        rig.bounceEmitters.push_back(altarGlow);
    }
    if (params.enclosedSanctuaryDetail) {
        // Overhead skylight oculus & +Z entrance transom bounce halos:
        surfaces::SculpturalEmitter oculusGlow{};
        oculusGlow.position = {0.0f, ceilY - 0.35f, cz};
        oculusGlow.linearColor = {0.96f, 0.88f, 0.72f};
        oculusGlow.radius = 7.5f;
        oculusGlow.intensity = 0.40f;
        out.emitters.push_back(oculusGlow);
        rig.bounceEmitters.push_back(oculusGlow);
    }

    // 2. Central *Engawa* Deck (when `emitDeckAndCurbs == true`) + Garden Stone Pedestals:
    {
        if (params.emitDeckAndCurbs) {
            const std::uint32_t deckSub = compiler.budget().highTessellation() ? 14u : 8u;
            const float cutX = params.deckInnerCutoutHalfExtentXZ.x;
            const float cutZ = params.deckInnerCutoutHalfExtentXZ.y;
            const float deckElevY = deckY - 0.004f;
            scene::MeshData deckTop{};
            if (cutX > 0.05f && cutZ > 0.05f &&
                cutX < deckHX - 0.05f && cutZ < deckHZ - 0.05f) {
                deckTop.name = "engawa_deck_surface";
                const auto appendApronStrip = [&](float x0, float x1, float z0, float z1,
                                                  std::uint32_t nu, std::uint32_t nv) {
                    if (x1 - x0 <= 1.0e-4f || z1 - z0 <= 1.0e-4f) return;
                    nu = std::max(1u, nu);
                    nv = std::max(1u, nv);
                    const auto base = static_cast<std::uint32_t>(deckTop.vertices.size());
                    const math::vec3 nrm{0.0f, 1.0f, 0.0f};
                    const math::vec4 tan{1.0f, 0.0f, 0.0f, 1.0f};
                    const math::vec4 col{1.0f};
                    for (std::uint32_t j = 0; j <= nv; ++j) {
                        const float tz = static_cast<float>(j) / static_cast<float>(nv);
                        const float z = z1 - (z1 - z0) * tz;
                        const float uvY = (cz + deckHZ - z) * 0.375f;
                        for (std::uint32_t i = 0; i <= nu; ++i) {
                            const float tx = static_cast<float>(i) / static_cast<float>(nu);
                            const float x = x0 + (x1 - x0) * tx;
                            const float uvX = (x + deckHX) * 0.375f;
                            deckTop.vertices.push_back(scene::Vertex{
                                .position = {x, deckElevY, z},
                                .normal = nrm,
                                .uv = {uvX, uvY},
                                .color = col,
                                .tangent = tan,
                            });
                        }
                    }
                    const std::uint32_t stride = nu + 1u;
                    for (std::uint32_t j = 0; j < nv; ++j) {
                        for (std::uint32_t i = 0; i < nu; ++i) {
                            const std::uint32_t i00 = base + j * stride + i;
                            const std::uint32_t i10 = i00 + 1u;
                            const std::uint32_t i01 = i00 + stride;
                            const std::uint32_t i11 = i01 + 1u;
                            deckTop.indices.insert(deckTop.indices.end(),
                                                   {i00, i10, i11, i00, i11, i01});
                        }
                    }
                };
                const std::uint32_t apronSubSide = std::max(2u, deckSub / 4u);
                appendApronStrip(-deckHX, -cutX, cz - deckHZ, cz + deckHZ, apronSubSide, deckSub);
                appendApronStrip( cutX,  deckHX, cz - deckHZ, cz + deckHZ, apronSubSide, deckSub);
                appendApronStrip(-cutX,   cutX,  cz - deckHZ, cz - cutZ,   deckSub, apronSubSide);
                appendApronStrip(-cutX,   cutX,  cz + cutZ,   cz + deckHZ, deckSub, apronSubSide);
            } else {
                deckTop = geometry::buildSubdividedPanel(
                    "engawa_deck_surface",
                    {0.0f, deckElevY, cz},
                    {deckHX, 0.0f, 0.0f},
                    {0.0f, 0.0f, -deckHZ},
                    deckSub, deckSub,
                    {deckHX * 0.75f, deckHZ * 0.75f});
            }
            surfaces::bakeSculpturalVertexLighting(
                deckTop, rig, tier, SemanticMaterialRole::ArchitecturalBackdrop);
            const auto deckMeshIdx = compiler.addMesh(std::move(deckTop));
            compiler.addObject("engawa_deck", deckMeshIdx, materials.deckFloor, math::mat4(1.0f), false);
        }

        scene::MeshData curbBatch{};
        curbBatch.name = params.emitDeckAndCurbs ? "engawa_stone_curbs" : "sanctuary_garden_plinths";

        if (params.emitDeckAndCurbs) {
            const float curbH = 0.5f * (deckY - gardenY) + 0.02f;
            const float curbY = gardenY + curbH - 0.02f;
            const float curbW = 0.18f;

            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox("curb_left", {curbW, curbH, deckHZ + curbW}, {-deckHX - curbW, curbY, cz}, 0.6f));
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox("curb_right", {curbW, curbH, deckHZ + curbW}, {deckHX + curbW, curbY, cz}, 0.6f));
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox("curb_back", {deckHX, curbH, curbW}, {0.0f, curbY, cz - deckHZ - curbW}, 0.6f));
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox("curb_front", {deckHX, curbH, curbW}, {0.0f, curbY, cz + deckHZ + curbW}, 0.6f));
        }

        // Hero Bonsai / Lantern stone pedestals in the sunken garden pockets:
        // When `enclosedSanctuaryDetail` is active (6-bay 15 x 21 m hall), align pedestals
        // directly to Bay 1 (`z ≈ -7.25`) and Bay 2/3 (`z ≈ -3.75`, centered in the `Botany`
        // diagnostic sightline!), plus Bay 4 (`z ≈ +3.25`)!
        const float pedX = 0.5f * (deckHX + hallHX);
        std::vector<math::vec2> pedCoords;
        if (params.enclosedSanctuaryDetail && bays >= 6u) {
            const float zBay1 = (cz - hallHZ) + 1.5f * baySpanZ;
            const float zBay2 = (cz - hallHZ) + 2.5f * baySpanZ;
            const float zBay4 = (cz - hallHZ) + 4.5f * baySpanZ;
            pedCoords = {
                {-pedX, zBay1}, { pedX, zBay1},
                {-pedX, zBay2}, { pedX, zBay2},
                {-pedX, zBay4}, { pedX, zBay4},
            };
        } else {
            const float pedZFront = cz + 0.58f * deckHZ;
            const float pedZBack = cz - 0.68f * deckHZ;
            pedCoords = {
                {-pedX, pedZBack},
                { pedX, pedZBack},
                {-pedX, pedZFront},
                { pedX, pedZFront},
            };
        }

        for (const auto& pc : pedCoords) {
            const float pedHalfH = 0.26f;
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "garden_pedestal",
                    {0.46f, pedHalfH, 0.46f},
                    {pc.x, gardenY + pedHalfH, pc.y},
                    0.8f));
            if (params.enclosedSanctuaryDetail) {
                // Stepped upper cap stone on hero plinth:
                geometry::appendMeshTransformed(
                    curbBatch,
                    geometry::buildArchitecturalBox(
                        "garden_pedestal_cap",
                        {0.52f, 0.045f, 0.52f},
                        {pc.x, gardenY + 2.0f * pedHalfH + 0.045f, pc.y},
                        0.8f));
            }
            const float topY = gardenY + 2.0f * pedHalfH + (params.enclosedSanctuaryDetail ? 0.09f : 0.0f);
            out.botanicalAnchors.push_back(BotanicalPocketAnchor{
                .position = {pc.x, topY, pc.y},
                .facingYawRadians = (pc.x < 0.0f) ? 0.72f : -0.72f,
                .maxRadius = 1.15f,
                .isHeroPedestal = true,
            });
        }

        // Stepped stone altar dais at the -Z focal shrine when `enclosedSanctuaryDetail` is active:
        if (params.enclosedSanctuaryDetail && !params.openFrontHangarPortal) {
            const float daisZ = cz - hallHZ + 1.05f;
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "altar_stone_dais_base",
                    {2.85f, 0.22f, 0.92f},
                    {0.0f, gardenY + 0.22f, daisZ},
                    0.65f));
            geometry::appendMeshTransformed(
                curbBatch,
                geometry::buildArchitecturalBox(
                    "altar_stone_dais_step",
                    {2.10f, 0.14f, 0.64f},
                    {0.0f, gardenY + 0.58f, daisZ - 0.12f},
                    0.65f));
        }

        surfaces::bakeSculpturalVertexLighting(
            curbBatch, rig, tier, SemanticMaterialRole::PrimaryDielectric);
        const auto curbIdx = compiler.addMesh(std::move(curbBatch));
        compiler.addObject(
            params.emitDeckAndCurbs ? "engawa_curbs_and_pedestals" : "sanctuary_pedestals_and_dais",
            curbIdx,
            materials.stoneCurbAndPlinth);
    }

    // 3. Outer Colonnade Structural Frame (Columns, Cantilevered Portal Knee-Braces, Coffered Ceiling & +Z Entrance Arch):
    {
        scene::MeshData frameBatch{};
        frameBatch.name = "sanctuary_structural_frame";
        const float colHalfH = 0.5f * (ceilY - gardenY);
        const float colMidY = gardenY + colHalfH;

        const auto pillarProto = geometry::buildArchitecturalBox(
            "pillar_proto", {0.16f, colHalfH, 0.16f}, {0.0f, 0.0f, 0.0f}, 0.5f);
        const auto braceProto = geometry::buildArchitecturalBox(
            "portal_knee_brace", {0.82f, 0.11f, 0.12f}, {0.0f, 0.0f, 0.0f}, 0.5f);

        for (std::uint32_t b = 0; b <= bays; ++b) {
            const float zPost = (cz - hallHZ) + static_cast<float>(b) * baySpanZ;
            for (float side : {-1.0f, 1.0f}) {
                math::mat4 xf = glm::translate(math::mat4(1.0f), {side * (hallHX - 0.18f), colMidY, zPost});
                if (std::abs(params.cantedButtressTilt) > 1.0e-3f) {
                    xf = glm::rotate(xf, side * params.cantedButtressTilt, math::vec3(0.0f, 0.0f, 1.0f));
                }
                geometry::appendMeshTransformed(frameBatch, pillarProto, xf);

                if (params.enclosedSanctuaryDetail) {
                    // Cantilevered 38-deg portal-arch knee-brace connecting pillar to transverse ceiling rafter:
                    math::mat4 braceXf = glm::translate(
                        math::mat4(1.0f),
                        {side * (hallHX - 0.72f), ceilY - 0.62f, zPost});
                    braceXf = glm::rotate(
                        braceXf,
                        side * 0.66f,
                        math::vec3(0.0f, 0.0f, 1.0f));
                    geometry::appendMeshTransformed(frameBatch, braceProto, braceXf);
                }
            }

            // Transverse ceiling rafters creating deep coffered skylight bays:
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox(
                    "ceiling_rafter",
                    {hallHX, 0.15f, 0.14f},
                    {0.0f, ceilY - 0.15f, zPost},
                    0.45f));
        }

        // Longitudinal eaves beams & coffer purlins:
        for (float xBeam : {-hallHX + 0.18f, -deckHX, 0.0f, deckHX, hallHX - 0.18f}) {
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox(
                    "ceiling_purlin",
                    {0.13f, 0.14f, hallHZ},
                    {xBeam, ceilY - 0.14f, cz},
                    0.45f));
        }

        // Wainscot sill & upper shoji transom rails along left/right walls:
        for (float side : {-1.0f, 1.0f}) {
            for (float railY : {deckY + 0.72f, ceilY - 0.75f}) {
                geometry::appendMeshTransformed(
                    frameBatch,
                    geometry::buildArchitecturalBox(
                        "wall_rail",
                        {0.10f, 0.08f, hallHZ},
                        {side * (hallHX - 0.16f), railY, cz},
                        0.5f));
            }
        }

        if (params.enclosedSanctuaryDetail) {
            // Central stepped Sacred Skylight Oculus Frame (`Ceiling` view focal anchor):
            const float oculusHX = 1.95f;
            const float oculusHZ = 2.75f;
            const float oculusRimY = ceilY - 0.24f;
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox("oculus_beam_w", {0.14f, 0.20f, oculusHZ}, {-oculusHX, oculusRimY, cz}, 0.5f));
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox("oculus_beam_e", {0.14f, 0.20f, oculusHZ}, { oculusHX, oculusRimY, cz}, 0.5f));
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox("oculus_beam_n", {oculusHX + 0.14f, 0.20f, 0.14f}, {0.0f, oculusRimY, cz - oculusHZ}, 0.5f));
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox("oculus_beam_s", {oculusHX + 0.14f, 0.20f, 0.14f}, {0.0f, oculusRimY, cz + oculusHZ}, 0.5f));

            // +Z Enclosed Sanctuary Entrance Bulkhead Portal Frame (`Rear` view at `cz + hallHZ`):
            const float rearZ = cz + hallHZ - 0.18f;
            const float portalHX = 2.15f;
            const float portalTopY = deckY + 3.20f;
            const float jambHalfH = 0.5f * (portalTopY - deckY);
            for (float side : {-1.0f, 1.0f}) {
                geometry::appendMeshTransformed(
                    frameBatch,
                    geometry::buildArchitecturalBox(
                        "rear_portal_jamb",
                        {0.18f, jambHalfH, 0.20f},
                        {side * portalHX, deckY + jambHalfH, rearZ},
                        0.55f));
            }
            // Twin portal lintels + central sliding-door meeting stile:
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox(
                    "rear_portal_lintel",
                    {portalHX + 0.45f, 0.16f, 0.24f},
                    {0.0f, portalTopY + 0.12f, rearZ},
                    0.55f));
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox(
                    "rear_portal_upper_tie",
                    {hallHX - 0.20f, 0.11f, 0.16f},
                    {0.0f, ceilY - 0.78f, rearZ},
                    0.55f));
            geometry::appendMeshTransformed(
                frameBatch,
                geometry::buildArchitecturalBox(
                    "rear_door_stile",
                    {0.06f, jambHalfH - 0.05f, 0.09f},
                    {0.0f, deckY + jambHalfH, rearZ + 0.06f},
                    0.55f));

            // Bay-mounted Sanctuary Lantern Frames along left & right walls (`Emission` view):
            for (std::uint32_t b = 0; b < bays; ++b) {
                const float zBay = (cz - hallHZ) + (static_cast<float>(b) + 0.5f) * baySpanZ;
                for (float side : {-1.0f, 1.0f}) {
                    const float lx = side * (hallHX - 0.34f);
                    const float ly = deckY + 2.32f;
                    geometry::appendMeshTransformed(
                        frameBatch,
                        geometry::buildArchitecturalBox("lantern_cap_top", {0.16f, 0.04f, 0.16f}, {lx, ly + 0.26f, zBay}, 0.8f));
                    geometry::appendMeshTransformed(
                        frameBatch,
                        geometry::buildArchitecturalBox("lantern_cap_bot", {0.14f, 0.035f, 0.14f}, {lx, ly - 0.26f, zBay}, 0.8f));
                }
            }
        }

        surfaces::bakeSculpturalVertexLighting(
            frameBatch, rig, tier, SemanticMaterialRole::PrimaryDielectric);
        const auto frameIdx = compiler.addMesh(std::move(frameBatch));
        compiler.addObject("sanctuary_timber_frame", frameIdx, materials.structuralTimberOrMetal);
    }

    // 4. Perimeter Walls, Coffered Ceiling Deck, Skylight Oculus & Backlit *Kumiko* *Shoji* Screens:
    {
        scene::MeshData wallBatch{};
        wallBatch.name = "sanctuary_wall_and_ceiling_envelope";
        const std::uint32_t wallSub = compiler.budget().highTessellation() ? 12u : 7u;
        const float wallMidY = 0.5f * (gardenY + ceilY);
        const float wallHalfH = 0.5f * (ceilY - gardenY);

        // Left wall (+X normal) & Right wall (-X normal):
        geometry::appendMeshTransformed(
            wallBatch,
            geometry::buildSubdividedPanel(
                "wall_left",
                {-hallHX, wallMidY, cz},
                {0.0f, 0.0f, hallHZ},
                {0.0f, wallHalfH, 0.0f},
                wallSub, 6u, {static_cast<float>(bays), 2.0f}));
        geometry::appendMeshTransformed(
            wallBatch,
            geometry::buildSubdividedPanel(
                "wall_right",
                {hallHX, wallMidY, cz},
                {0.0f, 0.0f, -hallHZ},
                {0.0f, wallHalfH, 0.0f},
                wallSub, 6u, {static_cast<float>(bays), 2.0f}));

        // Back wall (+Z normal at -Z shrine end) — unless openFrontHangarPortal opens the -Z vista!
        if (!params.openFrontHangarPortal) {
            geometry::appendMeshTransformed(
                wallBatch,
                geometry::buildSubdividedPanel(
                    "wall_altar_back",
                    {0.0f, wallMidY, cz - hallHZ},
                    {hallHX, 0.0f, 0.0f},
                    {0.0f, wallHalfH, 0.0f},
                    wallSub, 6u, {4.0f, 2.0f}));
        }

        // Rear wall behind viewer (-Z normal at cz + hallHZ):
        geometry::appendMeshTransformed(
            wallBatch,
            geometry::buildSubdividedPanel(
                "wall_entrance_rear",
                {0.0f, wallMidY, cz + hallHZ},
                {-hallHX, 0.0f, 0.0f},
                {0.0f, wallHalfH, 0.0f},
                wallSub, 6u, {4.0f, 2.0f}));

        // Coffered ceiling canopy (-Y normal):
        if (params.enclosedSanctuaryDetail && params.openSkylightOculus) {
            // Leave the central 3.60 x 5.20 m Sacred Skylight Oculus (`x in [-1.80, +1.80]`,
            // `z in [cz - 2.60, cz + 2.60]`) open to the overhead galactic starfield & nebula!
            const float ocHX = std::min(1.80f, hallHX - 0.80f);
            const float ocHZ = std::min(2.60f, hallHZ - 1.20f);
            const float northMinZ = cz - hallHZ;
            const float northMaxZ = cz - ocHZ;
            const float southMinZ = cz + ocHZ;
            const float southMaxZ = cz + hallHZ;
            const float northHalfZ = 0.5f * (northMaxZ - northMinZ);
            const float southHalfZ = 0.5f * (southMaxZ - southMinZ);
            const float sideSpanX = hallHX - ocHX;
            const float sideHalfX = 0.5f * sideSpanX;
            const float sideMidX = ocHX + sideHalfX;

            // North ceiling coffer slab (`z in [cz - hallHZ, cz - ocHZ]`):
            geometry::appendMeshTransformed(
                wallBatch,
                geometry::buildSubdividedPanel(
                    "ceiling_canopy_north",
                    {0.0f, ceilY, 0.5f * (northMinZ + northMaxZ)},
                    {hallHX, 0.0f, 0.0f},
                    {0.0f, 0.0f, northHalfZ},
                    wallSub, 4u, {4.0f, 2.0f}));
            // South ceiling coffer slab (`z in [cz + ocHZ, cz + hallHZ]`):
            geometry::appendMeshTransformed(
                wallBatch,
                geometry::buildSubdividedPanel(
                    "ceiling_canopy_south",
                    {0.0f, ceilY, 0.5f * (southMinZ + southMaxZ)},
                    {hallHX, 0.0f, 0.0f},
                    {0.0f, 0.0f, southHalfZ},
                    wallSub, 4u, {4.0f, 2.0f}));
            // West & East ceiling coffer slabs flanking the open oculus (`z in [cz - ocHZ, cz + ocHZ]`):
            for (float side : {-1.0f, 1.0f}) {
                geometry::appendMeshTransformed(
                    wallBatch,
                    geometry::buildSubdividedPanel(
                        side < 0.0f ? "ceiling_canopy_west" : "ceiling_canopy_east",
                        {side * sideMidX, ceilY, cz},
                        {sideHalfX, 0.0f, 0.0f},
                        {0.0f, 0.0f, ocHZ},
                        4u, 4u, {1.5f, 2.0f}));
            }
        } else {
            geometry::appendMeshTransformed(
                wallBatch,
                geometry::buildSubdividedPanel(
                    "ceiling_canopy",
                    {0.0f, ceilY, cz},
                    {hallHX, 0.0f, 0.0f},
                    {0.0f, 0.0f, hallHZ},
                    wallSub, wallSub, {4.0f, static_cast<float>(bays)}));
        }

        surfaces::bakeSculpturalVertexLighting(
            wallBatch, rig, tier, SemanticMaterialRole::ArchitecturalBackdrop);
        const auto wallIdx = compiler.addMesh(std::move(wallBatch));
        compiler.addObject("sanctuary_envelope", wallIdx, materials.backdropWallPanel, math::mat4(1.0f), false);

        // Backlit *Kumiko* Shoji screens, Ceiling Oculus/Luminaire Cassettes, Lantern Cores & Rear Transom:
        scene::MeshData screenBatch{};
        screenBatch.name = "kumiko_shoji_screens";
        const float screenBot = deckY + 0.80f;
        const float screenTop = params.enclosedSanctuaryDetail ? (deckY + 2.18f) : (ceilY - 0.83f);
        const float screenMidY = 0.5f * (screenBot + screenTop);
        const float screenHalfH = 0.5f * (screenTop - screenBot);
        const float screenHalfZ = 0.42f * baySpanZ;

        // Track bay indices already occupied by hero pedestals so remaining bays host bamboo/fern pockets:
        for (std::uint32_t b = 0; b < bays; ++b) {
            const float zBay = (cz - hallHZ) + (static_cast<float>(b) + 0.5f) * baySpanZ;
            const bool bayHasHeroPlinth =
                params.enclosedSanctuaryDetail && bays >= 6u && (b == 1u || b == 2u || b == 4u);

            for (float side : {-1.0f, 1.0f}) {
                geometry::appendMeshTransformed(
                    screenBatch,
                    geometry::buildSubdividedPanel(
                        "kumiko_bay_screen",
                        {side * (hallHX - 0.10f), screenMidY, zBay},
                        {0.0f, 0.0f, -side * screenHalfZ},
                        {0.0f, screenHalfH, 0.0f},
                        4u, 4u, {1.0f, 1.0f}));

                if (params.enclosedSanctuaryDetail) {
                    // Glowing *Kumiko* sanctuary lantern core inside each bay lantern frame:
                    geometry::appendMeshTransformed(
                        screenBatch,
                        geometry::buildArchitecturalBox(
                            "bay_lantern_core",
                            {0.10f, 0.22f, 0.10f},
                            {side * (hallHX - 0.34f), deckY + 2.32f, zBay},
                            1.2f));
                }

                // Register bamboo/fern grove pocket along outer garden perimeter:
                if (!bayHasHeroPlinth && (!params.enclosedSanctuaryDetail || b < bays - 1u)) {
                    out.botanicalAnchors.push_back(BotanicalPocketAnchor{
                        .position = {side * (hallHX - 1.05f), gardenY, zBay},
                        .facingYawRadians = (side < 0.0f) ? 1.570796f : -1.570796f,
                        .maxRadius = 0.78f,
                        .isHeroPedestal = false,
                    });
                }
            }
        }

        if (params.enclosedSanctuaryDetail) {
            if (params.openSkylightOculus) {
                // Recessed 4-sided glowing *Kumiko* oculus well collar framing the open skylight aperture:
                const float ocCollarHX = 1.80f;
                const float ocCollarHZ = 2.60f;
                const float ocCollarMidY = ceilY - 0.12f;
                const float ocCollarHalfH = 0.14f;
                for (float side : {-1.0f, 1.0f}) {
                    geometry::appendMeshTransformed(
                        screenBatch,
                        geometry::buildSubdividedPanel(
                            "oculus_collar_ew",
                            {side * ocCollarHX, ocCollarMidY, cz},
                            {0.0f, 0.0f, -side * ocCollarHZ},
                            {0.0f, ocCollarHalfH, 0.0f},
                            4u, 1u, {3.0f, 0.5f}));
                    geometry::appendMeshTransformed(
                        screenBatch,
                        geometry::buildSubdividedPanel(
                            "oculus_collar_ns",
                            {0.0f, ocCollarMidY, cz + side * ocCollarHZ},
                            {-side * ocCollarHX, 0.0f, 0.0f},
                            {0.0f, ocCollarHalfH, 0.0f},
                            4u, 1u, {2.0f, 0.5f}));
                }
            } else {
                // Central Skylight Oculus glowing *Kumiko* diffuser canopy (-Y normal):
                geometry::appendMeshTransformed(
                    screenBatch,
                    geometry::buildSubdividedPanel(
                        "skylight_oculus_diffuser",
                        {0.0f, ceilY - 0.19f, cz},
                        {1.80f, 0.0f, 0.0f},
                        {0.0f, 0.0f, 2.60f},
                        4u, 6u, {2.0f, 3.0f}));
            }

            // Longitudinal ceiling luminaire cassettes flanking the oculus (`Ceiling` sightline):
            for (float side : {-1.0f, 1.0f}) {
                geometry::appendMeshTransformed(
                    screenBatch,
                    geometry::buildSubdividedPanel(
                        "ceiling_luminaire_cassette",
                        {side * (0.5f * (deckHX + hallHX)), ceilY - 0.06f, cz},
                        {0.48f, 0.0f, 0.0f},
                        {0.0f, 0.0f, hallHZ - 1.2f},
                        2u, 8u, {1.0f, static_cast<float>(bays)}));
            }

            // +Z Entrance Bulkhead backlit *Kumiko* transom & twin sliding portal screens (`Rear` sightline):
            const float rearScreenZ = cz + hallHZ - 0.10f;
            geometry::appendMeshTransformed(
                screenBatch,
                geometry::buildSubdividedPanel(
                    "rear_portal_transom",
                    {0.0f, 0.5f * ((deckY + 3.38f) + (ceilY - 0.88f)), rearScreenZ},
                    {-2.05f, 0.0f, 0.0f},
                    {0.0f, 0.5f * ((ceilY - 0.88f) - (deckY + 3.38f)), 0.0f},
                    4u, 2u, {2.5f, 1.0f}));
            for (float side : {-1.0f, 1.0f}) {
                geometry::appendMeshTransformed(
                    screenBatch,
                    geometry::buildSubdividedPanel(
                        "rear_sliding_fusuma_panel",
                        {side * 1.02f, deckY + 1.58f, rearScreenZ},
                        {-0.92f, 0.0f, 0.0f},
                        {0.0f, 1.48f, 0.0f},
                        3u, 4u, {1.0f, 1.5f}));
            }
        }

        surfaces::bakeSculpturalVertexLighting(
            screenBatch, rig, tier, SemanticMaterialRole::ArchitecturalBackdrop);
        const auto screenIdx = compiler.addMesh(std::move(screenBatch));
        compiler.addObject("kumiko_screens", screenIdx, materials.kumikoScreen, math::mat4(1.0f), false);
    }

    // 5. Ceremonial Torii / Sanctuary Portal Gate (-Z) + L3 Living Bio-Circuit Relief Conduits:
    {
        const float gateZ = params.enclosedSanctuaryDetail
            ? (cz - hallHZ + 1.55f)
            : (cz - deckHZ - 0.65f);
        const float gateHalfSpan = std::min(2.35f, deckHX * 0.62f);
        const float gateTopY = deckY + std::min(3.55f, params.ceilingHeight * 0.80f);
        const float postHalfH = 0.5f * (gateTopY - gardenY);

        scene::MeshData toriiMesh{};
        toriiMesh.name = "sanctuary_torii_portal";
        // Twin vermilion/obsidian lacquered Torii pillars:
        for (float side : {-1.0f, 1.0f}) {
            geometry::appendMeshTransformed(
                toriiMesh,
                geometry::buildArchitecturalBox(
                    "torii_post",
                    {0.15f, postHalfH, 0.15f},
                    {side * gateHalfSpan, gardenY + postHalfH, gateZ},
                    0.7f));
        }
        // Lower *Nuki* tie-beam & sweeping upper *Kasagi* lintel:
        geometry::appendMeshTransformed(
            toriiMesh,
            geometry::buildArchitecturalBox(
                "torii_nuki",
                {gateHalfSpan + 0.38f, 0.10f, 0.12f},
                {0.0f, gateTopY - 0.52f, gateZ},
                0.7f));
        geometry::appendMeshTransformed(
            toriiMesh,
            geometry::buildArchitecturalBox(
                "torii_kasagi",
                {gateHalfSpan + 0.68f, 0.14f, 0.20f},
                {0.0f, gateTopY, gateZ},
                0.7f));

        if (params.enclosedSanctuaryDetail && !params.openFrontHangarPortal) {
            // Framed octagonal moon-window bezel behind the Torii gate on the -Z shrine wall:
            const float bezelZ = cz - hallHZ + 0.12f;
            const float bezelCenterY = deckY + 2.15f;
            const float bezelRadius = 1.68f;
            const auto barProto = geometry::buildArchitecturalBox(
                "moon_window_segment", {0.72f, 0.08f, 0.08f}, {0.0f, 0.0f, 0.0f}, 0.7f);
            for (int seg = 0; seg < 8; ++seg) {
                const float ang = static_cast<float>(seg) * (std::numbers::pi_v<float> * 0.25f);
                math::mat4 segXf = glm::translate(
                    math::mat4(1.0f),
                    {bezelRadius * std::cos(ang), bezelCenterY + bezelRadius * std::sin(ang), bezelZ});
                segXf = glm::rotate(segXf, ang + std::numbers::pi_v<float> * 0.5f, math::vec3(0.0f, 0.0f, 1.0f));
                geometry::appendMeshTransformed(toriiMesh, barProto, segXf);
            }
        }

        surfaces::bakeSculpturalVertexLighting(
            toriiMesh, rig, tier, SemanticMaterialRole::HeroCoatOrMetal);
        const auto toriiIdx = compiler.addMesh(std::move(toriiMesh));
        compiler.addObject("sanctuary_torii_gate", toriiIdx, materials.heroLacquerTorii);

        // L3 Living Mandala Circuit / Mycelium Energy Seals (-Z Shrine, +Z Entrance & Upper Side Bays):
        if (materials.hasLivingConduits && params.circuitReliefAmount > 0.05f) {
            patterns::CircuitRouterParams mandalaParams{};
            mandalaParams.domainMin = {-1.65f, -1.65f};
            mandalaParams.domainMax = { 1.65f,  1.65f};
            mandalaParams.symmetry = patterns::CircuitSymmetryMode::MandalaD4;
            mandalaParams.busBundleCount = static_cast<std::uint32_t>(std::lround(4.0f + 4.0f * rho));
            mandalaParams.lanesPerBundle = 2u;
            mandalaParams.activeFraction = std::clamp(0.4f + 0.5f * rho, 0.25f, 1.0f);
            mandalaParams.traceRadius = 0.016f;
            mandalaParams.viaOuterRadius = 0.042f;
            const auto mandalaGraph = patterns::generateCircuitPattern(
                mandalaParams, seed.child("altar_mandala"));

            geometry::GraphExtrudeParams ext{};
            ext.name = "altar_mandala_conduits";
            ext.extrusionNormal = {0.0f, 0.0f, 1.0f};
            ext.extrusionDepth = 0.022f;
            ext.stampNormalizedArcLengthInUvY = true;
            auto mandalaMesh = geometry::extrudePatternGraphRelief(mandalaGraph, ext);
            const auto mandalaIdx = compiler.addMesh(std::move(mandalaMesh), /*partitionIntoChunks=*/false);

            const float sealZ = params.openFrontHangarPortal ? gateZ : (cz - hallHZ + 0.04f);
            const math::mat4 sealXf = glm::translate(
                math::mat4(1.0f), {0.0f, deckY + 2.15f, sealZ});
            compiler.addLivingObject(
                "altar_living_mandala",
                mandalaIdx,
                materials.livingConduitBank.materialForBucket(0u),
                materials.livingConduitBank.channelForBucket(0u),
                sealXf);

            if (params.enclosedSanctuaryDetail) {
                // +Z Entrance Portal D2 Circuit Seal above the sliding portal lintel (`Rear` view):
                math::mat4 rearSealXf = glm::translate(
                    math::mat4(1.0f), {0.0f, deckY + 2.10f, cz + hallHZ - 0.06f});
                rearSealXf = glm::rotate(rearSealXf, std::numbers::pi_v<float>, math::vec3(0.0f, 1.0f, 0.0f));
                rearSealXf = glm::scale(rearSealXf, math::vec3(0.68f, 0.68f, 1.0f));
                compiler.addLivingObject(
                    "rear_portal_living_seal",
                    mandalaIdx,
                    materials.livingConduitBank.materialForBucket(2u),
                    materials.livingConduitBank.channelForBucket(2u),
                    rearSealXf);

                // Upper-Bay 45-deg Swept L3 Bio-Circuit Friezes along Left & Right Walls
                // (`y in [2.30, 3.65]` — centered right in the `Emission` diagnostic sightline!):
                patterns::CircuitRouterParams bayFriezeParams{};
                bayFriezeParams.domainMin = {-0.38f * baySpanZ, -0.58f};
                bayFriezeParams.domainMax = { 0.38f * baySpanZ,  0.58f};
                bayFriezeParams.symmetry = patterns::CircuitSymmetryMode::BilateralX;
                bayFriezeParams.busBundleCount = static_cast<std::uint32_t>(std::lround(3.0f + 3.0f * rho));
                bayFriezeParams.lanesPerBundle = 2u;
                bayFriezeParams.activeFraction = std::clamp(0.45f + 0.45f * rho, 0.30f, 1.0f);
                bayFriezeParams.traceRadius = 0.013f;
                bayFriezeParams.viaOuterRadius = 0.032f;
                const auto friezeGraph = patterns::generateCircuitPattern(
                    bayFriezeParams, seed.child("bay_upper_frieze"));

                geometry::TubeSweepParams friezeSweep{};
                friezeSweep.name = "bay_upper_circuit_conduit";
                friezeSweep.radialSegments = compiler.budget().splineRadialSegmentsTwig + 1u;
                friezeSweep.splineSubdivisions = 2u;
                friezeSweep.stampNormalizedArcLengthInUvY = true;
                auto friezeMesh = geometry::sweepPatternGraph(friezeGraph, friezeSweep);
                const auto friezeMeshIdx = compiler.addMesh(std::move(friezeMesh), /*partitionIntoChunks=*/false);

                std::vector<math::mat4> bucketTransforms[surfaces::LivingPhaseBank::kBucketCount];
                const float friezeCenterY = deckY + 2.95f;
                for (std::uint32_t b = 0; b < bays; ++b) {
                    const float zBay = (cz - hallHZ) + (static_cast<float>(b) + 0.5f) * baySpanZ;
                    const std::uint32_t bucket = (b + 1u) % static_cast<std::uint32_t>(surfaces::LivingPhaseBank::kBucketCount);

                    // Right wall (+X, facing -X into hall — directly framed by `Emission` camera!):
                    math::mat4 rightXf = glm::translate(math::mat4(1.0f), {hallHX - 0.08f, friezeCenterY, zBay});
                    rightXf = glm::rotate(rightXf, -std::numbers::pi_v<float> * 0.5f, math::vec3(0.0f, 1.0f, 0.0f));
                    bucketTransforms[bucket].push_back(rightXf);

                    // Left wall (-X, facing +X into hall):
                    math::mat4 leftXf = glm::translate(math::mat4(1.0f), {-hallHX + 0.08f, friezeCenterY, zBay});
                    leftXf = glm::rotate(leftXf, std::numbers::pi_v<float> * 0.5f, math::vec3(0.0f, 1.0f, 0.0f));
                    bucketTransforms[bucket].push_back(leftXf);
                }

                for (std::uint32_t bucket = 0; bucket < surfaces::LivingPhaseBank::kBucketCount; ++bucket) {
                    if (bucketTransforms[bucket].empty()) continue;
                    compiler.addLivingObject(
                        "bay_living_frieze_b" + std::to_string(bucket),
                        friezeMeshIdx,
                        materials.livingConduitBank.materialForBucket(bucket),
                        materials.livingConduitBank.channelForBucket(bucket),
                        math::mat4(1.0f),
                        std::move(bucketTransforms[bucket]));
                }
            }
        }
    }

    return out;
}

} // namespace mgfx::procedural2B::environment

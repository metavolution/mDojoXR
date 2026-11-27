#include "mgfx/procedural2B/worlds/ArchiveStylesDomains.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>

#include "mgfx/procedural2B/core/SeedTree.h"
#include "mgfx/procedural2B/geometry/InstancingPacker.h"
#include "mgfx/procedural2B/geometry/ReliefExtruder.h"
#include "mgfx/procedural2B/worlds/ArchiveStarfieldWall.h"
#include "mgfx/procedural2B/worlds/ArchiveWoodSurfaces.h"

namespace mgfx::procedural2B::worlds {
namespace {
constexpr float pi = std::numbers::pi_v<float>;

std::size_t share(std::size_t value, std::uint32_t percent) {
    return (value / 100u) * percent + ((value % 100u) * percent) / 100u;
}

// A domain gets a fixed fraction of every relevant construction limit. The
// coordinator separately admits the aggregate and certifies actual placement.
SceneCompiler compilerFor(const WorldPlan& plan, const DomainDescriptor& domain) {
    if (!domain.allowancePercent || domain.allowancePercent > 100u)
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "invalid archive domain allowance");
    auto b = plan.policy.budget;
    auto c = plan.policy.compiler;
    const auto p = domain.allowancePercent;
    b.maxTriangles = static_cast<std::uint32_t>(share(b.maxTriangles, p));
    b.maxDrawBatches = static_cast<std::uint32_t>(share(b.maxDrawBatches, p));
    b.maxTextureBytes = share(b.maxTextureBytes, p);
    c.maxUniqueTriangles = share(c.maxUniqueTriangles, p);
    c.maxVertices = share(c.maxVertices, p);
    c.maxGeometryBytes = share(c.maxGeometryBytes, p);
    c.maxInstances = share(c.maxInstances, p);
    c.maxObjects = share(c.maxObjects, p);
    c.maxMaterials = share(c.maxMaterials, p);
    return SceneCompiler("archive-v1/" + domain.id, plan.intent.seed, b, c);
}

scene::MaterialIndex mat(SceneCompiler& c, const char* name, math::vec3 color,
                         math::vec3 emission = math::vec3(0.0f)) {
    SemanticMaterialSpec s{};
    s.name = name;
    s.role = (glm::dot(emission, emission) > 0.0f)
        ? SemanticMaterialRole::LivingLuminaire
        : SemanticMaterialRole::PrimaryDielectric;
    s.baseColorFactor = math::vec4(color, 1.0f);
    s.roughnessFactor = 0.85f;
    s.emissiveFactor = emission;
    return c.addSemanticMaterial(s);
}

void addBox(scene::MeshData& dst, math::vec3 center, math::vec3 half,
            float yaw = 0.0f, bool timberUV = false) {
    auto box = geometry::buildArchitecturalBox("archive_box", half);
    if (timberUV) mapArchiveWoodBoxUV(box);
    auto xform = glm::translate(math::mat4(1.0f), center);
    xform = glm::rotate(xform, yaw, math::vec3(0, 1, 0));
    geometry::appendMeshTransformed(dst, box, xform);
}

void object(SceneCompiler& c, const char* name, scene::MeshData mesh, scene::MaterialIndex material) {
    const auto index = c.addMesh(std::move(mesh), false, false);
    c.addObject(name, index, material, math::mat4(1.0f), false);
}

void boxes(SceneCompiler& c, const char* name, scene::MaterialIndex material,
           math::vec3 center, math::vec3 half, bool timberUV = false) {
    scene::MeshData mesh;
    addBox(mesh, center, half, 0.0f, timberUV);
    object(c, name, std::move(mesh), material);
}

bool grove(WorldPreset p) { return p >= WorldPreset::ArchiveMistGrove && p <= WorldPreset::ArchiveLeafGrove; }

void floor(SceneCompiler& c, const WorldPlan& plan) {
    const auto p = plan.intent.preset;
    const float y = plan.layout.floorY, z = plan.layout.centerZ;
    const bool forest = grove(p), amber = p == WorldPreset::ArchiveAmberCircuit;
    const auto base = mat(c, "archive_floor", forest ? math::vec3(0.065f, 0.11f, 0.075f) :
        amber ? math::vec3(0.67f, 0.61f, 0.42f) : math::vec3(0.025f, 0.035f, 0.045f));
    // All coplanar decoration is recessed within the walkable-floor envelope.
    // The hall floor reaches its walls; the grove path overlaps the forest
    // banks slightly so neither composition leaves an unsupported seam.
    boxes(c, "court_walkable_floor", base, {0, y - 0.07f, z},
          {forest ? 4.9f : 7.0f, 0.05f, 10.0f});
    if (forest) {
        const auto path = mat(c, "archive_path", {0.16f, 0.135f, 0.095f});
        boxes(c, "court_walkable_floor", path, {0, y - 0.01f, z}, {1.35f, 0.01f, 9.8f});
        return;
    }
    const auto glow = mat(c, "archive_cyan_guides", {0.08f, 0.68f, 0.70f}, {0.06f, 0.8f, 0.85f});
    scene::MeshData lines;
    if (p == WorldPreset::ArchiveCyanGrid) {
        lines.vertices.reserve(13u * 7u * 6u * 24u);
        lines.indices.reserve(13u * 7u * 6u * 36u);
        // Six bounded bar segments per cell, recessed into the flat floor.
        constexpr float radius = 0.56f;
        for (int row = 0; row < 13; ++row) {
            const float zz = z - 8.4f + row * 1.4f;
            for (int col = 0; col < 7; ++col) {
                const float xx = -3.7f + col * 1.15f + (row % 2) * 0.57f;
                if (xx + radius > 4.4f) continue;
                for (int k = 0; k < 6; ++k) {
                    const float a = k * pi / 3.0f;
                    const float b = (k + 1) * pi / 3.0f;
                    const float x1 = xx + radius * std::cos(a), z1 = zz + radius * std::sin(a);
                    const float x2 = xx + radius * std::cos(b), z2 = zz + radius * std::sin(b);
                    addBox(lines, {(x1+x2)*0.5f, y-0.01f, (z1+z2)*0.5f},
                           {radius*0.5f, 0.01f, 0.025f}, -std::atan2(z2-z1, x2-x1));
                }
            }
        }
    } else if (amber) {
        boxes(c, "court_walkable_floor", glow, {0, y-0.01f, z}, {2.0f, 0.01f, 4.0f});
    } else {
        for (float x : {-3.9f, -3.3f, 3.3f, 3.9f})
            addBox(lines, {x, y-0.01f, z}, {0.035f, 0.01f, 9.5f});
        for (int i = 0; i < 9; ++i)
            addBox(lines, {0, y-0.01f, z-8.0f+i*2.0f}, {3.8f, 0.01f, 0.018f});
    }
    if (!lines.indices.empty()) object(c, "court_walkable_floor", std::move(lines), glow);
}

void setLighting(SceneCompiler& c, bool mist) {
    pbr::Atmosphere a{};
    a.horizonTint = mist ? math::vec3(0.64f, 0.58f, 0.39f) : math::vec3(0.25f, 0.31f, 0.30f);
    a.zenithTint = mist ? math::vec3(0.48f, 0.48f, 0.31f) : math::vec3(0.17f, 0.22f, 0.21f);
    a.groundTint = mist ? math::vec3(0.29f, 0.32f, 0.24f) : math::vec3(0.12f, 0.16f, 0.12f);
    a.worldRadiance = mist ? 0.95f : 0.72f;
    c.setAtmosphere(a);
    pbr::LightDescriptor sun{};
    sun.kind = pbr::LightKind::Directional;
    sun.positionOrDirection = {0.3f, -1.0f, -0.4f};
    sun.color = mist ? math::vec3(1.0f, 0.83f, 0.60f) : math::vec3(0.82f, 0.92f, 0.84f);
    sun.radiance = mist ? 1.0f : 0.8f;
    sun.isStatic = true;
    sun.label = "archive_key";
    c.addPunctualLight(sun);
}

void hall(SceneCompiler& c, const WorldPlan& plan) {
    const auto p = plan.intent.preset;
    const bool amber = p == WorldPreset::ArchiveAmberCircuit;
    const bool bright = p == WorldPreset::ArchiveCyanGrid;
    const float y = plan.layout.floorY, z = plan.layout.centerZ;
    const auto shell = mat(c, "archive_shell", amber ? math::vec3(0.32f, 0.14f, 0.055f) :
        bright ? math::vec3(0.58f, 0.60f, 0.62f) : math::vec3(0.28f, 0.30f, 0.32f));
    const auto frame = bright ? addArchiveWoodMaterial(c, plan.intent.seed, ArchiveWoodTone::DarkFrame) :
        mat(c, "archive_structural_frames", amber ? math::vec3(0.18f, 0.075f, 0.025f) : math::vec3(0.10f, 0.12f, 0.14f));
    const auto timber = bright ? addArchiveWoodMaterial(c, plan.intent.seed, ArchiveWoodTone::WarmPanel) : shell;
    const auto strip = mat(c, "archive_strip_light", bright ? math::vec3(0.95f, 0.77f, 0.52f) : math::vec3(0.07f, 0.65f, 0.68f),
        bright ? math::vec3(0.9f, 0.67f, 0.38f) : math::vec3(0.05f, 0.7f, 0.75f));
    // Individual walls and ceiling keep their own certified bounds.
    for (int side : {-1, 1}) {
        boxes(c, "archive_wall", bright ? frame : shell,
              {side*7.0f, y+2.75f, z}, {0.14f, 2.75f, 10.0f}, bright);
        if (bright) {
            // Recessed seams reveal the dark timber backing. Each plank gets
            // its own full grain tile rather than stretching it over 20 m.
            constexpr int plankCount = 36;
            c.checkMeshCapacity(plankCount * 24u, plankCount * 36u);
            scene::MeshData panels;
            panels.vertices.reserve(plankCount * 24u);
            panels.indices.reserve(plankCount * 36u);
            for (int plank = 0; plank < plankCount; ++plank) {
                const float zz = z - 9.45f + static_cast<float>(plank) * 0.54f;
                addBox(panels, {side*6.81f, y+2.75f, zz},
                       {0.055f, 2.55f, 0.262f}, 0.0f, true);
            }
            object(c, "archive_timber_planks", std::move(panels), timber);
        }
        scene::MeshData ribs;
        for (int bay = 0; bay < 7; ++bay) {
            const float zz = z-9.0f+bay*3.0f;
            addBox(ribs, {side*6.80f, y+2.7f, zz}, {0.10f, 2.7f, 0.08f}, 0.0f, bright);
            // Vertical/diagonal-looking modular truss bars stay out of the lane.
            addBox(ribs, {side*6.78f, y+4.6f, zz+0.7f}, {0.08f, 0.08f, 0.85f}, side*0.30f, bright);
        }
        if (bright)
            for (float h : {0.22f, 2.75f, 5.28f})
                addBox(ribs, {side*6.72f,y+h,z}, {0.07f,0.055f,9.85f}, 0.0f, true);
        object(c, "archive_side_ribs", std::move(ribs), frame);
        scene::MeshData bands;
        if (amber) {
            for (int bay = 0; bay < 12; ++bay) {
                const float zz = z-8.8f+bay*1.6f;
                addBox(bands, {side*6.82f,y+2.0f,zz}, {0.035f,0.025f,0.55f});
                addBox(bands, {side*6.82f,y+2.6f,zz+0.5f}, {0.035f,0.62f,0.025f});
                addBox(bands, {side*6.82f,y+3.2f,zz+0.85f}, {0.035f,0.025f,0.35f});
            }
        } else {
            for (float h : {1.2f, 2.3f})
                addBox(bands, {side*(bright ? 6.70f : 6.80f),y+h,z}, {0.025f,0.025f,9.2f});
        }
        object(c, "archive_wall_lights", std::move(bands), strip);
    }
    boxes(c, "archive_ceiling", shell, {0,y+5.7f,z}, {7.1f,0.13f,10.1f});
    if (bright) {
        // The whole opposite wall is a night-sky screen. Its opaque backing
        // remains fixed; separately admitted foreground layers alone move.
        const auto sky = mat(c, "archive_star_wall_backdrop", {0.001f,0.002f,0.006f},
                             {0.001f,0.002f,0.008f});
        boxes(c, "archive_end_wall", sky, {0,y+2.83f,z-10.0f}, {7.0f,2.83f,0.12f});
        scene::MeshData surround;
        for (int side : {-1,1})
            addBox(surround, {side*6.94f,y+2.75f,z-9.81f}, {0.06f,2.75f,0.07f}, 0.0f, true);
        for (float h : {0.06f,5.52f})
            addBox(surround, {0,y+h,z-9.81f}, {6.94f,0.06f,0.07f}, 0.0f, true);
        object(c, "archive_star_wall_timber_surround", std::move(surround), frame);
    } else {
        boxes(c, "archive_end_wall", shell, {0,y+2.75f,z-10.0f}, {7.0f,2.75f,0.12f});
    }
    scene::MeshData ceilingLights;
    for (float x : {-4.8f,-2.4f,0.0f,2.4f,4.8f})
        addBox(ceilingLights, {x,y+5.52f,z}, {0.035f,0.025f,9.5f});
    object(c, "archive_ceiling_lights", std::move(ceilingLights), strip);
    if (p == WorldPreset::ArchiveOrbitalNight) {
        const auto stars = mat(c, "archive_stars", {0.75f,0.85f,0.95f}, {0.5f,0.65f,0.8f});
        auto rng = SeedTree(plan.intent.seed).child("archive-stars-v1").stream();
        scene::MeshData points;
        for (int i=0; i<46; ++i) {
            const float x=rng.range(-6.5f,6.5f), zz=z+rng.range(-9.0f,9.0f);
            addBox(points, {x,y+5.48f,zz}, {0.025f,0.015f,0.025f});
        }
        object(c, "archive_star_specks", std::move(points), stars);
    }
}

scene::MeshData crownPrototype(ArchiveCrownStyle style, const SeedTree& seed) {
    scene::MeshData out;
    if (style == ArchiveCrownStyle::BroadRounded) {
        // Three overlapping broad, gently faceted crown masses per tree.
        for (int i=0; i<3; ++i) {
            auto blob = geometry::buildZenBoulderMesh("broad_crown", {1.05f,0.78f,1.0f}, 8, 12, seed.indexed("broad", i));
            geometry::appendMeshTransformed(out, blob,
                glm::translate(math::mat4(1.0f), math::vec3((i-1)*0.40f, 0, (i%2)*0.30f)));
        }
    } else if (style == ArchiveCrownStyle::FacetedClusters) {
        // Many separate low-poly volumes produce a segmented rounded outline.
        for (int i=0; i<9; ++i) {
            const float angle = i * 2.0f*pi/8.0f;
            auto blob = geometry::buildZenBoulderMesh("faceted_crown", {0.58f,0.58f,0.56f}, 4, 7, seed.indexed("facet", i));
            const math::vec3 pos = i == 8 ? math::vec3(0,0.55f,0) : math::vec3(0.64f*std::cos(angle),0.12f,0.64f*std::sin(angle));
            geometry::appendMeshTransformed(out, blob, glm::translate(math::mat4(1.0f), pos));
        }
    } else {
        // A rotated square becomes a pointed diamond when scaled on its local
        // axes. Thin closed prisms remain opaque, and separate pitch and yaw
        // keep the leaf silhouettes visible from the ground and from the side.
        out.vertices.reserve(72u * 24u);
        out.indices.reserve(72u * 36u);
        auto rng = seed.child("flat-leaves-v1").stream();
        const auto leaf = geometry::buildArchitecturalBox("diamond_leaf", {1.0f, 0.012f, 1.0f});
        for (int i=0; i<72; ++i) {
            const float angle = rng.range(0.0f, 2.0f*pi);
            const float r = rng.range(0.15f, 1.22f);
            auto transform = glm::translate(math::mat4(1.0f),
                {r*std::cos(angle), rng.range(0.05f,1.25f), r*std::sin(angle)});
            transform = glm::rotate(transform, rng.range(0.0f,2.0f*pi), math::vec3(0,1,0));
            transform = glm::rotate(transform, rng.range(-0.70f,0.70f), math::vec3(1,0,0));
            transform = glm::scale(transform, math::vec3(0.28f,1.0f,0.10f));
            transform = glm::rotate(transform, pi*0.25f, math::vec3(0,1,0));
            geometry::appendMeshTransformed(out, leaf, transform);
        }
    }
    return out;
}

void forestArchitecture(SceneCompiler& c, const WorldPlan& plan) {
    const auto p = plan.intent.preset;
    const float y=plan.layout.floorY, z=plan.layout.centerZ;
    const bool mist = p == WorldPreset::ArchiveMistGrove;
    const auto crownStyle = mist ? ArchiveCrownStyle::BroadRounded :
        p == WorldPreset::ArchiveDeepGrove ? ArchiveCrownStyle::FacetedClusters : ArchiveCrownStyle::AngularLeaves;
    const auto bark = mat(c, "archive_tree_bark", {0.16f,0.115f,0.065f});
    const auto foliage = mat(c, "archive_tree_crown", mist ? math::vec3(0.30f,0.39f,0.20f) : math::vec3(0.055f,0.22f,0.075f));
    const auto earth = mat(c, "archive_forest_earth", mist ? math::vec3(0.29f,0.36f,0.25f) : math::vec3(0.035f,0.10f,0.047f));
    for (int side : {-1,1})
        boxes(c, "archive_forest_banks", earth, {side*7.0f,y-0.12f,z}, {2.25f,0.09f,10.0f});
    const auto trunkMesh = c.addMesh(geometry::buildArchitecturalBox("trunk", {0.18f,1.8f,0.18f}), false, false);
    const SeedTree seeds(plan.intent.seed);
    const auto crownMesh = c.addMesh(crownPrototype(crownStyle, seeds.child("archive-crown-prototype-v1")), false, false);
    std::vector<math::mat4> trunks, crowns;
    for (int side : {-1,1}) for (int i=0; i<7; ++i) {
        auto rng = seeds.indexed("archive-tree", static_cast<std::uint32_t>((side+1)*4+i)).stream();
        const float x = side*(6.7f+rng.range(0.0f,0.45f));
        const float zz = z-9.1f+i*3.0f+rng.range(-0.3f,0.3f);
        trunks.push_back(glm::translate(math::mat4(1.0f), {x,y+1.8f,zz}));
        auto transform = glm::translate(math::mat4(1.0f), {x,y+3.6f,zz});
        transform = glm::rotate(transform,rng.range(0.0f,2*pi),math::vec3(0,1,0));
        crowns.push_back(transform);
    }
    c.addInstancedObject("archive_tree_trunks", trunkMesh, bark, std::move(trunks), {}, false);
    if (crownStyle == ArchiveCrownStyle::AngularLeaves) {
        scene::MeshData branches;
        // Four restrained forked limbs, shared by every leaf-grove tree.
        const auto limb = geometry::buildArchitecturalBox("leaf_tree_limb", {0.055f,0.65f,0.055f});
        for (int i=0; i<4; ++i) {
            auto t = glm::rotate(math::mat4(1.0f), i*pi*0.5f, math::vec3(0,1,0));
            t = glm::rotate(t, 0.64f, math::vec3(0,0,1));
            t = glm::translate(t, math::vec3(0,0.55f,0));
            geometry::appendMeshTransformed(branches, limb, t);
        }
        const auto branchMesh = c.addMesh(std::move(branches), false, false);
        c.addInstancedObject("archive_tree_branches", branchMesh, bark, crowns, {}, false);
    }
    c.addInstancedObject("archive_tree_crowns", crownMesh, foliage, std::move(crowns), {}, false);
}

void garden(SceneCompiler& c, const WorldPlan& plan) {
    const auto p=plan.intent.preset;
    const bool forest=grove(p), amber=p==WorldPreset::ArchiveAmberCircuit;
    if ((!forest && !amber) || plan.intent.density <= 0.0f || plan.intent.botany <= 0.0f) return;
    const float y=plan.layout.floorY, z=plan.layout.centerZ;
    const SeedTree seeds(plan.intent.seed);
    const auto stone = mat(c,"archive_moss_stone", forest ? math::vec3(0.18f,0.30f,0.16f) : math::vec3(0.25f,0.29f,0.27f));
    const auto leaf = mat(c,"archive_garden_leaf", {0.08f,0.32f,0.13f});
    const bool mist = p==WorldPreset::ArchiveMistGrove;
    const auto flower = mat(c,"archive_garden_flower", mist ? math::vec3(0.95f,0.93f,0.84f) : math::vec3(0.77f,0.30f,0.52f));
    const auto flowerAccent = mat(c,"archive_garden_flower_accent", mist ? math::vec3(0.92f,0.76f,0.78f) : math::vec3(0.45f,0.48f,0.84f));
    const auto flowerGold = mat(c,"archive_garden_flower_gold", mist ? math::vec3(0.92f,0.89f,0.68f) : math::vec3(0.86f,0.72f,0.22f));
    const auto rockMesh = c.addMesh(geometry::buildZenBoulderMesh("archive_rock", {0.35f,0.26f,0.30f}, 4, 7, seeds.child("archive-rock")), false, false);
    scene::MeshData plant;
    addBox(plant,{0,0.18f,0},{0.025f,0.18f,0.025f});
    addBox(plant,{0.09f,0.20f,0},{0.17f,0.025f,0.045f},0.5f);
    addBox(plant,{-0.08f,0.27f,0},{0.16f,0.025f,0.045f},-0.7f);
    addBox(plant,{0,0.35f,0},{0.20f,0.035f,0.06f},1.2f);
    const auto plantMesh=c.addMesh(std::move(plant),false,false);
    scene::MeshData blossom;
    addBox(blossom,{0,0.40f,0},{0.10f,0.035f,0.10f},0.4f);
    const auto flowerMesh=c.addMesh(std::move(blossom),false,false);
    std::vector<math::mat4> rocks, plants, flowers[3];
    const int count = std::clamp(static_cast<int>(std::ceil(5.0f*plan.intent.density*plan.intent.botany)), 1, 10);
    for (int side : {-1,1}) for (int i=0; i<count; ++i) {
        auto rng=seeds.indexed("archive-garden",static_cast<std::uint32_t>((side+1)*8+i)).stream();
        const float x=side*(5.35f+rng.range(0.0f,0.45f));
        const float zz=z-8.1f+((i*3)%10)*1.8f;
        const auto pose=glm::translate(math::mat4(1.0f),{x,y,zz});
        rocks.push_back(pose);
        const auto plantPose=glm::translate(math::mat4(1.0f),{x+side*0.55f,y,zz+0.40f});
        plants.push_back(plantPose);
        flowers[(i + (side > 0 ? 1 : 0)) % 3].push_back(plantPose);
    }
    c.addInstancedObject("archive_stones",rockMesh,stone,std::move(rocks),{},false);
    c.addInstancedObject("archive_plants",plantMesh,leaf,plants,{},false);
    const scene::MaterialIndex flowerMaterials[] = {flower, flowerAccent, flowerGold};
    for (int i=0; i<3; ++i)
        if (!flowers[i].empty())
            c.addInstancedObject("archive_flowers",flowerMesh,flowerMaterials[i],std::move(flowers[i]),{},false);
    if (amber) {
        // Small potted bonsai silhouettes keep the side bays legible.
        const auto trunk=mat(c,"archive_bonsai_trunk",{0.25f,0.13f,0.065f});
        const auto mesh=c.addMesh(geometry::buildArchitecturalBox("bonsai_trunk",{0.07f,0.5f,0.07f}),false,false);
        const auto pad=c.addMesh(crownPrototype(ArchiveCrownStyle::BroadRounded,seeds.child("archive-bonsai")),false,false);
        const auto pots=c.addMesh(geometry::buildArchitecturalBox("bonsai_pot",{0.35f,0.15f,0.35f}),false,false);
        std::vector<math::mat4> stems, pads, planters;
        for (int side : {-1,1}) for (int i=0;i<3;++i) {
            float x=side*6.3f, zz=z-6.0f+i*6.0f;
            planters.push_back(glm::translate(math::mat4(1.0f),{x,y+0.15f,zz}));
            stems.push_back(glm::translate(math::mat4(1.0f),{x,y+0.55f,zz}));
            auto t=glm::translate(math::mat4(1.0f),{x,y+1.0f,zz});
            pads.push_back(glm::scale(t,{0.5f,0.35f,0.5f}));
        }
        c.addInstancedObject("archive_bonsai_stems",mesh,trunk,std::move(stems),{},false);
        c.addInstancedObject("archive_bonsai_crowns",pad,leaf,std::move(pads),{},false);
        c.addInstancedObject("archive_bonsai_planters",pots,stone,std::move(planters),{},false);
    }
}
} // namespace

CompiledWorld synthesizeArchiveStyleDomain(const WorldPlan& plan, const DomainDescriptor& domain) {
    if (!isArchiveStyle(plan.intent.preset))
        throw GenerationAdmissionError(AdmissionFailure::InvalidInput, "not an archive style");
    auto c=compilerFor(plan,domain);
    switch (domain.kind) {
    case DomainKind::Court: floor(c,plan); break;
    case DomainKind::Architecture:
        setLighting(c,plan.intent.preset==WorldPreset::ArchiveMistGrove);
        if (grove(plan.intent.preset)) forestArchitecture(c,plan); else hall(c,plan);
        break;
    case DomainKind::Garden: garden(c,plan); break;
    case DomainKind::Sky:
        return synthesizeArchiveStarfieldLayer(plan, domain);
    }
    return c.finalize(nullptr);
}
} // namespace mgfx::procedural2B::worlds

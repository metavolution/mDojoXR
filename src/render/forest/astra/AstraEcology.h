#pragma once

#include "render/forest/ForestEcologyScatter.h"

namespace mdojo::forest::astra {

// Deterministically shuffled stratified candidates cover the whole domain even
// when a layer hits its cap. This avoids a row-major budget filling only the far
// forest. Minimum-distance rejection is bounded by candidates * admitted cap.
template<class Accept>
inline void visitCandidates(std::uint32_t seed, unsigned edge,
                            const ForestScatterConfig& cfg, Accept&& accept) {
    const unsigned count = edge * edge;
    std::vector<unsigned> order(count);
    for (unsigned i = 0; i < count; ++i) order[i] = i;
    for (unsigned i = count - 1; i > 0; --i) {
        std::swap(order[i], order[hashU32(seed + i) % (i + 1)]);
    }
    for (unsigned id : order) {
        const auto s = hashU32(seed ^ (id * 7919u));
        const float x = cfg.minX + (id % edge + hash01(s)) / edge * (cfg.maxX - cfg.minX);
        const float z = cfg.minZ + (id / edge + hash01(s ^ 0x721fu)) / edge * (cfg.maxZ - cfg.minZ);
        if (!accept(x, z, s)) break;
    }
}

inline ForestEcologyScatterResult generateEcology(ForestWorldField& field,
                                                   const ForestScatterConfig& cfg) {
    ForestEcologyScatterResult out;
    field.clearInfluences();
    auto scatter = [&](ForestSpeciesKind kind, auto& instances, unsigned cap,
                       unsigned grid, float spacing, auto&& density, auto&& scale) {
        instances.reserve(cap);
        visitCandidates(cfg.seed + static_cast<unsigned>(kind) * 15013u, grid, cfg,
            [&](float x, float z, std::uint32_t seed) {
                if (instances.size() >= cap) return false;
                const auto c = field.sampleCell(x, z);
                if (c.playClearanceMask < 0.65f || c.pathMask < 0.65f || c.slope > 0.7f)
                    return true;
                if (hash01(seed ^ 0x482au) > density(c)) return true;
                if (!detail::passesMinDistanceXZ(instances, x, z, spacing)) return true;
                ForestScatterInstance i;
                i.kind = kind; i.position = c.position; i.groundNormal = c.normal;
                i.seed = seed; i.variantId = seed % 3u;
                i.rotationY = hash01(seed ^ 13u) * 6.2831853f;
                i.scale = scale(c, seed); i.moisture = c.moisture; i.clearing = c.clearing;
                i.spectralPhase = hash01(seed ^ 0x91a3u);
                if (kind == ForestSpeciesKind::Tree) {
                    i.position.y -= 0.12f;
                    field.addCanopyCrown({x,z}, 2.5f * i.scale.x, 0.82f);
                } else if (kind == ForestSpeciesKind::Boulder) {
                    i.position.y -= i.scale.y * 0.22f;
                    field.addBoulderInfluence({x,z}, i.scale.x * 1.3f);
                }
                instances.push_back(i);
                return true;
            });
    };
    scatter(ForestSpeciesKind::Tree, out.trees, cfg.maxTrees, 24, 2.35f,
        [](const auto& c) { return c.clearing < 0.68f && c.pathDistance > 3.0f ?
            0.7f * (1.0f - c.clearing) : 0.0f; },
        [](const auto&, auto s) { return mgfx::math::vec3(0.8f + 0.35f*hash01(s),
            0.90f + 0.45f*hash01(s+1), 0.8f + 0.35f*hash01(s)); });
    scatter(ForestSpeciesKind::Boulder, out.boulders, cfg.maxBoulders, 30, 2.0f,
        [&](const auto& c) {
            if (c.pathDistance < 2.1f || (c.position.z > -4 && std::fabs(c.position.x) < 3)) return 0.0f;
            if (!detail::passesMinDistanceXZ(out.trees,c.position.x,c.position.z,1.2f)) return 0.0f;
            return 0.7f * std::exp(-std::pow((c.pathDistance-3.6f)/2.6f,2.0f)); },
        [](const auto&, auto s) { const float r=0.85f+0.65f*hash01(s);
            return mgfx::math::vec3(r, r*(0.60f+0.22f*hash01(s+1)), r*0.9f); });
    auto groundAvailable = [&](const auto& c) {
        for (const auto& b : out.boulders) {
            const auto d = mgfx::math::vec2(c.position.x-b.position.x,c.position.z-b.position.z);
            if (glm::dot(d,d) < b.scale.x*b.scale.x*0.85f) return false;
        }
        return detail::passesMinDistanceXZ(out.trees,c.position.x,c.position.z,0.5f);
    };
    // Actual tree stamps have already reduced openness; rocks add moist niches.
    scatter(ForestSpeciesKind::Fern,out.ferns,cfg.maxFerns,60,0.48f,
        [&](const auto& c) { return groundAvailable(c) ?
            c.moisture*(0.25f+0.65f*c.canopyShade+0.35f*c.boulderProximity) : 0.0f; },
        [](const auto&,auto s) { return mgfx::math::vec3(0.65f+0.65f*hash01(s)); });
    scatter(ForestSpeciesKind::Grass,out.grass,cfg.maxGrassClusters,90,0.21f,
        [&](const auto& c) { return groundAvailable(c) ?
            0.85f*c.moisture*(0.25f+0.75f*c.openness) : 0.0f; },
        [](const auto&,auto s) { return mgfx::math::vec3(0.55f+0.65f*hash01(s)); });
    scatter(ForestSpeciesKind::Flower,out.flowers,cfg.flowerColonies*cfg.flowersPerColony,70,0.28f,
        [&](const auto& c) { return groundAvailable(c) && c.position.z < -1.8f ?
            0.7f*c.openness*std::exp(-std::pow((c.pathDistance-1.8f)/0.85f,2.0f)) : 0.0f; },
        [](const auto&,auto s) { return mgfx::math::vec3(0.7f+0.35f*hash01(s)); });
    // A restrained static irradiance approximation, no per-flower real lights.
    for (const auto& f : out.flowers)
        out.bounceField.addEmitter({f.position+mgfx::math::vec3(0,0.35f*f.scale.y,0),
            evalFlowerSpectralColor(f.spectralPhase,0.35f),0.035f,0.65f});
    return out;
}

} // namespace mdojo::forest::astra

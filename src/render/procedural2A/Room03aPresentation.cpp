#include "render/procedural2A/Room03aPresentation.h"
#include "render/procedural2A/Room03aRecipes.h"
#include "mgfx/Engine.h"
#include <cstdio>
#include <stdexcept>
namespace mdojo {
namespace {
mgfx::proc2a::CompiledEnvironment build(std::string_view uri) {
    auto recipe=room03aRecipe(uri);
    auto compiled=mgfx::proc2a::compile(recipe,mgfx::proc2a::limitsFor(recipe.quality));
    if(!compiled)throw std::invalid_argument("Room03a compile rejected: "+compiled.error().message);
    return std::move(*compiled);
}
}
Room03aPresentation::Room03aPresentation(mgfx::Engine&engine,std::string_view uri,const mgfx::scene::SceneHandle&sharedFloor) {
    auto candidate=build(uri);
    m_report=std::move(candidate.report);m_animation=std::move(candidate.animation);
    // If either adopt fails, construction unwinds; enclosing generation never commits.
    candidate.statics.preferCompactRigidVertices = true;
    candidate.statics.preferDomainArrayCoalescing = true;
    m_static=engine.adopt(std::move(candidate.statics));
    m_dynamic=engine.adopt(std::move(candidate.dynamics));
    const auto replayItems=[](const mgfx::scene::SceneHandle&h) {
        if(h.failedTextureDecodes)throw std::runtime_error("Room03a texture adoption failed");
        std::uint32_t items=0;
        for(const auto&o:h.objects)if(!o.staticBatched||o.windSway||o.hasSkinning||o.translucent)
            throw std::runtime_error("Room03a requires immutable opaque native batches");
        for(const auto&b:h.staticOpaqueBatches) {
            if(b.windSway||!b.instanceCount||b.meshIndex>=h.meshes.size()||!h.meshes[b.meshIndex])
                throw std::runtime_error("Room03a invalid native batch");
            items+=static_cast<std::uint32_t>(std::max(std::size_t(1),b.chunkBounds.size()));
        }
        return items;
    };
    auto&f=m_facts;const auto&r=m_report;
    f.uri=std::string(uri);f.recipeSha256=r.recipeSha256;f.modulesSha256=r.modulesSha256;
    f.budgetSha256=r.budgetSha256;f.layoutSha256=r.layoutSha256;f.outputSha256=r.outputSha256;
    f.animationSha256=r.animationSha256;f.textureSha256=r.textureSha256;
    f.uniqueTriangles=r.uniqueTriangles;f.expandedTriangles=r.expandedTriangles;f.instances=r.instances;
    f.textureBytes=r.textureBytes;f.transientBytes=r.transientBytes;f.work=r.work;f.nodes=r.nodes;f.edges=r.edges;
    f.materials=r.materials;f.dynamicInstances=r.dynamicInstances;f.requestedFeatures=r.requestedFeatures;
    f.admittedFeatures=r.admittedFeatures;f.saturated=r.saturated;
    f.staticBatches=static_cast<std::uint32_t>(m_static.staticOpaqueBatches.size());
    f.dynamicBatches=static_cast<std::uint32_t>(m_dynamic.staticOpaqueBatches.size());
    const auto floorItems=replayItems(sharedFloor);
    if(!floorItems)throw std::runtime_error("Room03a shared training floor is empty");
    f.replayItems=replayItems(m_static)+replayItems(m_dynamic)+floorItems;
    f.replayItemLimit=mgfx::proc2a::limitsFor(room03aRecipe(uri).quality).drawCommands;
    if(f.replayItems>f.replayItemLimit)throw std::runtime_error("Room03a adopted replay budget exceeded");
    m_staticDraws.emplace(m_static,true);
    m_dynamicDraws.emplace(m_dynamic,true);
    std::printf("[room03a] exclusive cold phases ms: layout=%.3f pattern=%.3f geometry=%.3f surface=%.3f compile=%.3f\n",
        r.phaseMs[0],r.phaseMs[1],r.phaseMs[2],r.phaseMs[3],r.phaseMs[4]);
    std::printf("[room03a] outputSha256=%s recipeSha256=%s replayItems=%u/%u\n",
        f.outputSha256.c_str(),f.recipeSha256.c_str(),f.replayItems,f.replayItemLimit);
    std::printf("[room03a] adopted uri=%.*s recipe=%016llx modules=%016llx layout=%016llx output=%016llx triangles=%llu expanded=%llu instances=%llu mipBytes=%llu work=%llu generationMs=%.3f compileMs=%.3f\n",
        int(uri.size()),uri.data(),(unsigned long long)m_report.recipeHash,(unsigned long long)m_report.moduleHash,
        (unsigned long long)m_report.layoutHash,(unsigned long long)m_report.outputHash,(unsigned long long)m_report.uniqueTriangles,
        (unsigned long long)m_report.expandedTriangles,(unsigned long long)m_report.instances,(unsigned long long)m_report.textureBytes,
        (unsigned long long)m_report.work,m_report.generationMs,m_report.compileMs);
}
void Room03aPresentation::draw(mgfx::Drawable&draw,double t,const mgfx::math::mat4&world) const {
    draw.drawStaticScene(*m_staticDraws,world);
#if MGFX_PROC2A_ANIMATION
    const auto frame=m_animation.empty()?mgfx::proc2a::AnimationFrame{}:mgfx::proc2a::evaluate(m_animation.front(),t);
#else
    const mgfx::proc2a::AnimationFrame frame{};
#endif
    draw.drawStaticScene(*m_dynamicDraws,world,frame.tint,frame.emission);
}
} // namespace mdojo

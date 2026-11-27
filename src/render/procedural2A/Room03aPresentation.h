#pragma once
#include "mgfx/procedural2A/SceneCompiler.h"
#include "mgfx/scene/SceneHandle.h"
#include "mgfx/scene/StaticSceneDrawCache.h"
#include "mgfx/Drawable.h"
#include <string_view>
#include <optional>
#include "render/procedural2A/Room03aFacts.h"
namespace mgfx { class Engine; }
namespace mdojo {
// Owned by the existing private presentation generation. Caches borrow final
// handles and are declared last, so they die before their resources.
class Room03aPresentation {
public:
    Room03aPresentation(mgfx::Engine&,std::string_view uri,const mgfx::scene::SceneHandle& sharedFloor);
    Room03aPresentation(const Room03aPresentation&)=delete;
    Room03aPresentation& operator=(const Room03aPresentation&)=delete;
    void draw(mgfx::Drawable&,double seconds,const mgfx::math::mat4&) const;
    const mgfx::proc2a::Report& report() const noexcept {return m_report;}
    const Room03aFacts& facts() const noexcept {return m_facts;}
private:
    mgfx::scene::SceneHandle m_static,m_dynamic;
    mgfx::proc2a::Report m_report;
    Room03aFacts m_facts;
    std::vector<mgfx::proc2a::AnimationChannel> m_animation;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> m_staticDraws;
    mutable std::optional<mgfx::scene::StaticSceneDrawCache> m_dynamicDraws;
};
} // namespace mdojo

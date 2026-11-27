#pragma once
#include "VolcanicProducer.h"
#include "VolcanicMath.h"
#include "mgfx/vk/Instance.h"
#include <span>
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace epi_sculpt::volcanic {
// Room-local presentation observer, with no GPU owner, clock or admission role.
// Sample indices are stable within the compiled recipe. Colors are never cached:
// a new accepted thermal observation must reach the renderer immediately.
class Instances {
public:
    Instances() : geometry_(VA_SITES * VA_FLOW_PER_SITE) {
        molten_.reserve(VA_SITES * VA_FLOW_PER_SITE);
        ejecta_.reserve(VA_SITES * VA_EJECTA_PER_SITE);
        ash_.reserve(VA_SITES * VA_ASH_PER_SITE);
        ashView_.reserve(VA_SITES * VA_ASH_PER_SITE);
    }

    // Call on future terrain-recipe replacement, even if sample positions agree.
    void invalidateGeometry() {
        for(auto& entry : geometry_) entry.valid = false;
    }

    void update(std::span<const Sample> samples) {
        if(samples.size() != VA_COUNT)
            throw std::invalid_argument("Volcanic instance publication size mismatch");
        molten_.clear();
        ejecta_.clear();
        ash_.clear();
        ashView_.clear();
        rebuilt_ = 0;
        for(std::size_t i = 0; i < samples.size(); ++i) {
            const auto& sample = samples[i];
            const auto local = i % VA_SITE_COUNT;
            if(local >= VA_FLOW_PER_SITE + VA_EJECTA_PER_SITE) {
                if(sample.positionRadius[3]>0 && sample.opacityReserved[0]>0) ash_.push_back(sample);
                continue;
            }
            const bool flow = local < VA_FLOW_PER_SITE;
            const float radius = sample.positionRadius[3];
            if(radius <= 0) continue;
            mgfx::vk::InstanceData instance;
            if(flow) {
                const auto site = i / VA_SITE_COUNT;
                auto& entry = geometry_[site * VA_FLOW_PER_SITE + local];
                if(!entry.valid || entry.positionRadius != sample.positionRadius) {
                    entry.model = flowModel(sample.positionRadius);
                    entry.positionRadius = sample.positionRadius;
                    entry.valid = true;
                    ++rebuilt_;
                }
                instance.model = entry.model;
            } else {
                instance.model = glm::translate(mgfx::math::mat4(1),
                    {sample.positionRadius[0], sample.positionRadius[1], sample.positionRadius[2]});
                instance.model = glm::scale(instance.model, mgfx::math::vec3(radius));
            }
            instance.baseColorTint = {sample.colorEmission[0], sample.colorEmission[1], sample.colorEmission[2], 1};
            instance.pbrOverride.w = sample.colorEmission[3];
            (flow ? molten_ : ejecta_).push_back(instance);
        }
    }

    std::span<const mgfx::vk::InstanceData> molten() const { return molten_; }
    std::span<const mgfx::vk::InstanceData> ejecta() const { return ejecta_; }
    // View-dependent observation only: may run while domain time is paused.
    // All puffs are parallel planes, so sorting center view depth is sufficient
    // for their mutual alpha order. Opaque terrain supplies depth occlusion.
    std::span<const mgfx::vk::InstanceData> ashForView(mgfx::math::vec3 eye, mgfx::math::vec3 direction) {
        using namespace mgfx;
        const float length=glm::length(direction);
        if(!std::isfinite(length) || length<1e-6f) throw std::invalid_argument("Invalid ash view direction");
        direction/=length;
        const auto upHint=std::abs(direction.y)>0.99f ? math::vec3(0,0,1) : math::vec3(0,1,0);
        const auto right=glm::normalize(glm::cross(direction,upHint));
        const auto up=glm::cross(right,direction);
        ashView_.clear();
        for(const auto& s:ash_) {
            vk::InstanceData v;
            const float r=s.positionRadius[3];
            v.model[0]=math::vec4(right*r,0);
            v.model[1]=math::vec4(up*r,0);
            v.model[2]=math::vec4(-direction,0);
            v.model[3]=math::vec4(s.positionRadius[0],s.positionRadius[1],s.positionRadius[2],1);
            v.baseColorTint={s.colorEmission[0],s.colorEmission[1],s.colorEmission[2],s.opacityReserved[0]};
            ashView_.push_back(v);
        }
        std::sort(ashView_.begin(),ashView_.end(),[&](const auto& a,const auto& b) {
            return glm::dot(math::vec3(a.model[3])-eye,direction) > glm::dot(math::vec3(b.model[3])-eye,direction);
        });
        return ashView_;
    }
    std::size_t ashCount() const { return ash_.size(); }
    std::size_t rebuiltGeometry() const { return rebuilt_; }

private:
    struct Geometry {
        std::array<float,4> positionRadius{};
        mgfx::math::mat4 model{1};
        bool valid = false;
    };
    static mgfx::math::mat4 flowModel(const std::array<float,4>& p) {
        using namespace mgfx;
        const float x = p[0], z = p[2], r = p[3];
        auto model = glm::translate(math::mat4(1), {x, p[1], z});
        // Tangent columns preserve XZ coverage on steep crater slopes.
        const float dx = (va_surface(x+0.15f,z)-va_surface(x-0.15f,z))/0.3f;
        const float dz = (va_surface(x,z+0.15f)-va_surface(x,z-0.15f))/0.3f;
        model[0] = math::vec4(r,dx*r,0,0);
        model[1] = math::vec4(glm::normalize(math::vec3(-dx,1,-dz))*0.16f,0);
        model[2] = math::vec4(0,dz*r,r,0);
        return model;
    }
    std::vector<Geometry> geometry_;
    std::vector<mgfx::vk::InstanceData> molten_, ejecta_;
    std::vector<Sample> ash_;
    std::vector<mgfx::vk::InstanceData> ashView_;
    std::size_t rebuilt_ = 0;
};
}

#include "../src/GardenStones.h"
#include "mgfx/procedural2A/Garden.h"
#include <iostream>
#include <set>
#include <stdexcept>
using namespace mgfx::proc2a;
int main() {
    try {
        WorkBudget stoneBudget{limitsFor(Quality::High)};
        const auto rock=stone(seed(42,"garden-stone"),{.65f,.45f,.52f},Quality::High,stoneBudget);
        std::set<int> heights,positions,counts;
        for(auto species:{PlantKind::BroadleafBonsai,PlantKind::PineBonsai,PlantKind::LeafyBush,PlantKind::FlowerCluster}) {
            WorkBudget plantBudget{limitsFor(Quality::High)};
            const auto p=plant(species,seed(42,"plant-prototype",static_cast<Id>(species)),Quality::High,plantBudget);
            for(unsigned n=0;n<24;++n) {
                const Id id=seed(42,"room03s2-garden-slot",n);
                const float yaw=unit(seed(id,"orientation"))*6.2831853f;
                WorkBudget a{limitsFor(Quality::High)},b{limitsFor(Quality::High)};
                const auto group=detail::gardenStones(id,rock,p.stem,yaw,a);
                const auto repeat=detail::gardenStones(id,rock,p.stem,yaw,b);
                if(group.count<1 || group.count>3 || group.count!=repeat.count)
                    throw std::runtime_error("invalid or nondeterministic stone count");
                counts.insert(group.count);
                for(unsigned i=0;i<group.count;++i) {
                    if(group.transforms[i]!=repeat.transforms[i])throw std::runtime_error("stone transform must repeat");
                    const auto bounds=transformed(rock.bounds,group.transforms[i]);
                    if(bounds.min.x<-.676f || bounds.max.x>.676f || bounds.min.z<-.676f ||
                       bounds.max.z>.676f || std::abs(bounds.min.y-.0025f)>1e-5f)
                        throw std::runtime_error("stone must rest on sand inside bed");
                    for(unsigned j=0;j<i;++j)
                        if(overlaps(bounds,transformed(rock.bounds,group.transforms[j])))
                            throw std::runtime_error("stones must not overlap");
                    const mat4 rotation=glm::rotate(mat4(1),yaw,vec3(0,1,0));
                    for(std::size_t t=0;t<p.stem.indices.size();t+=3) {
                        Box triangle{};
                        for(unsigned k=0;k<3;++k) {
                            const vec3 v(rotation*vec4(p.stem.vertices[p.stem.indices[t+k]].position,1));
                            if(k==0)triangle={v,v};
                            else {triangle.min=glm::min(triangle.min,v);triangle.max=glm::max(triangle.max,v);}
                        }
                        if(overlaps(bounds,triangle))throw std::runtime_error("stone intersects plant wood");
                    }
                    heights.insert(int((bounds.max.y-bounds.min.y)*100));
                    positions.insert(int(bounds.min.x*100));
                }
            }
        }
        if(heights.size()<5 || positions.size()<5 || counts.size()<2)
            throw std::runtime_error("stone layouts must vary across beds");
        for(Id master:{Id(42),Recipe{}.masterSeed}) {
            Recipe recipe;recipe.masterSeed=master;recipe.halfWidth=7.5f;
            recipe.halfDepth=10.5f;recipe.floorY=.6f;
            recipe.keepouts={{{-3,.6f,-6},{3,4.1f,3}}};
            std::vector<GardenSlot> slots;
            const std::array<PlantKind,4> kinds{PlantKind::BroadleafBonsai,PlantKind::PineBonsai,
                PlantKind::LeafyBush,PlantKind::FlowerCluster};
            for(unsigned bay=0;bay<6;++bay)for(unsigned side=0;side<2;++side) {
                const unsigned species=(bay+side*2)%4;
                const float extent=species>=2?1.65f:1.2f;
                const vec3 root((side?1.f:-1.f)*5.3f,.85f,-12.5f+(float(bay)+.5f)*3.5f);
                slots.push_back({seed(master,"room03s2-garden-slot",bay*2+side),root,
                    {root+vec3(-extent,-.25f,-extent),root+vec3(extent,3,extent)},
                    kinds[species],GardenStoneStyle::Varied});
            }
            const auto limits=limitsFor(recipe.quality);
            const auto garden=generateGarden(recipe,slots,limits);
            if(!garden)throw std::runtime_error(garden.error().message);
            if(garden->report.work>limits.work || garden->placements.size()>128)
                throw std::runtime_error("composed garden must respect aggregate budgets");
            for(auto& slot:slots)slot.stoneStyle=GardenStoneStyle::Uniform;
            const auto uniform=generateGarden(recipe,slots,limits);
            if(!uniform)throw std::runtime_error(uniform.error().message);
            if(uniform->report.layoutHash==garden->report.layoutHash)
                throw std::runtime_error("stone style must bind layout identity");
        }
        WorkBudget exhausted{limitsFor(Quality::High)};exhausted.limits.work=0;
        bool rejected=false;
        try {(void)detail::gardenStones(42,rock,rock,0,exhausted);}
        catch(const Failure& f){rejected=f.error.code==ErrorCode::Budget;}
        if(!rejected)throw std::runtime_error("stone layout must respect work budget");
        std::cout<<"garden stones: variation, repeatability, grounding, bed bounds, separation and budgets pass\n";
    } catch(const Failure& f){std::cerr<<f.error.message<<'\n';return 1;}
      catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

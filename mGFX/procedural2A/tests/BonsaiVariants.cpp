#include "mgfx/procedural2A/Geometry.h"
#include <algorithm>
#include <iostream>
#include <stdexcept>
using namespace mgfx::proc2a;
int main() {
    try {
        for(auto kind:{PlantKind::PineBonsai,PlantKind::BroadleafBonsai})
        for(auto quality:{Quality::Low,Quality::Med,Quality::High}) {
            for(Id seedValue:{Id(0),Id(42),Id(98765)}) {
                WorkBudget a{limitsFor(quality)},b{limitsFor(quality)};
                const auto tree=plant(kind,seedValue,quality,a);
                const auto repeat=plant(kind,seedValue,quality,b);
                validate(tree.stem);validate(tree.leaves);
                if(!tree.flowers.indices.empty() || tree.leaves.indices.size()<1000 ||
                   tree.leaves.indices.size()!=repeat.leaves.indices.size())
                    throw std::runtime_error("bonsai must produce a repeatable canopy");
                for(std::size_t i=0;i<tree.leaves.vertices.size();++i)
                    if(tree.leaves.vertices[i].position!=repeat.leaves.vertices[i].position)
                        throw std::runtime_error("seeded foliage geometry changed");
                // Every yaw must fit a Room03s2 bay, leaving room for stone/sand.
                for(const auto* mesh:{&tree.stem,&tree.leaves})for(const auto& v:mesh->vertices)
                    if(glm::length(vec2(v.position.x,v.position.z))>1.2f ||
                       v.position.y<-.25f || v.position.y>3)
                        throw std::runtime_error("bonsai exceeds garden reservation");
                if((tree.stem.indices.size()+tree.leaves.indices.size())/3>12000)
                    throw std::runtime_error("bonsai exceeds prototype triangle allowance");
            }
        }
        for(auto kind:{PlantKind::PineBonsai,PlantKind::BroadleafBonsai}) {
            WorkBudget budget{limitsFor(Quality::High)};
            budget.limits.work=1;
            bool rejected=false;
            try {(void)plant(kind,42,Quality::High,budget);}
            catch(const Failure& f){rejected=f.error.code==ErrorCode::Budget;}
            if(!rejected)throw std::runtime_error("bonsai must respect work limits");
        }
        std::cout<<"bonsai variants: geometry, deterministic seeds, bay bounds and work limits pass\n";
    } catch(const Failure& f) {std::cerr<<f.error.message<<'\n';return 1;}
      catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}

#include "mgfx/procedural2A/Geometry.h"
#include <iostream>
#include <stdexcept>
using namespace mgfx::proc2a;
float radius(const Mesh& mesh) {
    float result=0;
    for(const auto& v:mesh.vertices)result=std::max(result,glm::length(vec2(v.position.x,v.position.z)));
    return result;
}
int main() {
    try {
        for(auto quality:{Quality::Low,Quality::Med,Quality::High})for(Id id:{Id(0),Id(42),Id(98765)}) {
            WorkBudget a{limitsFor(quality)},b{limitsFor(quality)},c{limitsFor(quality)};
            const auto old=plant(PlantKind::Fern,id,quality,a);
            const auto bush=plant(PlantKind::LeafyBush,id,quality,b);
            const auto repeat=plant(PlantKind::LeafyBush,id,quality,c);
            validate(bush.stem);validate(bush.leaves);
            if(radius(bush.stem)<1.95f*radius(old.stem) ||
               bush.stem.bounds.max.y<1.95f*old.stem.bounds.max.y ||
               bush.leaves.indices.size()<old.leaves.indices.size()*2 ||
               bush.stem.indices.size()<old.stem.indices.size()*2)
                throw std::runtime_error("bush must be twice as large with denser branches/leaves");
            if(bush.leaves.vertices.size()!=repeat.leaves.vertices.size() ||
               bush.leaves.indices!=repeat.leaves.indices)
                throw std::runtime_error("bush topology must be deterministic");
            for(std::size_t i=0;i<bush.leaves.vertices.size();++i)
                if(bush.leaves.vertices[i].position!=repeat.leaves.vertices[i].position)
                    throw std::runtime_error("bush foliage must be deterministic");
            for(const auto* mesh:{&bush.stem,&bush.leaves})for(const auto& v:mesh->vertices)
                if(glm::length(vec2(v.position.x,v.position.z))>1.65f ||
                   v.position.y<-.25f || v.position.y>3)
                    throw std::runtime_error("bush exceeds its enlarged garden reservation");
            if((bush.stem.indices.size()+bush.leaves.indices.size())/3>12000)
                throw std::runtime_error("bush triangle budget exceeded");
        }
        WorkBudget budget{limitsFor(Quality::High)};budget.limits.work=1;
        bool rejected=false;
        try {(void)plant(PlantKind::LeafyBush,42,Quality::High,budget);}
        catch(const Failure& f){rejected=f.error.code==ErrorCode::Budget;}
        if(!rejected)throw std::runtime_error("bush must respect work limits");
        std::cout<<"leafy-bush size, density, geometry, determinism, bounds and budget pass\n";
    } catch(const Failure& f) {std::cerr<<f.error.message<<'\n';return 1;}
      catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}

#include "mgfx/procedural2A/Geometry.h"
#include <iostream>
#include <stdexcept>
using namespace mgfx::proc2a;
int main() {
    try {
        for(auto quality:{Quality::Low,Quality::Med,Quality::High})for(Id id:{Id(0),Id(42),Id(98765)}) {
            WorkBudget a{limitsFor(quality)},b{limitsFor(quality)},c{limitsFor(quality)};
            const auto old=plant(PlantKind::Lotus,id,quality,a);
            const auto cluster=plant(PlantKind::FlowerCluster,id,quality,b);
            const auto repeat=plant(PlantKind::FlowerCluster,id,quality,c);
            if(cluster.stem.bounds.max.y<1.95f*old.stem.bounds.max.y ||
               cluster.stem.indices.size()<old.stem.indices.size()*10 ||
               cluster.flowers.indices.size()<old.flowers.indices.size()*10 ||
               cluster.leaves.indices.size()<old.leaves.indices.size()*4)
                throw std::runtime_error("cluster needs larger multi-stem flowering growth");
            const std::array<const Mesh*,3> meshes{&cluster.stem,&cluster.leaves,&cluster.flowers};
            const std::array<const Mesh*,3> repeats{&repeat.stem,&repeat.leaves,&repeat.flowers};
            std::size_t triangles=0;
            for(unsigned part=0;part<meshes.size();++part) {
                const auto& mesh=*meshes[part];const auto& again=*repeats[part];
                validate(mesh);triangles+=mesh.indices.size()/3;
                if(mesh.indices!=again.indices || mesh.vertices.size()!=again.vertices.size())
                    throw std::runtime_error("cluster topology must repeat");
                for(std::size_t i=0;i<mesh.vertices.size();++i) {
                    const auto& v=mesh.vertices[i];
                    if(v.position!=again.vertices[i].position)
                        throw std::runtime_error("cluster geometry must repeat");
                    if(glm::length(vec2(v.position.x,v.position.z))>1.65f ||
                       v.position.y<-.25f || v.position.y>3)
                        throw std::runtime_error("cluster exceeds its bay reservation");
                }
            }
            if(triangles>12000)throw std::runtime_error("flower cluster triangle budget exceeded");
        }
        WorkBudget budget{limitsFor(Quality::High)};budget.limits.work=1;
        bool rejected=false;
        try {(void)plant(PlantKind::FlowerCluster,42,Quality::High,budget);}
        catch(const Failure& f){rejected=f.error.code==ErrorCode::Budget;}
        if(!rejected)throw std::runtime_error("cluster must respect work limits");
        std::cout<<"flower-cluster size, flowering density, geometry, determinism, bounds and budget pass\n";
    } catch(const Failure& f) {std::cerr<<f.error.message<<'\n';return 1;}
      catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
}

#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/procedural2A/Patterns.h"
#include "BotanyVariants.h"
#include "MeshStaging.h"
#include <array>
#include <cmath>
namespace mgfx::proc2a {
Plant plant(PlantKind kind,Id s,Quality quality,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    // Upper bound for the bounded leaf clusters and append growth buffers.
    w.allocate(512*1024);
    Plant out;const unsigned sides=quality==Quality::Low?5:quality==Quality::Med?6:8;
    auto putLeaf=[&](vec3 root,float angle,float length,float width,Mesh&target) {
        w.spend(16);auto transform=glm::translate(mat4(1),root);
        transform=glm::rotate(transform,angle,vec3(0,1,0));
        append(target,leaf(length,width),transform);
    };
    if(kind==PlantKind::Bonsai) {
#if MGFX_PROC2A_BRANCH
        auto g=branching(s,quality==Quality::Low?2:3,1.7f,w);
        out.stem=graphMesh(g,Representation::Tube,sides,w);
        const unsigned first=static_cast<unsigned>(g.nodes.size()/2);
        for(unsigned i=first;i<g.nodes.size();++i)for(unsigned j=0;j<5;++j)
            putLeaf(g.nodes[i].position,float(j)*2.39996323f,.3f,.19f,out.leaves);
#else
        fail(ErrorCode::MissingCapability,"bonsai requires branch module");
#endif
    } else if(kind==PlantKind::BroadleafBonsai) {
        // Broadleaf bonsai: curved tapering leader and fine ramification, with
        // small rounded foliage pads separated by visible branching space.
        w.allocate(4*1024*1024);
        const unsigned limbs=quality==Quality::Low?4:6;
        const unsigned shoots=quality==Quality::High?3:2;
        const unsigned leavesPerPad=quality==Quality::Low?8:14;
        detail::MeshStaging staging;
        const float phase=unit(seed(s,"broadleaf-trunk"))*6.2831853f;
        std::array<vec3,9> trunk{};
        const std::array<float,9> trunkRadii{.13f,.105f,.086f,.068f,.052f,.038f,.026f,.016f,.006f};
        for(unsigned i=0;i<trunk.size();++i) {
            const float t=float(i)/8.f;
            // Two broad bends, decreasing toward the apex, retain an upright
            // bonsai silhouette rather than a mathematically straight sapling.
            trunk[i]={.25f*std::sin(t*5.f)*t,1.55f*t,
                      .12f*std::sin(t*3.5f+phase)*t};
        }
        out.stem=sweep(trunk,trunkRadii,sides,w);
        // Sweep vertices: (points+2)*(sides+1); indices: points*sides*6.
        // Each shoot has two additional three-point twigs; each pad has leaves.
        const unsigned limbSides=quality==Quality::Low?4:6;
        const unsigned leafCount=limbs*shoots*2*leavesPerPad;
        out.stem.vertices.reserve((9+2)*(sides+1)+limbs*(4+2)*(limbSides+1)+limbs*shoots*3*(3+2)*(4+1));
        out.stem.indices.reserve(9*sides*6+limbs*4*limbSides*6+limbs*shoots*3*3*4*6);
        out.leaves.vertices.reserve(leafCount*(2+1)*2);
        out.leaves.indices.reserve(leafCount*2*6);
        for(unsigned b=0;b<limbs;++b) {
            const Id limbSeed=seed(s,"broadleaf-limb",b);
            const float t=(float(b)+.4f)/float(limbs);
            const float trunkT=(.28f+1.07f*t)/1.55f*8.f;
            const unsigned ring=static_cast<unsigned>(trunkT);
            const vec3 root=glm::mix(trunk[ring],trunk[ring+1],trunkT-float(ring));
            const float angle=phase+float(b)*2.39996323f+.35f*(unit(limbSeed)-.5f);
            const vec3 radial(std::cos(angle),0,std::sin(angle));
            const vec3 lateral(-radial.z,0,radial.x);
            const float reach=(.62f-.24f*t)*(.9f+.15f*unit(seed(limbSeed,"reach")));
            const std::array<vec3,4> limb{root,
                root+radial*reach*.32f+vec3(0,-.045f,0),
                root+radial*reach*.72f+lateral*.07f+vec3(0,.025f,0),
                root+radial*reach+lateral*.09f+vec3(0,.16f,0)};
            const float radius=.038f*(1-.55f*t);
            const std::array<float,4> radii{radius,radius*.72f,radius*.42f,.005f};
            staging.appendPiece(out.stem,sweep(limb,radii,quality==Quality::Low?4:6,w));
            for(unsigned j=0;j<shoots;++j) {
                const Id shootSeed=seed(limbSeed,"shoot",j);
                const float u=(float(j)+1)/float(shoots+1);
                const vec3 origin=glm::mix(limb[2],limb[3],u);
                const float side=j%2?1.f:-1.f;
                const vec3 direction=glm::normalize(radial*.3f+lateral*side*.7f+vec3(0,.7f,0));
                const float length=.17f+.07f*unit(shootSeed);
                const std::array<vec3,3> shoot{origin,origin+direction*length*.5f,
                    origin+direction*length+vec3(0,.025f,0)};
                const std::array<float,3> shootRadii{.011f,.006f,.003f};
                staging.appendPiece(out.stem,sweep(shoot,shootRadii,4,w));
                for(unsigned fork=0;fork<2;++fork) {
                    const float spread=fork?1.f:-1.f;
                    const vec3 end=shoot[2]+radial*.035f+lateral*spread*.085f+vec3(0,.07f,0);
                    const std::array<vec3,3> twig{shoot[2],glm::mix(shoot[2],end,.5f)+vec3(0,.015f,0),end};
                    const std::array<float,3> twigRadii{.004f,.0025f,.0015f};
                    staging.appendPiece(out.stem,sweep(twig,twigRadii,4,w));
                    for(unsigned n=0;n<leavesPerPad;++n) {
                        w.spend(24);
                        const Id leafSeed=seed(shootSeed,"leaf",fork*leavesPerPad+n);
                        const float a=float(n)*2.39996323f+unit(shootSeed)*6.2831853f;
                        const float r=.12f*std::sqrt((float(n)+.5f)/float(leavesPerPad));
                        const vec3 offset(std::cos(a)*r,(unit(leafSeed)-.5f)*.10f,std::sin(a)*r);
                        auto transform=glm::translate(mat4(1),end+offset);
                        transform=glm::rotate(transform,a,vec3(0,1,0));
                        transform=glm::rotate(transform,(unit(seed(leafSeed,"tilt"))-.5f)*.8f,vec3(1,0,0));
                        auto blade=leaf(.095f+.04f*unit(leafSeed),.05f+.02f*unit(seed(leafSeed,"width")),2);
                        const float shade=.78f+.22f*unit(seed(leafSeed,"shade"));
                        for(auto& v:blade.vertices)v.color=vec4(shade*.9f,shade,shade*.78f,1);
                        staging.appendPiece(out.leaves,blade,transform);
                    }
                }
            }
        }
    } else if(kind==PlantKind::PineBonsai) {
        // Scots-pine-inspired bonsai: a curved leader, alternating aged limbs,
        // forked shoots, and paired needles. No alpha cards or runtime animation.
        const unsigned limbs=quality==Quality::Low?5:8;
        const unsigned shoots=quality==Quality::Low?2:3;
        const unsigned fascicles=quality==Quality::Low?5:9;
        // Conservative cumulative allowance for mesh growth and needle scratch.
        w.allocate(4*1024*1024);
        detail::MeshStaging staging;
        const float phase=unit(seed(s,"pine-trunk"))*6.2831853f;
        std::array<vec3,7> trunk{};
        std::array<float,7> trunkRadii{.105f,.09f,.073f,.055f,.039f,.024f,.009f};
        for(unsigned i=0;i<trunk.size();++i) {
            const float t=float(i)/6.f;
            trunk[i]={.19f*std::sin(t*3.8f)*t,1.65f*t,
                      .12f*(std::cos(t*4.1f+phase)-std::cos(phase))*t};
        }
        out.stem=sweep(trunk,trunkRadii,sides,w);
        // Six pairs of three-vertex needles at every shoot station.
        const unsigned limbSides=quality==Quality::Low?4:5;
        const unsigned needleElements=limbs*shoots*fascicles*6*2*3;
        out.stem.vertices.reserve((7+2)*(sides+1)+limbs*(4+2)*(limbSides+1)+limbs*shoots*(3+2)*(4+1));
        out.stem.indices.reserve(7*sides*6+limbs*4*limbSides*6+limbs*shoots*3*4*6);
        out.leaves.vertices.reserve(needleElements);
        out.leaves.indices.reserve(needleElements);
        // A needle is a narrow opaque triangle. Its normal/tangent come from
        // the actual triangle so the ordinary scene validator can inspect it.
        const auto needle=[&](vec3 root,vec3 direction,float length,float shade) {
            w.spend(12);
            direction=glm::normalize(direction);
            const vec3 tangent=glm::normalize(glm::cross(direction,
                std::abs(direction.y)<.9f?vec3(0,1,0):vec3(1,0,0)));
            const vec3 across=tangent*.0035f;
            const vec3 tip=root+direction*length;
            const vec3 normal=glm::normalize(glm::cross(across*2.f,tip-root+across));
            const auto base=static_cast<std::uint32_t>(out.leaves.vertices.size());
            const vec4 color(shade*.78f,shade,shade*.82f,1);
            out.leaves.vertices.push_back({root-across,normal,{0,0},color,vec4(tangent,1)});
            out.leaves.vertices.push_back({root+across,normal,{1,0},color,vec4(tangent,1)});
            out.leaves.vertices.push_back({tip,normal,{.5f,1},color,vec4(tangent,1)});
            for(auto index:{base,base+1,base+2})out.leaves.indices.push_back(index);
        };
        for(unsigned b=0;b<limbs;++b) {
            const Id branchSeed=seed(s,"pine-limb",b);
            const float t=(float(b)+.5f)/float(limbs);
            const float h=.38f+1.12f*t;
            const float trunkT=h/1.65f*6.f;
            const unsigned ring=static_cast<unsigned>(trunkT);
            const vec3 root=glm::mix(trunk[ring],trunk[ring+1],trunkT-float(ring));
            const float angle=phase+float(b)*2.39996323f+(unit(branchSeed)-.5f)*.5f;
            const vec3 radial(std::cos(angle),0,std::sin(angle));
            const vec3 lateral(-radial.z,0,radial.x);
            const float reach=(.78f-.37f*t)*(.86f+.18f*unit(seed(branchSeed,"reach")));
            const std::array<vec3,4> limb{root,root+radial*reach*.3f+vec3(0,-.05f,0),
                root+radial*reach*.72f+vec3(0,-.10f,0),root+radial*reach+vec3(0,.05f,0)};
            const float radius=.036f*(1-.55f*t);
            const std::array<float,4> radii{radius,radius*.7f,radius*.4f,.005f};
            staging.appendPiece(out.stem,sweep(limb,radii,quality==Quality::Low?4:5,w));
            for(unsigned j=0;j<shoots;++j) {
                const float u=(float(j)+1)/float(shoots+1);
                const vec3 origin=glm::mix(limb[1],limb[3],u);
                const float side=j%2?1.f:-1.f;
                const vec3 direction=glm::normalize(radial*.45f+lateral*side*.75f+vec3(0,.42f,0));
                const float length=.24f+.10f*unit(seed(branchSeed,"shoot",j));
                const std::array<vec3,3> twig{origin,origin+direction*length*.5f,
                    origin+direction*length+vec3(0,.04f,0)};
                const std::array<float,3> twigRadii{.009f,.005f,.0025f};
                staging.appendPiece(out.stem,sweep(twig,twigRadii,4,w));
                const vec3 axis=glm::normalize(twig[2]-twig[1]);
                const vec3 across=glm::normalize(glm::cross(axis,vec3(0,1,0)));
                const vec3 up=glm::cross(across,axis);
                for(unsigned k=0;k<fascicles;++k) {
                    const Id cluster=seed(branchSeed,"pine-fascicle",j*fascicles+k);
                    const float v=.22f+.78f*float(k)/float(fascicles-1);
                    const vec3 base=glm::mix(twig[0],twig[2],v);
                    // Six pairs per shoot station form a three-dimensional
                    // needle spray; golden-angle rotation breaks flat tiers.
                    for(unsigned n=0;n<6;++n) {
                        const float a=float(n)*2.39996323f+unit(cluster)*6.2831853f;
                        const vec3 fan=across*std::cos(a)+up*std::sin(a);
                        const float size=.065f+.035f*unit(seed(cluster,"length",n));
                        for(float pair:{-.1f,.1f})needle(base,
                            axis*.55f+fan+across*pair,size,.76f+.24f*unit(cluster));
                    }
                }
            }
        }
    } else if(kind==PlantKind::Bamboo) {
        std::array<vec3,7> points{};std::array<float,7> radii{};
        for(unsigned i=0;i<7;++i){points[i]={.05f*std::sin(float(i)*.5f),float(i)*.36f,0};radii[i]=i%2?.042f:.05f;}
        out.stem=sweep(points,radii,sides,w);
        for(unsigned i=2;i<6;++i)for(unsigned j=0;j<3;++j)
            putLeaf(points[i],float(j)*2.094f+float(i),.42f,.07f,out.leaves);
    } else if(kind==PlantKind::FlowerCluster) {
        out=detail::flowerCluster(s,quality,w);
    } else if(kind==PlantKind::LeafyBush) {
        out=detail::leafyBush(s,quality,w);
    } else if(kind==PlantKind::Fern) {
        for(unsigned frond=0;frond<7;++frond) {
            float angle=float(frond)*2.39996323f;
            std::array<vec3,4> points{};std::array<float,4> radii{.012f,.01f,.007f,.003f};
            for(unsigned i=0;i<4;++i){float t=float(i)/3;points[i]={std::sin(angle)*t*.55f,std::sin(t*2.4f)*.42f,std::cos(angle)*t*.55f};}
            append(out.stem,sweep(points,radii,4,w));
            for(unsigned i=1;i<4;++i)for(int side:{-1,1})putLeaf(points[i],angle+float(side)*1.1f,.24f*(1-float(i)*.16f),.07f,out.leaves);
        }
    } else {
        std::array<vec3,2> p{vec3(0),vec3(0,.4f,0)};std::array<float,2> r{.018f,.012f};out.stem=sweep(p,r,5,w);
        for(unsigned i=0;i<10;++i) {
            // Fixed phyllotactic spacing; total candidate count never rescales roots.
            float a=float(i)*2.39996323f,rad=.035f*std::sqrt(float(i));
            putLeaf({std::sin(a)*rad,.4f+float(i%3)*.025f,std::cos(a)*rad},a,.25f,.12f,out.flowers);
        }
        for(unsigned i=0;i<3;++i)putLeaf({0,.04f,0},float(i)*2.1f,.42f,.24f,out.leaves);
    }
    // Staged successor bounds become valid here, before any caller sees them.
    finish(out.stem);finish(out.leaves);finish(out.flowers);return out;
}
} // namespace mgfx::proc2a

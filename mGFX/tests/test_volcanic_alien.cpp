#include "../demo/volcanic_alien/VolcanicInstances.h"
#include "../demo/volcanic_alien/VolcanicSky.h"
#include "../demo/volcanic_alien/VolcanicScenery.h"
#include <chrono>
#include "VolcanicMath.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>
#include <cstring>
using namespace epi_sculpt::volcanic;
void require(bool v,const char* message) { if(!v) throw std::runtime_error(message); }
int main() try {
    require(va_period(0)==7&&va_period(1)==11&&va_period(2)==17,"independent periods");
    require(va_phase(7,0)==0&&va_phase(8,1)==0&&va_phase(11,2)==0,"phase boundaries");
    for(int z=-100;z<100;++z) for(int x=-100;x<100;++x)
        require(std::abs(va_surface(x*.5f,z*.5f)-va_height(x*.5f,z*.5f))<1e-5,"terrain vertices");
    for(int z=-80;z<=80;++z) for(int x=-80;x<=80;++x) {
        float n=va_noise(x*0.137f,z*0.173f);
        require(n>=0 && n<=1 && std::isfinite(n),"bounded terrain noise");
        float h=va_height(float(x),float(z));
        require(std::isfinite(h)&&h>-3&&h<35,"bounded authored terrain");
    }
    for(int i=-10;i<=10;++i)
        require(std::abs(va_noise(i-1e-4f,0.371f)-va_noise(i+1e-4f,0.371f))<1e-5f,"continuous lattice boundary");
    for(int site=0;site<VA_SITES;++site) {
        float x=va_site_x(site),z=va_site_z(site),floor=va_height(x,z);
        float low=100,high=-100;
        for(int j=0;j<24;++j) {
            float angle=j*6.28318530718f/24;
            float rim=va_height(x+4*std::cos(angle),z+4*std::sin(angle));
            require(rim>floor+0.5f,"vent remains in a crater depression");
            low=std::min(low,rim); high=std::max(high,rim);
        }
        require(high-low>0.5f,"crater rim is asymmetric");
    }
    // Independent barycentric oracle away from grid vertices and on both sides
    // of the diagonal; GPU contact coverage below uses the same final surface.
    for(int i=-60;i<=60;++i) {
        float x=i*0.71f,z=i*0.317f;
        float gx=std::floor(x*2)*0.5f,gz=std::floor(z*2)*0.5f,u=(x-gx)*2,v=(z-gz)*2;
        float a=va_height(gx,gz),b=va_height(gx+0.5f,gz),c=va_height(gx,gz+0.5f),d=va_height(gx+0.5f,gz+0.5f);
        float expected=u+v<=1 ? a*(1-u-v)+b*u+c*v : b*(1-v)+c*(1-u)+d*(u+v-1);
        require(std::abs(va_surface(x,z)-expected)<1e-5f,"triangle surface interpolation");
    }
    const auto sunlight=sunLights();
    mgfx::pbr::LightSourceRegistry registry;
    std::copy(sunlight.begin(),sunlight.end(),registry.slots.begin());
    registry.activeCount=sunlight.size();
    const auto packed=registry.pack();
    for(size_t i=0;i<sunlight.size();++i) {
        const auto& sun=sunRecipes()[i];
        const glm::vec3 towardLight(packed[i].positionKind);
        require(glm::length(towardLight-sun.towardSun)<1e-6f,"packed light points toward visible sun");
        require(sunlight[i].kind==mgfx::pbr::LightKind::Directional,"sun is directional");
        require(std::abs(glm::length(towardLight)-1)<1e-6f && towardLight.y>0,"unit above-horizon sunlight");
        const glm::vec3 energy(packed[i].colorRadiance);
        require(glm::length(energy-sun.illumination*sun.radiance)<1e-6f,"packed solar energy");
        for(unsigned c=0;c<3;++c) require(std::isfinite(energy[c])&&energy[c]>=0&&energy[c]<=3,"bounded sunlight");
    }
    const auto sky=makeSkyGeometry(), replaySky=makeSkyGeometry();
    std::cout << "Sky vertices " << sky.vertices.size() << " indices " << sky.indices.size() << std::endl;
    require(sky.vertices.size()<36000 && sky.indices.size()<160000,"bounded sky geometry");
    require(sky.vertices.size()==replaySky.vertices.size() && sky.indices==replaySky.indices,"repeatable sky topology");
    for(size_t i=0;i<sky.vertices.size();++i) {
        const auto& v=sky.vertices[i];
        float distance=glm::length(v.position);
        require(std::isfinite(distance)&&distance>800&&distance<skyFarPlane,"sky beyond terrain inside clip plane");
        require(v.position==replaySky.vertices[i].position && v.color==replaySky.vertices[i].color,"repeatable sky appearance");
        for(unsigned c=0;c<4;++c) require(std::isfinite(v.color[c])&&v.color[c]>=0,"finite celestial colors");
        require(v.color.a==1,"opaque sky avoids ash ordering");
    }
    for(auto index:sky.indices) require(index<sky.vertices.size(),"sky index bounds");
    SkyGeometry rings;
    appendSkyRings(rings,{0,0,0},10,{0.2f,0.7f,0.5f},{1,1,1});
    for(const auto& v:rings.vertices) {
        float r=glm::length(v.position);
        require(r>=12.999f&&r<21,"rings leave planetary hole");
        require(std::abs(glm::dot(v.position,glm::normalize(glm::vec3(.2f,.7f,.5f))))<1e-4f,"inclined planar rings");
    }
    // Five strips: the omitted third band is the one intentional wide gap.
    constexpr size_t ringStride=2*(192+1);
    require(rings.vertices.size()==5*ringStride,"bounded five-strip ring topology");
    for(size_t band=0;band<5;++band) {
        for(size_t edge=0;edge<2;++edge) {
            const auto& firstVertex=rings.vertices[band*ringStride+edge];
            const auto& lastVertex=rings.vertices[(band+1)*ringStride-2+edge];
            require(firstVertex.position==lastVertex.position && firstVertex.color==lastVertex.color,
                    "ring angular seam closes exactly");
        }
    }
    for(size_t band:{0u,2u,3u}) for(size_t j=0;j<=192;++j) {
        const auto& outer=rings.vertices[band*ringStride+2*j+1];
        const auto& inner=rings.vertices[(band+1)*ringStride+2*j];
        require(outer.position==inner.position && outer.color==inner.color,
                "neighboring ring bands meet without subpixel slits");
    }
    require(glm::length(rings.vertices[2*ringStride].position)-
            glm::length(rings.vertices[ringStride+1].position)>1.29f,
            "intentional wide annular gap survives");
    for(int site=0;site<VA_SITES;++site) {
        float previous=-1;
        for(int rank=0;rank<VA_EJECTA_PER_SITE;++rank) {
            float delay=va_eruption_delay(float(rank)/VA_EJECTA_PER_SITE,site);
            require(delay>=previous && delay+VA_ASH_LIFETIME<va_period(site),"ordered emissions leave quiet interval");
            if(site==1) require(delay<0.7f || delay>=1.8f,"double-burst emission gap");
            if(site==2) require(delay<0.45f || (delay>=1.35f&&delay<1.8f) || delay>=2.7f,"triple-burst emission gaps");
            previous=delay;
        }
    }
    Producer p;
    p.evaluate(1.5); auto samples=p.samples();
    std::vector<Sample> first(samples.begin(),samples.end());
    // Published footprint: all rows and same-arm lanes overlap in XZ.
    // The two arms intentionally separate only after a connected trunk.
    // Tangent presentation preserves XZ radius; terrain-contact tests cover Y.
    for(unsigned site=0;site<VA_SITES;++site) for(unsigned row=0;row<VA_FLOW_ROWS;++row) {
        if(row) require(va_flow_taper(row)<=va_flow_taper(row-1),"monotonic terminal taper");
        for(unsigned lane=0;lane<VA_FLOW_LANES;++lane) {
            unsigned i=site*VA_SITE_COUNT+row*VA_FLOW_LANES+lane;
            const auto& a=first[i].positionRadius;
            require(std::abs(a[3]-va_flow_radius(row))<1e-6f,"GPU flow radius matches shared recipe");
            for(unsigned offset:{1u,unsigned(VA_FLOW_LANES)}) {
                if((offset==1 && lane+1==VA_FLOW_LANES)||(offset==VA_FLOW_LANES && row+1==VA_FLOW_ROWS)) continue;
                if(offset==1 && lane==2 && va_flow_fork(row,site)>0) continue;
                const auto& b=first[i+offset].positionRadius;
                float dx=a[0]-b[0],dz=a[2]-b[2];
                require(std::sqrt(dx*dx+dz*dz)<a[3]+b[3],"continuous lava footprint");
            }
            if(row<125) require(va_flow_taper(row)==1,"upstream taper is unchanged");
        }
    }
    for(unsigned site=0;site<VA_SITES;++site) {
        require(va_flow_fork(0,site)==0 && va_flow_fork(VA_FLOW_ROWS-1,site)==1,"fork endpoints");
        for(int row=1;row<VA_FLOW_ROWS;++row)
            require(va_flow_fork(row,site)>=va_flow_fork(row-1,site),"smooth monotonic fork opening");
        const auto end=site*VA_SITE_COUNT+(VA_FLOW_ROWS-1)*VA_FLOW_LANES;
        const auto& left=first[end+2].positionRadius;
        const auto& right=first[end+3].positionRadius;
        float dx=left[0]-right[0],dz=left[2]-right[2];
        require(std::sqrt(dx*dx+dz*dz)>4.9f,"two separated terminal arms per vent");
        // The original upstream center sample stays on the pre-fork route.
        const auto& upstream=first[site*VA_SITE_COUNT+40*VA_FLOW_LANES+3].positionRadius;
        float r=2.5f+40*0.19f;
        float angle=(int(site)-1)*0.32f+0.14f*std::sin(r*0.22f+site);
        require(std::abs(upstream[0]-(va_site_x(site)+std::sin(angle)*r))<1e-4f &&
                std::abs(upstream[2]-(va_site_z(site)+std::cos(angle)*r))<1e-4f,"original trunk preserved");
    }
    auto generation=p.generation();
    for(double bad:{-1.0,86401.0,std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()}) {
        bool rejected=false; try { p.evaluate(bad); } catch(const std::invalid_argument&) { rejected=true; }
        require(rejected&&p.generation()==generation&&p.time()==1.5,"rejected request preserves publication");
        require(std::memcmp(first.data(),p.samples().data(),first.size()*sizeof(Sample))==0,"rejected request preserves payload");
    }
    unsigned observed[3]={}, ashObserved[3]={};
    for(int tick=0;tick<=136;++tick) {
        p.evaluate(tick*0.25);
        require(p.samples().size()==VA_COUNT,"bounded publication");
        unsigned id=0;
        for(const auto& s:p.samples()) {
            auto pos=s.positionRadius;
            const unsigned local=id%VA_SITE_COUNT;
            const bool ash=local>=VA_FLOW_PER_SITE+VA_EJECTA_PER_SITE;
            require(pos[3]>=0&&pos[3]<(ash?5.0f:1.0f),"radius bounds");
            require(s.opacityReserved[0]>=0&&s.opacityReserved[0]<=(ash?0.501f:1.0f),"opacity bounds");
            if(ash) {
                float age=va_phase(tick*0.25f,id/VA_SITE_COUNT)-va_eruption_delay(float(local-VA_FLOW_PER_SITE-VA_EJECTA_PER_SITE)/VA_ASH_PER_SITE,id/VA_SITE_COUNT);
                if(age<=0 || age>=VA_ASH_LIFETIME) require(pos[3]==0&&s.opacityReserved[0]==0,"ash birth/expiry invisible");
                if(pos[3]>0) ++ashObserved[id/VA_SITE_COUNT];
                require(s.colorEmission[3]==0,"ash is non-emissive");
            } else require(s.opacityReserved[0]==1,"opaque samples retain full coverage");
            if(local>=VA_FLOW_PER_SITE-VA_FLOW_LANES && local<VA_FLOW_PER_SITE)
                require(s.colorEmission[3]<0.14f,"cooled tip remains dim at every sampled phase");
            require(s.colorEmission[3]>=0&&s.colorEmission[3]<=4.21f,"emission bound");
            if(id%VA_SITE_COUNT<VA_FLOW_PER_SITE)
                require(std::abs(pos[1]-(va_surface(pos[0],pos[2])+0.12f))<0.001,"GPU lava matches rendered terrain");
            else if(!ash && pos[3]>0) {
                require(pos[1]>va_surface(pos[0],pos[2])-0.001,"ejecta above terrain");
                ++observed[id/VA_SITE_COUNT];
            }
            ++id;
        }
    }
    for(auto n:observed) require(n>0,"every vent erupts");
    for(auto n:ashObserved) require(n>0,"every vent emits ash");
    // A site returns to precisely the same ballistic state after its own period,
    // while another site's phase advances independently.
    p.evaluate(1.5);
    require(std::memcmp(first.data(),p.samples().data(),first.size()*sizeof(Sample))==0,"deterministic replay");
    p.evaluate(8.5);
    for(unsigned j=VA_FLOW_PER_SITE;j<VA_FLOW_PER_SITE+VA_EJECTA_PER_SITE;++j)
        require(std::memcmp(&first[j],&p.samples()[j],sizeof(Sample))==0,"site zero recurrence");
    const unsigned second=VA_SITE_COUNT+VA_FLOW_PER_SITE;
    require(std::memcmp(&first[second],&p.samples()[second],sizeof(Sample))!=0,"independent second vent");
    require(std::memcmp(first.data(),p.samples().data(),VA_FLOW_PER_SITE*sizeof(Sample))!=0,"lava heat advects");
    // Ash shares the site's recurrence, but all puffs fade before its next burst.
    for(unsigned j=VA_FLOW_PER_SITE+VA_EJECTA_PER_SITE;j<VA_SITE_COUNT;++j)
        require(std::memcmp(&first[j],&p.samples()[j],sizeof(Sample))==0,"ash follows site recurrence");
    // Whole ash/ejecta families recur independently at a phase away from reset.
    for(unsigned site=0;site<VA_SITES;++site) {
        double base=va_period(site)-3.0*site;
        p.evaluate(base+0.75);
        std::vector<Sample> cycle(p.samples().begin(),p.samples().end());
        p.evaluate(base+0.75+va_period(site));
        unsigned firstDynamic=site*VA_SITE_COUNT+VA_FLOW_PER_SITE;
        require(std::memcmp(cycle.data()+firstDynamic,p.samples().data()+firstDynamic,
                (VA_EJECTA_PER_SITE+VA_ASH_PER_SITE)*sizeof(Sample))==0,"every vent repeats its own pulse profile");
        p.evaluate(base+va_period(site)-0.1);
        for(unsigned j=firstDynamic;j<(site+1)*VA_SITE_COUNT;++j)
            require(p.samples()[j].positionRadius[3]==0,"all vent particles expire before next cycle");
        // At a phase inside the inter-pulse gap, the later batch is not born.
        if(site>0) {
            p.evaluate(base+1.0);
            const unsigned later=site==1 ? VA_EJECTA_PER_SITE/2 : (VA_EJECTA_PER_SITE+2)/3;
            for(unsigned k=later;k<VA_EJECTA_PER_SITE;++k)
                require(p.samples()[firstDynamic+k].positionRadius[3]==0,"later pulse cannot emit early");
        }
    }
    p.evaluate(6.5);
    for(unsigned j=VA_FLOW_PER_SITE+VA_EJECTA_PER_SITE;j<VA_SITE_COUNT;++j)
        require(p.samples()[j].opacityReserved[0]==0,"quiet interval before next eruption");
    for(double boundary:{4.599,4.6,6.999,7.0,7.001}) {
        p.evaluate(boundary);
        require(p.samples()[VA_FLOW_PER_SITE+VA_EJECTA_PER_SITE].opacityReserved[0]<0.0001f,
                "first puff smoothly fades across expiry and cycle boundary");
    }
    p.evaluate(1.5);
    Instances view;
    view.update(p.samples());
    const auto basalt=makeBasaltGeometry();
    require(basalt.vertices.size()==108 && basalt.indices.size()==108,"bounded fractured basalt mesh");
    for(const auto& v:basalt.vertices) {
        for(unsigned c=0;c<3;++c) require(std::isfinite(v.position[c])&&std::abs(v.position[c])<=1.000001f,"basalt inside clearance unit box");
        require(std::abs(glm::length(v.normal)-1)<1e-5f,"finite unit facet normals");
    }
    for(size_t i=0;i<basalt.indices.size();i+=3) {
        const auto& a=basalt.vertices.at(basalt.indices[i]);
        const auto& b=basalt.vertices.at(basalt.indices[i+1]);
        const auto& c=basalt.vertices.at(basalt.indices[i+2]);
        require(glm::dot(glm::cross(b.position-a.position,c.position-a.position),a.normal)<-1e-4f,
                "nondegenerate clockwise basalt triangles");
    }
    const auto unfiltered=makeBasaltScenery({});
    const auto scenery=makeBasaltScenery(view.molten());
    const auto repeatScenery=makeBasaltScenery(view.molten());
    require(!scenery.empty() && scenery.size()<unfiltered.size() && unfiltered.size()<=180,
            "channel exclusion removes intersecting columns with bounded survivors");
    require(scenery.size()==repeatScenery.size() &&
            std::memcmp(scenery.data(),repeatScenery.data(),scenery.size()*sizeof(mgfx::vk::InstanceData))==0,
            "scenery placement is deterministic");
    for(const auto& column:scenery) for(const auto& lava:view.molten()) {
        float dx=column.model[3].x-lava.model[3].x,dz=column.model[3].z-lava.model[3].z;
        require(std::hypot(dx,dz)>basaltFootprintRadius(column.model)+lavaFootprintRadius(lava.model)+basaltClearance,
                "all retained columns clear rendered lava footprints");
    }
        for(const auto& column:scenery) for(const auto& vertex:basalt.vertices) {
        auto offset=column.model*mgfx::math::vec4(vertex.position,0);
        require(std::hypot(offset.x,offset.z)<=basaltFootprintRadius(column.model)+1e-5f,
                "actual fractured geometry stays within clearance bound");
    }
    // Independently sample transformed basalt box corners and sphere directions
    // to guard the conservative bound (including tilt and lava tangent thickness).
    for(const auto& column:unfiltered) for(int x:{-1,1}) for(int y:{-1,1}) for(int z:{-1,1}) {
        auto p=column.model*mgfx::math::vec4(x,y,z,0);
        require(std::hypot(p.x,p.z)<=basaltFootprintRadius(column.model)+1e-5f,"tilted column bound");
    }
    for(const auto& lava:view.molten()) for(int k=0;k<12;++k) {
        float a=k*6.28318530718f/12;
        auto p=lava.model*mgfx::math::vec4(std::cos(a)*0.8f,0.6f,std::sin(a)*0.8f,0);
        require(std::hypot(p.x,p.z)<=lavaFootprintRadius(lava.model)+1e-5f,"lava thickness bound");
    }
    std::cout<<"Basalt columns: "<<unfiltered.size()<<" candidates, "<<scenery.size()<<" retained after lava clearance\n";
    require(view.ashCount()>0 && view.ashCount()<=VA_SITES*VA_ASH_PER_SITE,"bounded visible ash");
    auto producerGeneration=p.generation();
    for(auto direction:{mgfx::math::vec3(0,0,-1),mgfx::math::vec3(0,0,1),mgfx::math::vec3(0,1,0)}) {
        float lastDepth=std::numeric_limits<float>::infinity();
        for(const auto& puff:view.ashForView({0,25,59},direction)) {
            const float depth=glm::dot(mgfx::math::vec3(puff.model[3])-mgfx::math::vec3(0,25,59),direction);
            require(depth<=lastDepth,"back-to-front view ordering"); lastDepth=depth;
            require(std::abs(glm::dot(mgfx::math::vec3(puff.model[0]),direction))<1e-5,"billboard right tangent");
            require(std::abs(glm::dot(mgfx::math::vec3(puff.model[1]),direction))<1e-5,"billboard up tangent");
            require(puff.baseColorTint.a>0&&puff.baseColorTint.a<=0.501f&&puff.pbrOverride.w==0,"billboard opacity not emission");
        }
    }
    require(p.generation()==producerGeneration,"view changes cannot advance domain production");
    p.evaluate(8.5);
    Instances cached, cold;
    auto same = [&]() {
        auto equal = [](auto a, auto b) {
            return a.size()==b.size() && (a.empty() ||
                std::memcmp(a.data(),b.data(),a.size_bytes())==0);
        };
        require(equal(cached.molten(),cold.molten()) && equal(cached.ejecta(),cold.ejecta()),
                "cached and cold instance packing agree");
    };
    cached.update(first);
    require(cached.rebuiltGeometry()==VA_SITES*VA_FLOW_PER_SITE,"initial geometry construction");
    cached.update(p.samples()); cold.update(p.samples()); same();
    require(cached.rebuiltGeometry()==0,"thermal changes reuse static geometry");
    std::vector<Sample> changed(p.samples().begin(),p.samples().end());
    changed[0].positionRadius[0]+=0.4f;
    changed[0].positionRadius[1]+=0.2f;
    changed[0].positionRadius[3]*=1.1f;
    cached.update(changed); cold.invalidateGeometry(); cold.update(changed); same();
    require(cached.rebuiltGeometry()==1,"moved patch invalidates only its entry");
    changed[1].positionRadius[3]=0;
    cached.update(changed); cold.update(changed); same();
    require(cached.molten().size()==VA_SITES*VA_FLOW_PER_SITE-1,"hidden patch omitted");
    changed[1]=p.samples()[1];
    cached.update(changed); cold.update(changed); same();
    bool rejected=false;
    try { cached.update({}); } catch(const std::invalid_argument&) { rejected=true; }
    require(rejected,"malformed observation rejected"); same();
    cached.invalidateGeometry(); cached.update(changed);
    require(cached.rebuiltGeometry()==VA_SITES*VA_FLOW_PER_SITE,"scene invalidation rebuilds geometry");
    same();
    // Both paths already own their storage: compare reconstruction versus reuse,
    // without charging allocator startup or GPU dispatch to either measurement.
    constexpr int repetitions=200;
    auto measure = [&](bool invalidate) {
        auto start=std::chrono::steady_clock::now();
        for(int i=0;i<repetitions;++i) {
            if(invalidate) cached.invalidateGeometry();
            cached.update(changed);
        }
        return std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count()/repetitions;
    };
    double coldMs=measure(true), warmMs=measure(false);
    same();
    std::cout<<"Packing mean ms: rebuild="<<coldMs<<" cached="<<warmMs
             <<" (200 updates each; observation only, no timing assertion)\n";
    require(p.timing()==ProducerTiming{},"default producer leaves profiling dormant");
    const auto startup=std::chrono::steady_clock::now();
    Producer profiled(true);
    const auto startupMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-startup).count();
    profiled.evaluate(1.5);
    require(std::memcmp(first.data(),profiled.samples().data(),first.size()*sizeof(Sample))==0,
            "profiling cannot alter domain samples");
    auto acceptedTiming=profiled.timing();
    try { profiled.evaluate(-1); } catch(const std::invalid_argument&) {}
    require(profiled.timing()==acceptedTiming,"rejected request preserves timing attribution");
    for(int i=0;i<10;++i) profiled.evaluate(i*0.125); // explicit warmup
    std::vector<double> kernels,reads,validations,hosts;
    for(int i=0;i<100;++i) {
        profiled.evaluate(i*0.25);
        const auto t=profiled.timing();
        require(t.generation==profiled.generation(),"timing belongs to accepted generation");
        for(double d:{t.hostMs,t.validationMs,t.kernelMs,t.readbackMs})
            require(std::isfinite(d)&&d>=0,"finite nonnegative timing");
        require(t.hostMs>=t.validationMs,"host envelope includes validation");
        if(t.deviceAvailable) { kernels.push_back(t.kernelMs); reads.push_back(t.readbackMs); }
        validations.push_back(t.validationMs); hosts.push_back(t.hostMs);
    }
    std::cout<<"Producer startup ms="<<startupMs<<" (includes initial evaluation; driver cache may be warm)\n";
    auto report=[](const char* label,std::vector<double>& values) {
        if(values.empty()) { std::cout<<label<<": unavailable\n"; return; }
        std::sort(values.begin(),values.end());
        std::cout<<label<<" ms median="<<values[values.size()/2]<<" p95="<<values[(values.size()*95-1)/100]
                 <<" samples="<<values.size()<<'\n';
    };
    report("Producer kernel",kernels); report("Producer device readback",reads);
    report("Producer host validation",validations); report("Producer host envelope",hosts);
    std::cout<<"Volcanic GPU: replay, independent cycles, surface contact, finite bounded publication and rejection preservation passed\n";
    return 0;
} catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }

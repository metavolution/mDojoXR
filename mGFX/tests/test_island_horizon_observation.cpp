// Real horizon class/value declarations and draw/predicate bodies. Mesh, matrix
// storage and the final native draw are controlled; no GPU or solver is linked.
#include "water/WaterFieldContract.h"
#include "water/WaterFoamClock.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

namespace water=epi_sculpt::water;
namespace epi_sculpt::water {
#include "horizon_observation.inc"
}
namespace mgfx {
using MaterialHandle=std::uint32_t;
namespace vk {struct Mesh {};}
namespace math {
struct vec4 {
    float x,y,z,w;
    explicit vec4(float value):x(value),y(value),z(value),w(value){}
    std::array<float,4> values() const {return {x,y,z,w};}
};
struct mat4 {
    std::array<std::array<float,4>,4> columns{};
    explicit mat4(float diagonal){for(unsigned i=0;i<4;++i)columns[i][i]=diagonal;}
    auto& operator[](std::size_t i){return columns[i];}
};
}
namespace pbr {
enum class RenderMode {Full};
constexpr std::uint32_t kFeatureFlagOceanMicroNormal=1u<<27;
constexpr std::uint32_t kFeatureFlagEpiSculptKinetic=1u<<10;
constexpr std::uint32_t kFeatureFlagColorObservation=1u<<12;
constexpr std::uint32_t kFeatureFlagReliefContours=1u<<15;
constexpr std::uint32_t kFeatureFlagInspectContactError=1u<<25;
}
class Engine;
struct Drawable {
    unsigned calls=0;
    bool accept=true,raise=false;
    std::shared_ptr<vk::Mesh> mesh;
    MaterialHandle material=0;
    math::mat4 model{1};math::vec4 tint{0},extra{0};
    std::uint32_t flags=0;
    bool doubleSided=false;
    bool tryDrawTranslucentMesh(const std::shared_ptr<vk::Mesh>& value,MaterialHandle handle,
        const math::mat4& transform,const math::vec4& color,pbr::RenderMode mode,std::uint32_t features,bool sided,
        bool skinning,const math::vec4& payload) {
        ++calls;mesh=value;material=handle;model=transform;tint=color;flags=features;doubleSided=sided;extra=payload;
        if(mode!=pbr::RenderMode::Full)throw std::runtime_error("unexpected render mode");
        if(skinning)throw std::runtime_error("horizon unexpectedly enabled skinning");
        if(raise)throw std::runtime_error("controlled horizon draw exception");
        return accept;
    }
};
}
namespace epi::island01 {
#include "horizon_declaration.inc"
#include "horizon_bodies.inc"
}
using Horizon=epi::island01::IslandOceanHorizon;
unsigned checks=0;
void require(bool value,const char* reason) {
    ++checks;
    if(!value)throw std::runtime_error(reason);
}
struct Fixture {
    water::WaterPublication source;
    std::optional<water::WaterPresentationObservation> observation;
    Horizon horizon;mgfx::Drawable draw;
    Fixture() {
        auto& p=source.provenance;
        p.bodyId="ocean";p.implementationId="gallery.clearwater";p.configurationId="ocean-config";
        p.instanceId=10;p.resetEpoch=11;p.domainGeneration=12;p.publicationGeneration=13;
        p.acceptedSteps=120;p.acceptedTimeSeconds=12;p.deviceGeneration=14;p.transportGeneration=15;
        p.environmentRevision=16;p.tide=water::WaterTide{4.,12.,17};
        auto& d=source.domain;d.centerXMetres=1;d.centerZMetres=2;d.widthMetres=8;d.lengthMetres=10;
        d.meanLevelMetres=3;d.samplesX=5;d.samplesZ=6;d.generation=p.domainGeneration;
        horizon.mesh_=std::make_shared<mgfx::vk::Mesh>();horizon.domain_=d;
        horizon.instance_=p.instanceId;horizon.device_=p.deviceGeneration;
        direct();
    }
    void direct(){observation=water::WaterPresentationObservation{source.provenance,std::nullopt,1.,source.provenance.acceptedTimeSeconds};}
    void interpolate(double factor=.25) {
        direct();auto old=source.provenance;old.publicationGeneration=12;old.acceptedSteps=80;old.acceptedTimeSeconds=8;
        old.environmentRevision=10;old.tide=water::WaterTide{2.,8.,11};
        observation->previous=old;observation->factor=factor;
        observation->presentationTimeSeconds=8.+4.*factor;
    }
    bool invoke(){return horizon.draw(draw,source,observation,37,0x24u);}
    void rejects(const char* reason){require(!invoke() && draw.calls==0,reason);}
    void admits(float offset) {
        require(invoke() && draw.calls==1,"valid horizon observation refused");
        require(draw.mesh==horizon.mesh_ && draw.material==37 && draw.flags==(0x24u|mgfx::pbr::kFeatureFlagOceanMicroNormal) &&
                draw.doubleSided && draw.tint.values()==std::array<float,4>{1,1,1,1},"horizon draw arguments changed");
        const auto time=water::displayedFoamSeconds(observation->current.acceptedTimeSeconds,
            observation->previous ? std::optional<double>(observation->previous->acceptedTimeSeconds) : std::nullopt,
            observation->factor);
        require(time && draw.extra.values()==std::array<float,4>{0,water::encodedFoamSeconds(*time),
                    water::kFoamClockTagA,water::kFoamClockTagB},"horizon lost selected water phase");
        for(unsigned column=0;column<4;++column)for(unsigned row=0;row<4;++row)
            require(draw.model[column][row]==(column==3 && row==1?offset:column==row?1.f:0.f),"horizon tide translation changed");
    }
};

void validObservations() {
    {Fixture f;f.admits(4);}
    for(double factor:{0.,.25,.5,1.}){Fixture f;f.interpolate(factor);f.admits(float(2+2*factor));}
    {Fixture f;f.source.provenance.tide.reset();f.direct();f.admits(0);}
    {Fixture f;f.source.provenance.tide->offsetMetres=-4;f.direct();f.admits(-4);}
    {Fixture f;f.interpolate(.5);f.observation->previous->tide.reset();f.admits(2);}
    {Fixture f;f.interpolate(.5);f.source.provenance.tide.reset();f.observation->current=f.source.provenance;f.admits(1);}
    {Fixture f;f.observation->previous=f.observation->current;f.observation->factor=.5;f.admits(4);}
    {Fixture f;f.interpolate();f.observation->presentationTimeSeconds+=4e-6;f.admits(2.5f);}
    {Fixture f;f.source.provenance.tide->offsetMetres=std::numeric_limits<float>::max();f.direct();f.admits(std::numeric_limits<float>::max());}
    // Finite extreme endpoints may cancel into an admitted float translation.
    {Fixture f;f.interpolate(.5);f.source.provenance.tide->offsetMetres=std::numeric_limits<double>::max();
        f.observation->current=f.source.provenance;f.observation->previous->tide->offsetMetres=-std::numeric_limits<double>::max();f.admits(0);}
    {Fixture f;f.source.provenance.acceptedTimeSeconds=std::numeric_limits<double>::max();f.direct();f.admits(4);}
    // An already-occupied draw payload must retain the old empty payload.
    for(auto flag:{mgfx::pbr::kFeatureFlagEpiSculptKinetic,mgfx::pbr::kFeatureFlagColorObservation,
                   mgfx::pbr::kFeatureFlagReliefContours,mgfx::pbr::kFeatureFlagInspectContactError}) {
        Fixture f;f.interpolate();
        require(f.horizon.draw(f.draw,f.source,f.observation,37,flag) &&
                f.draw.extra.values()==std::array<float,4>{0,0,0,0},"occupied payload was overwritten");
    }
}
void changeHistory(water::WaterProvenance& p,unsigned field) {
    switch(field) {
    case 0:p.bodyId+="other";break;case 1:p.implementationId+="other";break;case 2:p.configurationId+="other";break;
    case 3:++p.instanceId;break;case 4:++p.resetEpoch;break;case 5:++p.domainGeneration;break;
    case 6:++p.deviceGeneration;break;case 7:++p.transportGeneration;break;
    }
}
void identityAndHistory() {
    for(unsigned field=0;field<8;++field){Fixture f;changeHistory(f.observation->current,field);f.rejects("foreign current sample reached horizon");}
    for(unsigned field=0;field<4;++field) {
        Fixture f;auto& p=f.observation->current;
        switch(field){case 0:++p.publicationGeneration;break;case 1:++p.acceptedSteps;break;
        case 2:p.acceptedTimeSeconds=std::nextafter(p.acceptedTimeSeconds,0.);break;case 3:++p.environmentRevision;break;}
        f.rejects("contradictory current clock reached horizon");
    }
    for(unsigned field=0;field<4;++field) {
        Fixture f;auto& tide=f.observation->current.tide;
        switch(field){case 0:tide.reset();break;case 1:tide->offsetMetres+=1;break;
        case 2:tide->environmentTimeSeconds+=1;break;case 3:++tide->revision;break;}
        f.rejects("contradictory current tide reached horizon");
    }
    for(double factor:{.25,1.})for(unsigned field=0;field<8;++field) {
        Fixture f;f.interpolate(factor);changeHistory(*f.observation->previous,field);f.rejects("foreign predecessor reached horizon");
    }
    for(double factor:{.25,1.})for(unsigned field=0;field<3;++field) {
        Fixture f;f.interpolate(factor);auto& p=*f.observation->previous;
        if(field==0){p.acceptedSteps=121;f.rejects("future predecessor steps reached horizon");}
        else if(field==1){p.publicationGeneration=14;f.rejects("future predecessor publication reached horizon");}
        else {p.acceptedTimeSeconds=13;f.rejects("future predecessor time reached horizon");}
    }
    for(unsigned field=0;field<4;++field) {
        Fixture f;f.observation->previous=f.observation->current;auto& p=*f.observation->previous;
        switch(field){case 0:--p.acceptedSteps;break;case 1:p.acceptedTimeSeconds=11;break;
        case 2:--p.environmentRevision;break;case 3:--p.tide->revision;break;}
        f.rejects("conflicting repeated publication reached horizon");
    }
    for(unsigned field=0;field<9;++field) {
        Fixture f;auto& d=f.source.domain;
        switch(field){case 0:d.centerXMetres+=1;break;case 1:d.centerZMetres+=1;break;
        case 2:d.widthMetres+=1;break;case 3:d.lengthMetres+=1;break;case 4:d.meanLevelMetres+=1;break;
        case 5:++d.samplesX;break;case 6:++d.samplesZ;break;
        case 7:d.gridLayout=water::WaterGridLayout::CellCentered;break;case 8:++d.generation;break;}
        f.rejects("different retained domain reached horizon");
    }
    {Fixture f;f.horizon.mesh_.reset();f.rejects("missing mesh reached horizon");}
    {Fixture f;++f.horizon.instance_;f.rejects("stale mesh instance reached horizon");}
    {Fixture f;++f.horizon.device_;f.rejects("stale mesh device reached horizon");}
    {Fixture f;f.source.provenance.bodyId="lake";f.direct();f.rejects("non-ocean source reached horizon");}
    {Fixture f;f.observation.reset();f.rejects("missing observation reached horizon");}
}
void malformedObservations() {
    const auto nan=std::numeric_limits<double>::quiet_NaN(),inf=std::numeric_limits<double>::infinity();
    for(double time:{nan,inf,-inf,-1.}) {
        {Fixture f;f.source.provenance.acceptedTimeSeconds=time;f.direct();f.rejects("invalid accepted time reached horizon");}
        {Fixture f;f.interpolate();f.observation->previous->acceptedTimeSeconds=time;f.rejects("invalid predecessor clock reached horizon");}
        {Fixture f;f.observation->presentationTimeSeconds=time;f.rejects("invalid reported time reached horizon");}
    }
    for(double factor:{nan,inf,-inf,-.1,1.1}){Fixture f;f.observation->factor=factor;f.rejects("invalid factor reached horizon");}
    for(double factor:{0.,.25}){Fixture f;f.observation->factor=factor;f.rejects("missing interpolation endpoint reached horizon");}
    for(double factor:{.25,1.}){Fixture f;f.interpolate(factor);f.observation->presentationTimeSeconds+=.001;
        f.rejects("contradictory displayed time reached horizon");}
    for(double offset:{nan,inf,-inf}) {
        {Fixture f;f.source.provenance.tide->offsetMetres=offset;f.direct();f.rejects("nonfinite current tide reached horizon");}
        {Fixture f;f.interpolate();f.observation->previous->tide->offsetMetres=offset;f.rejects("nonfinite previous tide reached horizon");}
    }
    for(double offset:{std::numeric_limits<double>::max(),-std::numeric_limits<double>::max()}) {
        Fixture f;f.source.provenance.tide->offsetMetres=offset;f.direct();f.rejects("unrepresentable tide reached horizon");
    }
}
void downstreamOutcomes() {
    {Fixture f;f.draw.accept=false;require(!f.invoke() && f.draw.calls==1,"downstream horizon refusal was swallowed");}
    Fixture f;f.draw.raise=true;
    try{(void)f.invoke();require(false,"downstream horizon exception was swallowed");}
    catch(const std::runtime_error& e){require(std::string(e.what())=="controlled horizon draw exception" && f.draw.calls==1,"unexpected downstream exception");}
}
int main() {
    try{validObservations();identityAndHistory();malformedObservations();downstreamOutcomes();
        std::cout<<"Horizon observation: PASS "<<checks<<" checks\n";}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

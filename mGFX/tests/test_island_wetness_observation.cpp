// Execute real wetness preflight, retained lookup and visible/ingest selection.
// Native sample materialization is controlled; no atlas/GPU/solver is linked.
#include "water/WaterFieldContract.h"
#include "water/WaterFoamClock.h"
#include "island01/IslandGraphNamePool.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace water=epi_sculpt::water;
#include "wetness_values.inc"
using VkDevice=std::uint64_t;
constexpr VkDevice VK_NULL_HANDLE=0;
constexpr int VK_ERROR_DEVICE_LOST=1,VK_ERROR_SURFACE_LOST_KHR=2;
namespace mgfx {
using MaterialHandle=std::uint32_t;
namespace math {
struct vec4 {
    std::array<float,4> values;
    explicit vec4(float v):values{v,v,v,v}{}
};
}
namespace vk {
struct Buffer {};
struct Image {
    std::uint64_t id;
    explicit Image(std::uint64_t value):id(value){}
    std::uint64_t descriptorInfo()const{return id;}
};
class VulkanError:public std::runtime_error {
    int code_;
public:
    explicit VulkanError(int code):std::runtime_error("controlled native failure"),code_(code){}
    int result()const{return code_;}
};
}
namespace pbr {constexpr unsigned kHeightBinding=18;}
enum class HeightMapMeaning {WorldWetness};
struct MaterialImageBinding {
    unsigned binding=0;
    std::uint64_t image=0;
    std::shared_ptr<const void> owner;
    HeightMapMeaning heightMeaning=HeightMapMeaning::WorldWetness;
};
struct Materials {
    std::vector<std::pair<MaterialHandle,std::uint64_t>> bindings;
    void updateMaterialImageBindings(MaterialHandle h,std::span<const MaterialImageBinding> values) {
        for(const auto& value:values) {
            if(value.binding!=pbr::kHeightBinding || !value.owner || value.heightMeaning!=HeightMapMeaning::WorldWetness)
                throw std::runtime_error("invalid controlled binding");
            bindings.emplace_back(h,value.image);
        }
    }
};
}
namespace epi::island01 {
#include "wetness_helpers.inc"
#include "wetness_state.inc"
}
namespace island=epi::island01;
namespace mgfx {
struct Engine {
    struct Loop {bool active=true;bool frameActive()const{return active;}} loop;
    struct Device {VkDevice logical()const{return 7;}} device_;
    struct Context {Device value;Device& device(){return value;}} context_;
    Materials materialLibrary;
    struct Materialization {std::size_t slot;std::uint64_t publication;};
    std::vector<Materialization> obtained;
    std::set<std::pair<std::size_t,std::uint64_t>> unavailable;
    int failure=0;
    Loop& frameLoop(){return loop;}
    Context& context(){return context_;}
    Materials* materials(){return &materialLibrary;}
    std::shared_ptr<const island::State::Sample> materialize(std::size_t slot,const water::WaterPublication* p) {
        if(!p)return {};
        obtained.push_back({slot,p->provenance.publicationGeneration});
        if(failure==4)throw std::runtime_error("controlled sample failure");
        if(failure)throw vk::VulkanError(failure);
        if(unavailable.contains({slot,p->provenance.publicationGeneration}))return {};
        auto sample=std::make_shared<island::State::Sample>();
        sample->domain=p->domain;sample->provenance=p->provenance;
        return sample;
    }
};
}
unsigned checks=0;
void require(bool value,const char* message){++checks;if(!value)throw std::runtime_error(message);}
namespace epi::island01 {
struct Fixture {
    mgfx::Engine engine;
    std::shared_ptr<State> state_=std::make_shared<State>();
    std::vector<TrackedImage> live_;
    std::vector<TrackedBuffer> buffers_;
    std::uint64_t imageBudget_=1024,generation_=42;
    std::size_t boundCount_=2;
    mgfx::math::vec4 mapping_{9};
    std::array<mgfx::MaterialHandle,2> materials{3,5};
    struct Result {
        bool missingHistory=false;
        std::size_t visibleCount=0;
        std::array<water::WaterPresentationObservation,2> observations;
        std::array<std::shared_ptr<const State::Sample>,2> previous;
    } result;
    Fixture() {
        state_->device=7;state_->acceptedImage=std::make_shared<mgfx::vk::Image>(77);
        auto image=std::make_shared<mgfx::vk::Image>(88);live_.push_back({image,4});
        auto buffer=std::make_shared<mgfx::vk::Buffer>();buffers_.push_back({buffer,4});
        // These expired weak entries must not be pruned for a rejected receipt.
    }
    bool prepare(mgfx::Engine& engine,std::span<const IslandWetnessSource> sources,
                 std::span<const mgfx::MaterialHandle> materials);
    bool invoke(std::span<const IslandWetnessSource> sources){return prepare(engine,sources,materials);}
    bool invoke(const IslandWetnessSource& source){return invoke(std::span(&source,1));}
    void rejects(std::span<const IslandWetnessSource> sources) {
        require(!invoke(sources),"invalid visible receipt was admitted");
        require(engine.materialLibrary.bindings==std::vector<std::pair<mgfx::MaterialHandle,std::uint64_t>>{{3,77},{5,77}},
                "invalid receipt did not restore accepted binding");
        require(generation_==42 && engine.obtained.empty() && live_.size()==1 && buffers_.size()==1,
                "invalid receipt advanced preparation");
        require(boundCount_==0 && mapping_.values==std::array<float,4>{0,0,0,0},"invalid receipt retained visible mapping/provenance");
    }
    void rejects(const IslandWetnessSource& source){rejects(std::span(&source,1));}
};
#include "wetness_prepare.inc"
}
using Fixture=island::Fixture;
using Source=island::IslandWetnessSource;
water::WaterPublication publication(std::string body="coast",std::uint64_t id=13,double time=12) {
    water::WaterPublication p;auto& v=p.provenance;
    v.bodyId=std::move(body);v.implementationId="coastal.shallow-water";v.configurationId="coast-config";
    v.instanceId=1;v.resetEpoch=2;v.domainGeneration=3;v.publicationGeneration=id;
    v.acceptedSteps=std::uint64_t(time)*10;v.acceptedTimeSeconds=time;v.deviceGeneration=4;v.transportGeneration=5;
    auto& d=p.domain;d.generation=3;d.centerXMetres=2;d.centerZMetres=3;
    d.widthMetres=8;d.lengthMetres=10;d.samplesX=5;d.samplesZ=6;
    return p;
}
water::WaterPresentationObservation direct(const water::WaterPublication& p) {
    return {p.provenance,std::nullopt,1.,p.provenance.acceptedTimeSeconds};
}
water::WaterPresentationObservation interpolated(const water::WaterPublication& p,double factor=.25) {
    auto old=p.provenance;old.publicationGeneration=12;old.acceptedSteps=80;old.acceptedTimeSeconds=8;
    return {p.provenance,old,factor,8.+4.*factor};
}
std::shared_ptr<const island::State::Sample> retained(const water::WaterPublication& p,const water::WaterProvenance& provenance) {
    auto sample=std::make_shared<island::State::Sample>();sample->domain=p.domain;sample->provenance=provenance;return sample;
}
void changeHistory(water::WaterProvenance& p,unsigned field) {
    switch(field){case 0:p.bodyId+="changed";break;case 1:p.implementationId+="changed";break;
    case 2:p.configurationId+="changed";break;case 3:++p.instanceId;break;case 4:++p.resetEpoch;break;
    case 5:++p.domainGeneration;break;case 6:++p.deviceGeneration;break;case 7:++p.transportGeneration;break;}
}
void invalidObservations() {
    const auto p=publication();
    for(unsigned field=0;field<11;++field) {
        Fixture f;auto obs=direct(p);
        if(field<8)changeHistory(obs.current,field);
        else if(field==8)++obs.current.publicationGeneration;
        else if(field==9)++obs.current.acceptedSteps;
        else obs.current.acceptedTimeSeconds=std::nextafter(obs.current.acceptedTimeSeconds,0.);
        f.rejects(Source{&p,obs,nullptr});
    }
    for(double factor:{.25,1.})for(unsigned field=0;field<8;++field) {
        Fixture f;auto obs=interpolated(p,factor);changeHistory(*obs.previous,field);
        f.rejects(Source{&p,obs,nullptr});
    }
    for(double factor:{.25,1.})for(unsigned field=0;field<3;++field) {
        Fixture f;auto obs=interpolated(p,factor);auto& old=*obs.previous;
        if(field==0)old.acceptedSteps=121;
        else if(field==1)old.publicationGeneration=14;
        else old.acceptedTimeSeconds=13;
        f.rejects(Source{&p,obs,nullptr});
    }
    for(unsigned field=0;field<2;++field) {
        Fixture f;auto obs=direct(p);obs.previous=obs.current;
        if(field==0)--obs.previous->acceptedSteps;else obs.previous->acceptedTimeSeconds=11;
        f.rejects(Source{&p,obs,nullptr});
    }
    const auto nan=std::numeric_limits<double>::quiet_NaN(),inf=std::numeric_limits<double>::infinity();
    for(double time:{nan,inf,-inf,-1.}) {
        {Fixture f;auto obs=direct(p);obs.presentationTimeSeconds=time;f.rejects(Source{&p,obs,nullptr});}
        for(double factor:{.25,1.}){Fixture f;auto obs=interpolated(p,factor);obs.previous->acceptedTimeSeconds=time;
            f.rejects(Source{&p,obs,nullptr});}
        {Fixture f;auto q=p;q.provenance.acceptedTimeSeconds=time;f.rejects(Source{&q,direct(q),nullptr});}
    }
    for(double factor:{nan,inf,-inf,-.1,1.1}){Fixture f;auto obs=direct(p);obs.factor=factor;f.rejects(Source{&p,obs,nullptr});}
    for(double factor:{0.,.25}){Fixture f;auto obs=direct(p);obs.factor=factor;f.rejects(Source{&p,obs,nullptr});}
    for(double factor:{.25,1.}){Fixture f;auto obs=interpolated(p,factor);obs.presentationTimeSeconds+=.001;
        f.rejects(Source{&p,obs,nullptr});}
    {Fixture f;auto ingest=publication("lake",14,13);f.rejects(Source{&p,direct(p),&ingest});}
    {Fixture f;auto lake=publication("lake");auto invalid=direct(lake);invalid.presentationTimeSeconds=123;
        const std::array<Source,2> sources{{{&p,direct(p),nullptr},{&lake,invalid,nullptr}}};f.rejects(sources);}
}
void missingHistoryRecovery() {
    const auto p=publication(),ingest=publication("coast",14,13);
    {Fixture f;const auto obs=interpolated(p);
        const bool ready=f.invoke(Source{&p,obs,&ingest});
        require(f.engine.obtained.size()==2 && f.engine.obtained[1].publication==14,"missing history suppressed hidden ingest");
        require(!ready && f.result.missingHistory && f.result.visibleCount==1,"missing predecessor published wetness readiness");
        require(f.result.observations[0].current.publicationGeneration==13 && f.boundCount_==0,
                "hidden ingest relabeled visible wetness observation");
    }
    // A matching publication in retained storage is insufficient if its domain
    // or lineage differs. Exercise the actual lookup rather than a fake verdict.
    for(unsigned field=0;field<3;++field) {
        Fixture f;const auto obs=interpolated(p);auto q=p;
        if(field==0)q.domain.widthMetres+=1;
        auto provenance=*obs.previous;
        if(field==1)++provenance.transportGeneration;
        if(field==2)provenance.acceptedTimeSeconds=7;
        f.state_->history[0].previous=retained(q,provenance);
        require(!f.invoke(Source{&p,obs,&ingest}) && f.result.missingHistory,"foreign predecessor storage qualified wetness");
        require(f.engine.obtained.size()==2,"foreign retained history suppressed ingest");
    }
    for(unsigned slot=0;slot<3;++slot)for(double factor:{0.,.25,1.}) {
        Fixture f;auto obs=interpolated(p,factor);auto old=retained(p,*obs.previous);
        auto& h=f.state_->history[0];
        if(slot==0)h.current=old;else if(slot==1)h.previous=old;else h.held=old;
        require(f.invoke(Source{&p,obs,&ingest}) && !f.result.missingHistory,"valid retained predecessor refused");
        require(factor==1. || f.result.previous[0]==old,"wetness used a different retained predecessor");
        require(f.engine.obtained.size()==2 && f.result.observations[0].presentationTimeSeconds==8.+4.*factor,
                "valid observation changed selected clock or lost ingest");
    }
    {Fixture f;f.engine.unavailable.emplace(0,13);
        require(!f.invoke(Source{&p,interpolated(p),&ingest}) && f.engine.obtained.size()==2 && f.result.visibleCount==0,
                "unavailable visible sample blocked hidden ingest");}
    {Fixture f;require(!f.invoke(Source{nullptr,std::nullopt,&ingest}) && f.engine.obtained.size()==1 && f.result.visibleCount==0,
                       "ingest-only observation became visible or stalled");}
}
void validAndBoundedCases() {
    const auto p=publication();
    {Fixture f;require(f.invoke(Source{&p,direct(p),nullptr}),"matching direct receipt refused");}
    {Fixture f;require(f.invoke(Source{&p,std::nullopt,nullptr}) && f.result.observations[0].factor==1. &&
        f.result.observations[0].presentationTimeSeconds==12,"omitted observation did not select direct publication");}
    {Fixture f;auto obs=direct(p);obs.presentationTimeSeconds+=5e-6;
        require(f.invoke(Source{&p,obs,nullptr}),"derived-time tolerance changed");}
    {Fixture f;auto obs=direct(p);obs.previous=obs.current;obs.factor=.5;
        require(f.invoke(Source{&p,obs,nullptr}) && !f.result.missingHistory,"new same-publication sample was absent from lookup");}
    {Fixture f;auto lake=publication("lake");const std::array<Source,2> sources{{{&p,direct(p),nullptr},{&lake,direct(lake),nullptr}}};
        require(f.invoke(sources) && f.result.visibleCount==2 && f.engine.obtained[0].slot==0 && f.engine.obtained[1].slot==1,
                "two independent water observations lost slot identity");}
    for(unsigned mode=0;mode<4;++mode) {
        Fixture f;const Source one{&p,direct(p),nullptr};
        std::array<Source,3> tooMany{one,one,one};std::array<Source,2> duplicate{one,one};
        bool ready=false;
        if(mode==0){f.engine.loop.active=false;ready=f.invoke(one);}
        else if(mode==1)ready=f.prepare(f.engine,std::span(&one,1),{});
        else if(mode==2)ready=f.invoke(tooMany);else ready=f.invoke(duplicate);
        require(!ready && f.generation_==42 && f.engine.obtained.empty() && f.engine.materialLibrary.bindings.empty(),
                "shape/frame refusal performed native preparation");
        require(f.boundCount_==0 && f.mapping_.values==std::array<float,4>{0,0,0,0},"early refusal retained mapping");
    }
    for(int failure:{1,2,3,4}) {
        Fixture f;f.engine.failure=failure;
        try{require(!f.invoke(Source{&p,direct(p),nullptr}) && failure>=3,"native loss was swallowed");}
        catch(const mgfx::vk::VulkanError& e){require(failure<=2 && e.result()==failure,"wrong native error propagated");}
    }
}
int main() {
    try{invalidObservations();missingHistoryRecovery();validAndBoundedCases();
        std::cout<<"Wetness observation: PASS "<<checks<<" checks\n";}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}

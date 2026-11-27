// Actual host recording, renderer key/seam comparison and temporal commit bodies,
// including the separate particle commit (not a copy of the height-field model).
// Allocation, native draws and lease availability are controlled boundaries.
#include "water/WaterFieldContract.h"
#include "mgfx/DrawSelection.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <vector>

namespace water = epi_sculpt::water;
namespace epi::island01 {
struct IslandWaterCoverage {
    std::uint32_t x0=0,x1=1,z0=0,z1=1,subdivisions=1;
    water::WaterDomain oceanDomain;
};
}
namespace island = epi::island01;
#include "active_profile.inc"
#include "active_helpers.inc"

unsigned checks=0;
void require(bool value,const char* message) {
    ++checks;
    if(!value)throw std::runtime_error(message);
}
struct Engine {
    struct Loop {
        std::vector<std::function<void(bool)>> callbacks;
        unsigned settledCallbacks=0;
        bool frameActive()const{return true;}
        bool enqueueSubmitCommit(std::function<void(bool)> callback) {
            callbacks.push_back(std::move(callback)); return true;
        }
        void settle(bool submitted) {
            auto pending=std::move(callbacks); callbacks.clear();
            for(auto& callback:pending){++settledCallbacks;callback(submitted);}
        }
    } loop;
    // Native availability is keyed by exact publication, not merely body name.
    std::map<std::string,std::uint64_t> ready;
    std::map<const void*,std::uint64_t> publicationInFrame;
    std::uint64_t refuseCoast=0;
    bool refusePair=false;
    bool preservePrefix=false;
    unsigned acquisitions=0;
    std::uint64_t attempt=1;
    std::uint64_t activeFrameAttempt()const{return attempt;}
    Loop& frameLoop(){return loop;}
};
struct Draw {
    Engine* m_engine=nullptr;
    Draw* m_dq=this;
    mgfx::DrawSelectionScope* m_drawSelectionScope=nullptr;
    std::vector<std::string> m_items;
    const auto& items()const{return m_items;}
    void rollbackItems(std::size_t count){m_items.resize(count);}
    void eraseItems(std::size_t first,std::size_t last) {
        m_items.erase(m_items.begin()+first,m_items.begin()+last);
    }
    bool tryAtomicExternalStreams(const std::function<bool()>& record);
    bool tryAtomicOwnedDraws(const std::function<bool()>& record);
    bool tryOwnedAlternatives(const std::function<bool()>& fallback,const std::function<bool()>& candidate,bool& selected);
    mgfx::DrawSelection drawSelection();
};
using mgfx::DrawSelection;
using mgfx::DrawSelectionScope;
#include "active_drawable.inc"
namespace mgfx {using Engine=::Engine;using Drawable=::Draw;using MaterialHandle=int;}
namespace mgfx::pbr {constexpr unsigned kFeatureFlagOceanMicroNormal=1;}
namespace vk {bool frameOutcomeSubmitted(bool value){return value;}}
namespace epi_sculpt {
unsigned waterSurfaceLookFeatureFlags(int){return 0;}
namespace water {
enum class ParticleRepresentation {Surface,Droplets};
enum class WaterInspectionMode {Off};
struct WaterPresentationObservation {
    WaterProvenance current;
    std::optional<WaterProvenance> previous;
    double factor=1,presentationTimeSeconds=0;
};
class WaterRawInputHistory;
class WaterSurfaceRenderer {
public:
    struct TemporalState;
    struct PairDrawState;
    std::shared_ptr<TemporalState> temporal_;
    std::shared_ptr<PairDrawState> pairDraw_;
    std::shared_ptr<WaterRawInputHistory> clearwaterInputs_;
    bool pairEndpointOnly_=false;
    mgfx::Engine* pairAttemptEngine_=nullptr;
    std::uint64_t pairAttempt_=0;
    std::shared_ptr<const island::IslandWaterEdgeProfile> seam_;
    std::uint64_t seamRevision_=0,generation_=0,workingPublication_=0,workingSeam_=0;
    bool seamOcean_=false;
    ParticleRepresentation particleRepresentation_=ParticleRepresentation::Surface;
    WaterInspectionMode inspectionMode_=WaterInspectionMode::Off;
    std::string lastDrawError_;
    WaterSurfaceRenderer();
    void setSeamProfile(std::shared_ptr<const island::IslandWaterEdgeProfile> profile,bool ocean);
    void clearSeamProfile(){if(seam_){seam_.reset();++seamRevision_;}}
    void setPresentationTime(std::optional<double>){}
    std::optional<std::uint64_t> retainedSurfaceGeneration(const WaterPublication&,FieldSchema,bool) const;
    static bool drawSeamPair(mgfx::Engine&,mgfx::Drawable&,WaterSurfaceRenderer&,const WaterPublication&,
        WaterSurfaceRenderer&,const WaterPublication&,mgfx::MaterialHandle,std::uint32_t,
        std::optional<double> = std::nullopt);
    bool draw(Engine&,Draw&,const WaterPublication&,int,unsigned);
    const std::string& lastDrawError() const {return lastDrawError_;}
    std::shared_ptr<bool> prepareParticleHistory(Engine&,Draw&,const WaterPublication&,bool same);
    std::optional<WaterPresentationObservation> observation;
    const auto& presentationObservation()const{return observation;}
    std::optional<double> inspectionAgeSeconds()const{return std::nullopt;}
    bool inspectionDataAvailable()const{return true;}
};
}
}
#include "active_native.inc"

namespace epi_sculpt::water {
WaterSurfaceRenderer::WaterSurfaceRenderer():temporal_(std::make_shared<TemporalState>()){}
std::shared_ptr<bool> WaterSurfaceRenderer::prepareParticleHistory(
    Engine& engine,Draw& draw,const WaterPublication& p,bool same) {
    // Controlled inputs from the native preparation boundary. Only the actual
    // held guard/registration/callback below decides whether to promote history.
    const auto& v=p.provenance;const auto& source=p.fields.front();
    const auto previous=temporal_->current;
    const auto currentGeneration=generation_;
    const unsigned ring=1;
#include "active_particle_commit.inc"
    return drawn;
}
bool WaterSurfaceRenderer::draw(Engine& engine,Draw& draw,const WaterPublication& p,int,unsigned) {
    observation.reset();
    auto [where,inserted]=engine.publicationInFrame.emplace(this,p.provenance.publicationGeneration);
    require(inserted || where->second==p.provenance.publicationGeneration,
            "one renderer received different publications in a frame");
    // Controlled native preparation can dirty the speculative identity before
    // rejecting a draw. Committed history changes only through the real closure.
    if(workingPublication_!=p.provenance.publicationGeneration || workingSeam_!=seamRevision_) {
        ++generation_;workingPublication_=p.provenance.publicationGeneration;workingSeam_=seamRevision_;
    }
    const auto* source=&p.fields.front(); const auto& v=p.provenance;
    const auto current=temporal_->current;
    const bool contextChanged=false;
#include "active_generation.inc"
    if((engine.refusePair && pairDraw_) ||
       (p.provenance.bodyId=="coast" && engine.refuseCoast==p.provenance.publicationGeneration)) {
        lastDrawError_="controlled current draw rejection";return false;
    }
    if(!retained && usesExternal(p)) {
        auto& ready=engine.ready[p.provenance.bodyId];
        if(ready!=p.provenance.publicationGeneration){lastDrawError_="controlled lease unavailable";return false;}
        ready=0;++engine.acquisitions;
    }
    const bool sameCurrent=current && current->generation==surfaceGeneration;
    const unsigned currentRing=sameCurrent ? current->ring : current ? 1u-current->ring : 0u;
    const auto previous=pairDraw_ ? (seamOcean_ ? pairDraw_->oceanPrevious : pairDraw_->coastPrevious)
                                  : std::optional<TemporalState::Sample>{};
    const bool coastalResidual=false;
    struct {std::uint32_t seamX0=0,seamX1=1,seamZ0=0,seamZ1=1,seamSubdivisions=1;} push;
    const auto reject=[](int){return false;};
#include "active_commit.inc"
    if(commit)commit->drawn=true;
    observation=WaterPresentationObservation{v,std::nullopt,1,v.acceptedTimeSeconds};
    draw.m_items.push_back(v.bodyId);
    lastDrawError_.clear();
    return true;
}
}

water::WaterInspectionMode waterInspection(int){return water::WaterInspectionMode::Off;}
struct Body {
    std::optional<water::WaterPublication> value;
    const auto& publication()const{return value;}
};
void configureWaterInspection(water::WaterSurfaceRenderer&,int,Body*){}
struct Channel {
    Engine* engine=nullptr;std::string body;
    bool hasReady()const{return engine->ready.at(body)!=0;}
};
struct FrameResult {
    bool recorded=false,pair=false;
    bool drawn=false,observation=false,inspection=false;
    std::optional<water::WaterProvenance> ocean,coast;
    WaterRecordingDiagnostics diagnostic;
};
struct Host {
    Engine engine;Draw draw;
    Host(){draw.m_engine=&engine;}
    std::array<std::unique_ptr<Body>,4> bodies;
    std::array<std::unique_ptr<Channel>,4> channels;
    std::array<water::WaterSurfaceRenderer,4> surfaces;
    water::WaterSurfaceRenderer fullOceanRenderer;
    std::optional<water::WaterPublication> fullOceanFallback,pairedOcean,pairedCoast,proposedOcean,proposedCoast;
    std::shared_ptr<const island::IslandWaterEdgeProfile> pairedProfile,proposedProfile;
    bool retryRetainedPair=false;
    SeamPresentationHistory seamHistory;
    struct Clock {bool valid=false;double time=0;};
    std::array<Clock,4> presentationClocks;
    std::array<int,4> waterMaterials{};
    bool frameHidesWater=false,firstFamily=false,fallbackAvailable=true,comparing=false,comparisonRequested=false;
    int frameInspection=0,look=0,comparisonBody=0,comparisonCaptureStage=0;
    std::string message;
    struct Horizon {
        bool refuse=false,raise=false;
        unsigned settled=0;
        bool draw(Draw& draw,const water::WaterPublication&,
            const std::optional<water::WaterPresentationObservation>&,int,unsigned) {
            if(!refuse && !raise)return true;
            draw.m_items.push_back("partial-horizon");
            draw.m_engine->loop.enqueueSubmitCommit([this](bool){++settled;});
            if(raise)throw std::runtime_error("controlled horizon refusal");
            return false;
        }
    } horizon;
    auto& activeSurface(unsigned i){return surfaces[i];}
    FrameResult frame(bool submitted);
    void offer(const water::WaterPublication& ocean,const water::WaterPublication& coast);
};
#include "active_frame.inc"

water::WaterPublication publication(std::string body,std::uint64_t generation,double time,bool external) {
    water::WaterPublication p;
    auto& v=p.provenance;v.bodyId=body;v.implementationId=body=="ocean"?"gallery.clearwater":"coastal.shallow-water";
    v.configurationId=v.implementationId;v.instanceId=body=="ocean"?18:22;v.resetEpoch=body=="ocean"?19:23;
    v.domainGeneration=2;v.deviceGeneration=1;v.transportGeneration=external?(body=="ocean"?31:33):0;
    v.publicationGeneration=generation;v.acceptedTimeSeconds=time;v.acceptedSteps=generation;
    p.domain.generation=2;p.domain.samplesX=p.domain.samplesZ=2;p.domain.widthMetres=p.domain.lengthMetres=1;
    water::WaterField field;field.schema=water::FieldSchema::GerstnerPositionCrestF32x4V1;
    if(external)field.external.emplace();
    p.fields.push_back(field);return p;
}
void Host::offer(const water::WaterPublication& ocean,const water::WaterPublication& coast) {
    for(unsigned i:{0u,2u}) {
        const auto& p=i==0?ocean:coast;
        bodies[i]=std::make_unique<Body>(Body{p});
        engine.ready[p.provenance.bodyId]=p.provenance.publicationGeneration;
        channels[i]=std::make_unique<Channel>(Channel{&engine,p.provenance.bodyId});
    }
    proposedOcean=ocean;proposedCoast=coast;
    auto profile=std::make_shared<island::IslandWaterEdgeProfile>();
    profile->source=ocean.provenance;profile->coverage.oceanDomain=ocean.domain;
    profile->coastInstanceId=coast.provenance.instanceId;profile->coastDomainGeneration=coast.provenance.domainGeneration;
    profile->coastAcceptedTimeSeconds=coast.provenance.acceptedTimeSeconds;
    profile->samples.resize(4);proposedProfile=profile;
}

void scenarios() {
    {
        WaterRecordingDiagnostics::Error error;
        error.assign(std::string(300,'x'));
        require(error.truncated && std::string(error.text.data()).size()==255,
                "capture diagnostic error was not bounded");
        error.assign("");
        require(!error.text[0] && !error.truncated,"empty diagnostic did not clear previous value");
        Host state;
        auto& a=state.surfaces[0];auto& b=state.surfaces[2];
        a.lastDrawError_="stale ocean";b.lastDrawError_="stale coast";
        require(!water::WaterSurfaceRenderer::drawSeamPair(state.engine,state.draw,a,{},b,{},0,0) &&
                a.lastDrawError().empty() && b.lastDrawError().empty(),
                "pair preflight exposed stale renderer errors");
    }
    Host h;
    const auto bootstrap=publication("ocean",26,.01667,false);
    h.bodies[0]=std::make_unique<Body>(Body{bootstrap});
    require(h.frame(true).ocean->publicationGeneration==26,"bootstrap did not draw");
    h.offer(publication("ocean",217,3.18,true),publication("coast",223,3.18,true));
    auto first=h.frame(true);
    require(first.pair && first.ocean->publicationGeneration==217,"external pair did not become selected");
    require(first.diagnostic.pairAttempted && first.diagnostic.pairDrawSucceeded &&
            first.diagnostic.transactionAdmitted && first.diagnostic.horizonDrawSucceeded &&
            first.diagnostic.pairOceanReadyBefore==true && first.diagnostic.pairCoastReadyBefore==true &&
            !first.diagnostic.pairOceanError.text[0] && !first.diagnostic.pairCoastError.text[0],
            "successful pair recording diagnostics incorrect");
    require(h.engine.acquisitions==2,"first pair did not acquire exactly two native inputs");
    h.offer(publication("ocean",300,3.3,true),publication("coast",301,3.3,true));
    h.engine.refuseCoast=301;
    auto rejected=h.frame(true);
    require(!rejected.ocean && h.pairedOcean && h.pairedOcean->provenance.publicationGeneration==217,
            "refused candidate regressed to bootstrap");
    require(rejected.diagnostic.pairAttempted && !rejected.diagnostic.pairDrawSucceeded &&
            std::string(rejected.diagnostic.pairCoastError.text.data())=="controlled current draw rejection" &&
            rejected.diagnostic.fallbackConsidered && rejected.diagnostic.fallbackRejectedOlder &&
            !rejected.diagnostic.fallbackAttempted && !rejected.diagnostic.transactionAdmitted,
            "pair refusal diagnostics lost current error or fallback decision");
    h.offer(publication("ocean",304,3.5,true),publication("coast",305,3.5,true));
    const auto nextProfile=h.proposedProfile;
    h.engine.refuseCoast=305;
    auto held=h.frame(true);
    require(held.pair && held.ocean->publicationGeneration==217 && held.coast->publicationGeneration==223,
            "refused candidate lost the submitted pair");
    require(h.engine.acquisitions==3,"retained pair tried to reacquire a consumed lease");
    require(h.draw.m_items==std::vector<std::string>{"ocean","coast"},"partial newer pair survived rollback");
    require(h.surfaces[0].temporal_->current->provenance.publicationGeneration==217 &&
        h.surfaces[2].temporal_->current->provenance.publicationGeneration==223,
        "refused candidate promoted a partial native history");
    require(h.pairedOcean->provenance.publicationGeneration==217,"failed candidate replaced retained metadata");
    h.engine.refuseCoast=0;
    h.proposedOcean=*h.bodies[0]->publication();h.proposedCoast=*h.bodies[2]->publication();h.proposedProfile=nextProfile;
    require(h.frame(true).ocean->publicationGeneration==304,"selection failed to resume progress");
    h.offer(publication("ocean",400,4.,true),publication("coast",401,4.,true));
    h.frame(false);
    require(h.pairedOcean && h.pairedOcean->provenance.publicationGeneration==304,
            "aborted candidate discarded the submitted pair");
    require(h.surfaces[0].temporal_->current->provenance.publicationGeneration==304,
            "aborted candidate promoted native history");
    require(h.frame(true).ocean->publicationGeneration==304,"aborted preparation poisoned retained derivatives");
    h.offer(publication("ocean",500,5.,true),publication("coast",501,5.,true));
    h.bodies[2]->value->provenance.acceptedTimeSeconds=4.9;
    h.seamHistory.future=*h.bodies[0]->publication();
    h.proposedOcean.reset();h.proposedCoast.reset();h.proposedProfile.reset();
    h.engine.refusePair=true;
    const auto refused=h.frame(true);
    require(!refused.recorded && !refused.ocean && h.message.find("older complete ocean")!=std::string::npos,
            "unavailable pair silently selected bootstrap ocean");
    require(h.pairedOcean && h.pairedOcean->provenance.publicationGeneration==304,
            "refusal discarded a previously submitted pair");
    h.frame(true);
    require(!h.retryRetainedPair,"failed retained recovery monopolized later candidate attempts");
    h.engine.refusePair=false;
    require(h.frame(true).ocean->publicationGeneration==304,"temporary refusal permanently lost retained selection");

    auto& renderer=h.surfaces[0]; const auto p=*h.pairedOcean;
    const auto expected=renderer.temporal_->current->generation;
    auto schema=p.fields[0].schema;
    require(renderer.retainedSurfaceGeneration(p,schema,false)==expected,"committed derivative identity was not reusable");
    require(!renderer.retainedSurfaceGeneration(p,schema,true),"old-device derivative was admitted");
    require(!renderer.retainedSurfaceGeneration(p,water::FieldSchema::RippleHeightF32V1,false),
            "different field schema reused a stale derivative");
    renderer.particleRepresentation_=water::ParticleRepresentation::Droplets;
    require(!renderer.retainedSurfaceGeneration(p,schema,false),"changed representation reused a stale derivative");
    renderer.particleRepresentation_=water::ParticleRepresentation::Surface;
    for(unsigned field=0;field<9;++field) {
        auto changed=p;
        auto& v=changed.provenance;
        switch(field) {
        case 0:++v.instanceId;break;case 1:++v.resetEpoch;break;
        case 2:++v.deviceGeneration;break;case 3:++v.transportGeneration;break;
        case 4:++v.domainGeneration;break;case 5:++v.publicationGeneration;break;
        case 6:v.implementationId+="changed";break;case 7:v.configurationId+="changed";break;
        case 8:changed.domain.widthMetres+=1;break;
        }
        require(!renderer.retainedSurfaceGeneration(changed,schema,false),"foreign derivative identity was admitted");
    }
    auto changedProfile=std::make_shared<island::IslandWaterEdgeProfile>(*h.pairedProfile);
    changedProfile->samples[0].attributes[1]=1;
    renderer.setSeamProfile(changedProfile,true);
    require(!renderer.retainedSurfaceGeneration(p,schema,false),"changed wet ownership reused a stale derivative");
    renderer.setSeamProfile(h.pairedProfile,true);
    require(renderer.retainedSurfaceGeneration(p,schema,false)==expected,"restored seam used a speculative generation");

    // A newer complete fallback is also a selected observation. Recovery may
    // not move backwards to an older clipped pair just because its cache exists.
    h.seamHistory.clear();h.engine.refusePair=true;
    h.offer(publication("ocean",600,6.,false),publication("coast",601,6.,false));
    require(h.frame(true).ocean->publicationGeneration==600,"fresh complete fallback was not admitted");
    h.engine.refusePair=false;
    auto complete=h.frame(true);
    require(!complete.pair && complete.ocean->publicationGeneration==600,
            "retained recovery regressed a newer complete fallback");
    h.bodies[0]->value->provenance.resetEpoch++;
    h.frame(true);
    require(!h.pairedOcean && !h.pairedProfile,"reset retained an incompatible pair");
}

void horizonAdmissionContracts() {
    for(bool paired:{false,true})for(bool throws:{false,true})for(bool submitted:{false,true}) {
        Host h;
        h.bodies[0]=std::make_unique<Body>(Body{publication("ocean",26,.01667,false)});
        require(h.frame(true).recorded,"initial complete ocean was not admitted");
        if(paired) {
            h.offer(publication("ocean",217,3.18,true),publication("coast",223,3.18,true));
            require(h.frame(true).pair,"initial horizon-qualified pair was not admitted");
        }
        const auto oldOcean=h.surfaces[0].temporal_->current;
        const auto oldCoast=h.surfaces[2].temporal_->current;
        const auto oldComplete=h.fullOceanRenderer.temporal_->current;
        if(paired)h.offer(publication("ocean",300,3.3,true),publication("coast",301,3.3,true));
        else h.bodies[0]->value=publication("ocean",300,3.3,false);
        h.engine.preservePrefix=true;
        h.horizon.refuse=!throws;h.horizon.raise=throws;
        std::optional<FrameResult> refused;
        try {
            refused=h.frame(submitted);
        } catch(const std::runtime_error& e) {
            require(throws && std::string(e.what())=="controlled horizon refusal","unexpected horizon exception");
            h.engine.loop.settle(submitted);
        }
        require(bool(refused)==!throws,"horizon exception was swallowed");
        if(refused) {
            require(!refused->recorded && !refused->pair && !refused->ocean && !refused->coast &&
                    !refused->drawn && !refused->observation && !refused->inspection,
                    "horizon refusal published partial ocean facts");
            require(refused->diagnostic.horizonAttempted && !refused->diagnostic.horizonDrawSucceeded &&
                    refused->diagnostic.transactionAttempted && !refused->diagnostic.transactionAdmitted,
                    "horizon refusal diagnostics misreported transaction");
        }
        require(h.draw.m_items==std::vector<std::string>{"unrelated"},"horizon refusal retained partial ocean draws");
        require(h.draw.m_drawSelectionScope==nullptr,"horizon refusal left a recording scope alive");
        require(h.horizon.settled==1 && h.engine.loop.callbacks.empty(),"horizon refusal lost native cleanup");
        const auto unchanged=[](const auto& current,const auto& previous) {
            return bool(current)==bool(previous) && (!current ||
                (current->generation==previous->generation && current->ring==previous->ring &&
                 current->provenance.publicationGeneration==previous->provenance.publicationGeneration &&
                 current->provenance.acceptedTimeSeconds==previous->provenance.acceptedTimeSeconds));
        };
        require(unchanged(h.surfaces[0].temporal_->current,oldOcean) && unchanged(h.surfaces[2].temporal_->current,oldCoast) &&
                unchanged(h.fullOceanRenderer.temporal_->current,oldComplete),"horizon refusal promoted unselected ocean history");
        require(h.fullOceanFallback && h.fullOceanFallback->provenance.publicationGeneration==26,
                "horizon refusal replaced complete fallback metadata");
        require(bool(h.pairedOcean)==paired && (!paired || h.pairedOcean->provenance.publicationGeneration==217),
                "horizon refusal replaced submitted pair metadata");
        h.horizon.refuse=h.horizon.raise=false;
        if(paired && !throws)require(h.frame(true).ocean->publicationGeneration==217,
                                    "horizon refusal lost bounded retained-pair recovery");
        if(paired)h.offer(publication("ocean",400,4.,true),publication("coast",401,4.,true));
        else h.bodies[0]->value=publication("ocean",400,4.,false);
        const auto resumed=h.frame(true);
        require(resumed.recorded && resumed.ocean && resumed.ocean->publicationGeneration==400,
                "horizon refusal prevented later complete ocean progress");
        require(resumed.pair==paired && resumed.drawn && resumed.observation && resumed.inspection,
                "complete observation did not publish all selected facts");
    }
}

void drawSelectionContracts() {
    const auto record=[](Host& h,water::WaterSurfaceRenderer& ocean,water::WaterSurfaceRenderer& coast,
                         const water::WaterPublication& a,const water::WaterPublication& b) {
        auto profile=std::make_shared<island::IslandWaterEdgeProfile>();
        profile->source=a.provenance;profile->coverage.oceanDomain=a.domain;
        profile->coastInstanceId=b.provenance.instanceId;profile->coastDomainGeneration=b.provenance.domainGeneration;
        profile->coastAcceptedTimeSeconds=b.provenance.acceptedTimeSeconds;profile->samples.resize(4);
        ocean.setSeamProfile(profile,true);coast.setSeamProfile(profile,false);
        return water::WaterSurfaceRenderer::drawSeamPair(h.engine,h.draw,ocean,a,coast,b,0,0);
    };
    {
        Host h;
        const auto a=publication("ocean",680,6.8,false),b=publication("coast",681,6.8,false);
        require(record(h,h.surfaces[0],h.surfaces[2],a,b),"first pair attempt was refused");
        const auto draws=h.draw.m_items.size(),callbacks=h.engine.loop.callbacks.size();
        require(!record(h,h.surfaces[0],h.surfaces[2],a,b),"same-attempt pair recorded twice");
        require(h.draw.m_items.size()==draws && h.engine.loop.callbacks.size()==callbacks,
                "same-attempt rejection changed deferred work");
        h.engine.loop.settle(true);
        ++h.engine.attempt;h.engine.publicationInFrame.clear();
        require(record(h,h.surfaces[0],h.surfaces[2],a,b),"later pair attempt was refused");
        h.engine.loop.settle(true);
    }
    // Submission still settles every retained native callback after an outer
    // recording rollback. Only the unselected semantic history must be refused.
    for(bool throws:{false,true}) {
        Host h;unsigned settled=0;
        const auto a=publication("ocean",700,7.,false),b=publication("coast",701,7.,false);
        try {
            const bool selected=h.draw.tryAtomicOwnedDraws([&] {
                require(record(h,h.surfaces[0],h.surfaces[2],a,b),"inner pair did not record");
                h.engine.loop.enqueueSubmitCommit([&](bool){++settled;});
                if(throws)throw std::runtime_error("controlled outer rollback");
                return false;
            });
            require(!selected,"outer refusal reported selection");
        } catch(const std::runtime_error& e) {
            require(throws && std::string(e.what())=="controlled outer rollback","unexpected recording exception");
        }
        require(h.draw.m_items.empty() && !h.engine.loop.callbacks.empty(),"rollback discarded cleanup or retained draws");
        require(h.draw.m_drawSelectionScope==nullptr,"recording scope escaped its stack lifetime");
        h.engine.loop.settle(true);
        require(!h.surfaces[0].temporal_->current && !h.surfaces[2].temporal_->current,
                "outer rollback promoted unselected water history");
        require(settled==1 && h.engine.loop.callbacks.empty(),"native cleanup was not settled exactly once");
    }
    for(unsigned mode=0;mode<5;++mode) {
        Host h;water::WaterSurfaceRenderer candidateOcean,candidateCoast;
        unsigned settled=0;bool candidateSelected=false;
        const auto a=publication("ocean",800,8.,false),b=publication("coast",801,8.,false);
        const auto c=publication("ocean",802,8.1,false),d=publication("coast",803,8.1,false);
        const auto alternatives=[&] {
            return h.draw.tryOwnedAlternatives([&] {
                h.engine.loop.enqueueSubmitCommit([&](bool){++settled;});
                const bool drawn=record(h,h.surfaces[0],h.surfaces[2],a,b);
                if(mode==4)throw std::runtime_error("controlled alternative rollback");
                return drawn;
            },[&] {
                h.engine.loop.enqueueSubmitCommit([&](bool){++settled;});
                const bool drawn=record(h,candidateOcean,candidateCoast,c,d);
                if(mode==3)throw std::runtime_error("controlled alternative rollback");
                return drawn && mode!=0;
            },candidateSelected);
        };
        try {
            if(mode==2)require(!h.draw.tryAtomicOwnedDraws([&]{require(alternatives(),"nested alternatives failed");return false;}),
                               "outer alternatives rollback reported selection");
            else require(alternatives(),"draw alternatives failed");
            require(mode<3,"alternative recording exception was swallowed");
        } catch(const std::runtime_error& e) {
            require(mode>=3 && std::string(e.what())=="controlled alternative rollback","unexpected alternative exception");
        }
        require(h.draw.m_drawSelectionScope==nullptr,"alternative left a dangling recording scope");
        h.engine.loop.settle(true);
        require(bool(h.surfaces[0].temporal_->current)==(mode==0) &&
                bool(h.surfaces[2].temporal_->current)==(mode==0),"replaced fallback promoted water history");
        require(bool(candidateOcean.temporal_->current)==(mode==1) &&
                bool(candidateCoast.temporal_->current)==(mode==1),"candidate selection ignored sibling or parent rollback");
        require(settled==(mode==4?1u:2u),"selection canceled native alternative cleanup");
    }
}
struct ParticleRejection {
    std::shared_ptr<unsigned> count=std::make_shared<unsigned>(0);
    void reject()const noexcept{++*count;}
};
bool queueParticleCleanup(Engine& engine,const ParticleRejection& reject) {
    // Snapshot and blend use this same actual production rejection callback.
#include "active_particle_cleanup.inc"
    return true;
}
using ParticleSample=water::WaterSurfaceRenderer::TemporalState::Sample;
bool sameParticleSample(const std::optional<ParticleSample>& a,const std::optional<ParticleSample>& b) {
    if(bool(a)!=bool(b))return false;
    return !a || (water::sameLineage(a->provenance,b->provenance) && a->provenance.publicationGeneration==b->provenance.publicationGeneration &&
        a->provenance.acceptedTimeSeconds==b->provenance.acceptedTimeSeconds &&
        a->provenance.acceptedSteps==b->provenance.acceptedSteps && water::sameDomain(a->domain,b->domain) &&
        a->schema==b->schema && a->generation==b->generation && a->seamRevision==b->seamRevision &&
        a->representation==b->representation && a->ring==b->ring && a->seamShape==b->seamShape &&
        a->pairToken==b->pairToken && a->particleCount==b->particleCount &&
        a->coastalResidual==b->coastalResidual && a->seamProfile==b->seamProfile);
}
water::WaterPublication particlePublication(bool methods,std::uint64_t id=100) {
    auto p=publication("lake",id,double(id)/10,false);
    p.provenance.implementationId=methods?"methods.particle":"gallery.particle";
    p.provenance.configurationId=p.provenance.implementationId;
    auto& field=p.fields.front();field.width=8;field.height=1;field.role=water::FieldRole::Particles;
    field.schema=methods?water::FieldSchema::ParticleStablePositionF32x4V1:water::FieldSchema::GalleryParticlePositionF32x4V1;
    return p;
}
void seedParticleHistory(water::WaterSurfaceRenderer& renderer,bool methods=false) {
    const auto p=particlePublication(methods,80),q=particlePublication(methods,90);
    ParticleSample older{},current{};
    older.provenance=p.provenance;older.domain=p.domain;older.schema=p.fields.front().schema;
    older.generation=700;older.particleCount=8;older.representation=renderer.particleRepresentation_;
    current=older;current.provenance=q.provenance;current.generation=800;
    renderer.temporal_->previous=older;renderer.temporal_->current=current;
    renderer.generation_=900;renderer.seamRevision_=42;
}
ParticleSample preparedParticleSample(const water::WaterSurfaceRenderer& renderer,const water::WaterPublication& p) {
    ParticleSample expected{};
    expected.provenance=p.provenance;expected.domain=p.domain;expected.schema=p.fields.front().schema;
    expected.generation=900;expected.seamRevision=42;expected.representation=renderer.particleRepresentation_;
    expected.ring=1;expected.particleCount=8;
    return expected;
}
void particleHistoryContracts() {
    for(auto representation:{water::ParticleRepresentation::Surface,water::ParticleRepresentation::Droplets})
        for(bool methods:{false,true})for(bool submitted:{false,true})for(bool drawn:{false,true})for(bool retained:{false,true}) {
        Engine engine;Draw draw;draw.m_engine=&engine;
        water::WaterSurfaceRenderer renderer;renderer.particleRepresentation_=representation;seedParticleHistory(renderer,methods);
        const auto oldCurrent=renderer.temporal_->current,oldPrevious=renderer.temporal_->previous;
        const auto p=particlePublication(methods);ParticleRejection snapshot,blend;
        std::weak_ptr<bool> drawnOwner;
        const bool selected=draw.tryAtomicOwnedDraws([&] {
            require(queueParticleCleanup(engine,snapshot) && queueParticleCleanup(engine,blend),"particle cleanup registration failed");
            auto flag=renderer.prepareParticleHistory(engine,draw,p,false);
            require(bool(flag),"particle history registration failed");drawnOwner=flag;*flag=drawn;
            draw.m_items.push_back("particle");return retained;
        });
        require(selected==retained && draw.m_drawSelectionScope==nullptr,"particle selection outlived its recording scope");
        require(!drawnOwner.expired() && engine.loop.callbacks.size()==3,"particle deferred commit lost owned values");
        engine.loop.settle(submitted);
        const bool promotes=submitted && drawn && retained;
        require(sameParticleSample(renderer.temporal_->current,promotes?std::optional(preparedParticleSample(renderer,p)):oldCurrent) &&
                sameParticleSample(renderer.temporal_->previous,promotes?oldCurrent:oldPrevious),
                "particle eligibility matrix promoted rejected history");
        require(*snapshot.count==(submitted?0u:1u) && *blend.count==(submitted?0u:1u) &&
                engine.loop.settledCallbacks==3 && engine.loop.callbacks.empty(),"particle selection gated native cleanup");
        require(drawnOwner.expired(),"particle callback retained values after settlement");
        engine.loop.settle(submitted);
        require(engine.loop.settledCallbacks==3,"particle callbacks settled more than once");
    }
    // Actual nested/alternative transactions, not a synthetic selection flag.
    for(auto representation:{water::ParticleRepresentation::Surface,water::ParticleRepresentation::Droplets}) {
        for(bool throws:{false,true}) {
            Engine engine;Draw draw;draw.m_engine=&engine;water::WaterSurfaceRenderer renderer;
            renderer.particleRepresentation_=representation;seedParticleHistory(renderer);
            const auto oldCurrent=renderer.temporal_->current,oldPrevious=renderer.temporal_->previous;
            ParticleRejection cleanup;
            try {
                require(!draw.tryAtomicOwnedDraws([&] {
                    require(draw.tryAtomicOwnedDraws([&] {
                        require(queueParticleCleanup(engine,cleanup),"nested particle cleanup registration failed");
                        auto flag=renderer.prepareParticleHistory(engine,draw,particlePublication(false),false);
                        require(bool(flag),"nested particle commit registration failed");*flag=true;
                        draw.m_items.push_back("particle");return true;
                    }),"nested particle draw failed");
                    if(throws)throw std::runtime_error("controlled particle rollback");
                    return false;
                }),"particle parent refusal retained selection");
                require(!throws,"particle rollback exception was swallowed");
            } catch(const std::runtime_error& e) {
                require(throws && std::string(e.what())=="controlled particle rollback","unexpected particle rollback exception");
            }
            require(draw.m_items.empty() && draw.m_drawSelectionScope==nullptr,"particle parent rollback retained draws or scope");
            engine.loop.settle(true);
            require(sameParticleSample(renderer.temporal_->current,oldCurrent) && sameParticleSample(renderer.temporal_->previous,oldPrevious),
                    "particle parent rollback promoted history");
            require(engine.loop.settledCallbacks==2 && *cleanup.count==0,"particle parent rollback lost submitted cleanup");
        }
        for(unsigned mode=0;mode<5;++mode) {
            Engine engine;Draw draw;draw.m_engine=&engine;water::WaterSurfaceRenderer fallback,candidate;
            fallback.particleRepresentation_=candidate.particleRepresentation_=representation;
            seedParticleHistory(fallback);seedParticleHistory(candidate);
            const auto oldCurrent=fallback.temporal_->current,oldPrevious=fallback.temporal_->previous;
            const auto a=particlePublication(false,100),b=particlePublication(false,101);
            ParticleRejection cleanup;bool selected=false;
            const auto record=[&](water::WaterSurfaceRenderer& renderer,const water::WaterPublication& p) {
                require(queueParticleCleanup(engine,cleanup),"alternative particle cleanup registration failed");
                auto flag=renderer.prepareParticleHistory(engine,draw,p,false);
                require(bool(flag),"alternative particle commit registration failed");*flag=true;
                draw.m_items.push_back(p.provenance.bodyId);return true;
            };
            const auto alternatives=[&] {
                return draw.tryOwnedAlternatives([&] {
                    const bool drawn=record(fallback,a);
                    if(mode==4)throw std::runtime_error("controlled particle alternative");
                    return drawn;
                },[&] {
                    const bool drawn=record(candidate,b);
                    if(mode==3)throw std::runtime_error("controlled particle alternative");
                    return drawn && mode!=0;
                },selected);
            };
            try {
                if(mode==2)require(!draw.tryAtomicOwnedDraws([&]{require(alternatives(),"particle alternatives failed");return false;}),
                                   "particle alternative parent refusal retained selection");
                else require(alternatives(),"particle alternatives failed");
                require(mode<3,"particle alternative exception was swallowed");
            } catch(const std::runtime_error& e) {
                require(mode>=3 && std::string(e.what())=="controlled particle alternative","unexpected particle alternative exception");
            }
            require(draw.m_drawSelectionScope==nullptr,"particle alternative left a dangling scope");
            engine.loop.settle(true);
            require(sameParticleSample(fallback.temporal_->current,mode==0?std::optional(preparedParticleSample(fallback,a)):oldCurrent) &&
                    sameParticleSample(fallback.temporal_->previous,mode==0?oldCurrent:oldPrevious),"replaced particle fallback promoted history");
            require(sameParticleSample(candidate.temporal_->current,mode==1?std::optional(preparedParticleSample(candidate,b)):oldCurrent) &&
                    sameParticleSample(candidate.temporal_->previous,mode==1?oldCurrent:oldPrevious),"particle candidate ignored parent or sibling selection");
            require(engine.loop.settledCallbacks==(mode==4?2u:4u) && *cleanup.count==0,"particle alternative selection canceled cleanup");
        }
        for(bool held:{false,true})for(bool submitted:{false,true}) {
            Engine engine;Draw draw;draw.m_engine=&engine;water::WaterSurfaceRenderer renderer;
            renderer.particleRepresentation_=representation;seedParticleHistory(renderer);
            const auto oldCurrent=renderer.temporal_->current,oldPrevious=renderer.temporal_->previous;
            const auto p=particlePublication(false,held?90:100);ParticleRejection cleanup;
            require(queueParticleCleanup(engine,cleanup),"independent particle cleanup registration failed");
            auto flag=renderer.prepareParticleHistory(engine,draw,p,held);
            require(bool(flag),"independent particle commit registration failed");*flag=true;
            require(engine.loop.callbacks.size()==(held?1u:2u),"held particle sample queued history promotion");
            engine.loop.settle(submitted);
            const bool promotes=!held && submitted;
            require(sameParticleSample(renderer.temporal_->current,promotes?std::optional(preparedParticleSample(renderer,p)):oldCurrent) &&
                    sameParticleSample(renderer.temporal_->previous,promotes?oldCurrent:oldPrevious),"independent or held particle history changed incorrectly");
            require(engine.loop.settledCallbacks==(held?1u:2u) && *cleanup.count==(submitted?0u:1u),"held particle work lost cleanup");
        }
    }
}
int main() {
    try {scenarios();drawSelectionContracts();horizonAdmissionContracts();particleHistoryContracts();std::cout<<"Active water fallback: PASS "<<checks<<" checks\n";}
    catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 1;}
}

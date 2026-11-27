#include "mgfx/EmissionFrameSample.h"
#include "mgfx/DrawQueue.h"
#include "mgfx/vk/CaptureLifecycle.h"

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

using mgfx::EmissionFrameSample;
namespace {
void check(bool value,std::string_view why) {
    if(!value){std::cerr<<"emission frame sample: "<<why<<'\n';std::exit(1);}
}
bool sameBits(const EmissionFrameSample& a,const EmissionFrameSample& b) {
    if(a.count!=b.count || std::bit_cast<std::uint64_t>(a.logicalSeconds)!=std::bit_cast<std::uint64_t>(b.logicalSeconds))return false;
    for(std::size_t i=0;i<a.contentIds.size();++i) {
        const auto& ap=a.pathTravels[i];const auto& bp=b.pathTravels[i];
        const auto& ao=a.offsets[i];const auto& bo=b.offsets[i];
        if(a.contentIds[i]!=b.contentIds[i] || std::bit_cast<std::uint32_t>(a.gains[i])!=std::bit_cast<std::uint32_t>(b.gains[i]) ||
           ap.enabled!=bp.enabled || ap.closedLoop!=bp.closedLoop ||
           std::bit_cast<std::uint32_t>(ap.phase)!=std::bit_cast<std::uint32_t>(bp.phase) ||
           std::bit_cast<std::uint32_t>(ap.amplitude)!=std::bit_cast<std::uint32_t>(bp.amplitude) ||
           std::bit_cast<std::uint32_t>(ap.halfWindow)!=std::bit_cast<std::uint32_t>(bp.halfWindow) ||
           ao.enabled!=bo.enabled || std::bit_cast<std::uint32_t>(ao.x)!=std::bit_cast<std::uint32_t>(bo.x) ||
           std::bit_cast<std::uint32_t>(ao.y)!=std::bit_cast<std::uint32_t>(bo.y))return false;
    }
    return true;
}
void reject(EmissionFrameSample& sample,std::uint64_t id,double time,float gain,std::string_view why) {
    const auto before=sample;check(!sample.add(id,time,gain) && sameBits(sample,before),why);
}
void offsetChecks() {
    using mgfx::EmissionOffsetSample;
    const auto inf=std::numeric_limits<float>::infinity();
    const auto nan=std::numeric_limits<float>::quiet_NaN();
    const mgfx::EmissionPathTravelSample path{true,.25f,.4f,.1f,true};
    const EmissionOffsetSample edge{true,.15f,-.075f};
    check(EmissionOffsetSample{}.empty() && !EmissionOffsetSample{}.valid(),"empty offset");
    check(edge.valid() && !edge.empty(),"offset inclusive boundaries");
    check((EmissionOffsetSample{true,-.15f,.075f}).valid(),"opposite offset boundaries");
    check(!(EmissionOffsetSample{false,-0.f,0.f}).empty(),"disabled negative zero is not empty");
    check((EmissionOffsetSample{true,-0.f,0.f}).valid(),"enabled signed zero");
    EmissionFrameSample s;
    auto rejectOffset=[&](std::uint64_t id,double time,mgfx::EmissionPathTravelSample p,EmissionOffsetSample o,std::string_view why) {
        const auto before=s;
        check(!s.add(id,time,1.f,p,o) && sameBits(s,before),why);
    };
    rejectOffset(1,2,{}, {false,0.f,-0.f},"disabled dirty offset");
    rejectOffset(1,2,{}, {false,.01f,0.f},"disabled nonzero offset");
    rejectOffset(1,2,{}, {true,nan,0.f},"NaN offset");
    rejectOffset(1,2,{}, {true,0.f,inf},"infinite offset");
    rejectOffset(1,2,{}, {true,std::nextafter(.15f,inf),0.f},"x above bound");
    rejectOffset(1,2,{}, {true,std::nextafter(-.15f,-inf),0.f},"x below bound");
    rejectOffset(1,2,{}, {true,0.f,std::nextafter(.075f,inf)},"y above bound");
    rejectOffset(1,2,{}, {true,0.f,std::nextafter(-.075f,-inf)},"y below bound");
    rejectOffset(1,2,path,edge,"path and offset on same entry");
    check(s.add(30,2,1.5f,{},edge) && s.add(10,2,.5f) && s.add(20,2,2.f,path),"mixed pulse offset and path entries");
    check(s.valid() && s.hasOffsets() && s.hasPathTravel() && s.contentIds[0]==10 && s.gains[0]==.5f &&
          s.contentIds[1]==20 && s.pathTravels[1]==path && s.offsets[1].empty() &&
          s.contentIds[2]==30 && s.gains[2]==1.5f && s.offsets[2]==edge && s.pathTravels[2].empty(),
          "sorted offsets retain their associated ID and gain");
    rejectOffset(30,2,{}, {true,0.f,0.f},"duplicate offset ID is atomic");
    rejectOffset(40,std::nextafter(2.0,std::numeric_limits<double>::infinity()),{},edge,"mixed offset clock is atomic");
    auto bad=s;bad.offsets[7]={true,0.f,0.f};
    check(!bad.valid(),"enabled offset tail rejected");
    const auto before=bad;check(!bad.add(40,2,1) && sameBits(bad,before),"dirty offset tail insertion atomic");
    bad=s;bad.offsets[7].x=-0.f;check(!bad.valid(),"negative-zero offset tail rejected");
    bad={};bad.offsets[7].y=-0.f;check(!bad.empty() && !bad.valid(),"dirty empty offset tail");
    bad=s;bad.offsets[1]=edge;check(!bad.valid(),"existing path and offset rejected");
    bad=s;bad.offsets[2].x=nan;check(!bad.valid(),"existing invalid offset rejected");
    const auto invalid=bad;check(!bad.add(40,2,1) && sameBits(bad,invalid),"invalid existing offset insertion atomic");
    bad={};bad.count=9;bad.offsets[7]=edge;check(bad.hasOffsets(),"offset scan bounded by storage");
}
void lifecycleChecks() {
    using namespace mgfx::vk;
    constexpr std::array<std::uint8_t,16> pixels{};
    const CaptureResult image{2,2,VK_FORMAT_R8G8B8A8_UNORM,nullptr};
    EmissionFrameSample first;check(first.add(30,1.25,1.2f) && first.add(10,1.25,1.1f),"lifecycle sample");
    mgfx::DigitalPanelFrameSample panels;check(panels.add(5,1.25),"lifecycle digital sample");
    {
        CaptureLifecycle life(2);CaptureOutcome a{},b{};unsigned called=0;
        check(life.request([&](const auto& out){a=out;++called;})==CaptureAdmission::Accepted,"first capture admission");
        auto mixed=first;mixed.logicalSeconds=2;
        check(!life.beginRecording(0,image,{},panels,mixed) && life.queued(),"mixed clock accepted or request consumed");
        auto malformed=first;malformed.contentIds[7]=1;
        check(!life.beginRecording(0,image,{},panels,malformed) && life.queued(),"malformed emission accepted");
        check(life.prepareReadback(0,image,VK_IMAGE_USAGE_TRANSFER_SRC_BIT,false,{},panels,first)==16,"first readback recording");
        life.complete(0,pixels.data());check(called==0,"unsubmitted sample completed");life.markSubmitted(0);
        auto next=first;next.logicalSeconds=2.5;auto laterPanels=panels;laterPanels.logicalSeconds=2.5;
        check(life.request([&](const auto& out){b=out;++called;})==CaptureAdmission::Accepted,"second capture admission");
        check(life.beginRecording(1,image,{},laterPanels,next),"second readback recording");life.markSubmitted(1);
        next.contentIds[0]=99;laterPanels.contentIds[0]=99;
        life.complete(1,pixels.data());life.complete(0,pixels.data());
        check(called==2 && a.status==CaptureStatus::Completed && a.submitted && a.emission==first && a.digitalPanels==panels,
              "first slot lost queued emission");
        check(b.status==CaptureStatus::Completed && b.submitted && b.emission.contentIds[0]==10 &&
              b.emission.logicalSeconds==2.5 && b.digitalPanels.contentIds[0]==5,"later slot lost its snapshot");
    }
    for(bool submitted:{false,true}) {
        CaptureLifecycle life(1);CaptureOutcome outcome{};unsigned called=0;
        check(life.request([&](const auto& out){outcome=out;++called;})==CaptureAdmission::Accepted,"cancel admission");
        check(life.beginRecording(0,image,{},panels,first),"cancel recording");if(submitted)life.markSubmitted(0);
        life.stop();check(called==1 && outcome.status==CaptureStatus::Cancelled && outcome.submitted==submitted &&
                          outcome.emission.empty() && outcome.digitalPanels.empty(),"cancel exposed frame samples");
    }
    {
        CaptureLifecycle life(1);CaptureOutcome outcome{};
        check(life.request([&](const auto& out){outcome=out;})==CaptureAdmission::Accepted,"failed admission");
        check(life.beginRecording(0,image,{},panels,first),"failed recording");life.markSubmitted(0);life.complete(0,nullptr);
        check(outcome.status==CaptureStatus::Failed && outcome.submitted && outcome.emission.empty() &&
              outcome.digitalPanels.empty(),"failed readback exposed samples");
    }
    {
        CaptureLifecycle life(1);CaptureOutcome outcome{};
        check(life.request([&](const auto& out){outcome=out;})==CaptureAdmission::Accepted,"static admission");
        check(life.beginRecording(0,image),"static recording");life.markSubmitted(0);life.complete(0,pixels.data());
        check(outcome.status==CaptureStatus::Completed && outcome.emission.empty() && outcome.digitalPanels.empty(),"static capture changed");
    }
    {
        CaptureLifecycle life(1);mgfx::DigitalPanelFrameSample negative;EmissionFrameSample positive;
        check(negative.add(1,-0.0) && positive.add(2,+0.0,1),"signed clock samples");
        check(life.request([](const auto&){})==CaptureAdmission::Accepted,"signed clock admission");
        check(!life.beginRecording(0,image,{},negative,positive) && life.queued(),"different zero time bits admitted");life.stop();
    }
}
void drawChecks() {
    using Queue=mgfx::DrawQueue;Queue::Item item{};
    item.featureFlags=mgfx::pbr::kFeatureFlagNoShadows;item.instanceCount=1;
    check(Queue::emissionCaptureDrawSupported(item),"valid opaque emission draw rejected");
    item.featureFlags|=mgfx::pbr::kFeatureFlagEmissiveScale;
    check(Queue::emissionCaptureDrawSupported(item),"emission scale flag rejected");
    auto bad=item;bad.isCompact=true;check(!Queue::emissionCaptureDrawSupported(bad),"compact draw accepted");
    bad=item;bad.hasSkinning=true;check(!Queue::emissionCaptureDrawSupported(bad),"skinned draw accepted");
    bad=item;bad.translucent=true;check(!Queue::emissionCaptureDrawSupported(bad),"translucent draw accepted");
    bad=item;bad.alphaTestedShadow=true;check(!Queue::emissionCaptureDrawSupported(bad),"alpha-tested draw accepted");
    bad=item;bad.isIndirect=true;check(!Queue::emissionCaptureDrawSupported(bad),"indirect draw accepted");
    bad=item;bad.instanceCount=2;check(!Queue::emissionCaptureDrawSupported(bad),"multi-instance draw accepted");
    bad=item;bad.featureFlags=0;check(!Queue::emissionCaptureDrawSupported(bad),"shadowing draw accepted");
    bad=item;bad.executionClass=mgfx::MaterialExecutionClass::OpaqueUnlit;check(!Queue::emissionCaptureDrawSupported(bad),"non-PBR draw accepted");
}
}
int main() {
    const auto qnan=std::numeric_limits<float>::quiet_NaN();
    const auto inf=std::numeric_limits<float>::infinity();
    const auto dnan=std::numeric_limits<double>::quiet_NaN();
    const auto dinf=std::numeric_limits<double>::infinity();
    constexpr double limit=1099511627776.0;
    EmissionFrameSample s;check(s.empty() && !s.valid(),"default sample");
    reject(s,0,1,1,"zero ID");reject(s,1,dnan,1,"NaN time");reject(s,1,dinf,1,"infinite time");
    reject(s,1,std::nextafter(limit,dinf),1,"time above maximum");
    reject(s,1,std::nextafter(-limit,-dinf),1,"time below minimum");
    reject(s,1,1,qnan,"NaN gain");reject(s,1,1,inf,"infinite gain");
    reject(s,1,1,-.001f,"negative gain");reject(s,1,1,std::nextafter(16.f,inf),"gain above maximum");
    check(s.add(30,1.25,3.f) && s.add(10,1.25,0.f) && s.add(20,1.25,16.f),"valid insert");
    check(s.valid() && !s.empty() && s.count==3 && s.contentIds[0]==10 && s.contentIds[1]==20 && s.contentIds[2]==30 &&
          s.gains[0]==0.f && s.gains[1]==16.f && s.gains[2]==3.f,"sorted ID/gain association");
    auto equal=s;check(equal==s,"default equality");
    reject(s,20,1.25,8,"duplicate ID");
    reject(s,40,std::nextafter(1.25,dinf),1,"mixed exact time");
    for(auto id:{80u,50u,70u,40u,60u})check(s.add(id,1.25,float(id)/10),"capacity insert");
    check(s.valid() && s.count==8 && s.contentIds[0]==10 && s.contentIds[7]==80 &&
          s.gains[3]==4.f && s.gains[7]==8.f,"full sorted sample");
    reject(s,90,1.25,1,"full sample");
    EmissionFrameSample positive,negative;
    check(positive.add(1,limit,0) && positive.valid(),"positive time boundary");
    check(negative.add(1,-limit,16) && negative.valid(),"negative time boundary");
    EmissionFrameSample signs;check(signs.add(1,-0.0,-0.0f) && signs.valid(),"active signed zeros");
    reject(signs,2,+0.0,1,"signed time bits must agree");
    check(signs.add(2,-0.0,1),"matching negative-zero time");
    EmissionFrameSample bad;
    bad.contentIds[2]=42;check(!bad.empty() && !bad.valid(),"dirty empty ID tail");reject(bad,1,0,1,"invalid empty ID tail");
    bad={};bad.gains[7]=1;check(!bad.empty(),"dirty empty gain tail");reject(bad,1,0,1,"invalid empty gain tail");
    bad={};bad.gains[7]=-0.f;check(!bad.empty(),"negative zero gain tail");reject(bad,1,0,1,"negative zero gain tail insertion");
    bad={};bad.logicalSeconds=1;reject(bad,1,0,1,"dirty empty time");
    bad={};check(bad.add(1,5,1) && bad.add(3,5,3),"malformed fixture");
    bad.contentIds[1]=1;check(!bad.valid(),"duplicate existing IDs");reject(bad,4,5,1,"duplicate existing IDs insertion");
    bad.contentIds[1]=3;bad.gains[0]=qnan;check(!bad.valid(),"NaN existing gain");reject(bad,4,5,1,"NaN existing gain insertion");
    bad.gains[0]=1;bad.gains[5]=-0.f;check(!bad.valid(),"invalid gain tail");reject(bad,4,5,1,"invalid gain tail insertion");
    bad.gains[5]=0;bad.logicalSeconds=dnan;check(!bad.valid(),"invalid existing time");reject(bad,4,5,1,"invalid existing time insertion");
    bad={};bad.count=9;check(!bad.valid(),"oversized count");reject(bad,1,0,1,"oversized count insertion");
    offsetChecks();lifecycleChecks();drawChecks();
    std::cout << "emission frame sample, lifecycle and draw admission passed\n";
}

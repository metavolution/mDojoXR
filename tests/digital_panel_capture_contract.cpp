#include "mgfx/DigitalPanelFrameSample.h"
#include "mgfx/vk/CaptureLifecycle.h"
#include <array>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <string_view>

using namespace mgfx;
using namespace mgfx::vk;
static void check(bool ok,std::string_view message) {
    if (!ok) {std::cerr << "digital panel capture: " << message << '\n';std::exit(1);}
}
int main() {
    DigitalPanelFrameSample s;
    check(s.empty() && !s.valid(),"default must mean no recorded panels");
    check(!s.add(0,1),"zero ID accepted");
    check(!s.add(9,std::numeric_limits<double>::quiet_NaN()),"NaN accepted");
    check(!s.add(9,std::numeric_limits<double>::infinity()),"infinity accepted");
    check(!s.add(9,1099511627777.0),"excessive time accepted");
    const float source=12345.678f; const double time=static_cast<double>(source);
    check(s.add(30,time) && s.add(10,time) && s.add(20,time) && s.valid(),"valid sample rejected");
    check(s.contentIds[0]==10 && s.contentIds[1]==20 && s.contentIds[2]==30,"IDs not sorted");
    const auto snapshot=s;
    check(!s.add(20,time) && s==snapshot,"duplicate accepted or mutated sample");
    check(!s.add(40,std::nextafter(time,INFINITY)) && s==snapshot,"mixed time accepted");
    for(auto id:{40u,50u,60u,70u,80u}) check(s.add(id,time),"capacity underflow");
    check(!s.add(90,time) && s.valid(),"panel limit not enforced");
    auto invalid=s;invalid.contentIds[7]=0;check(!invalid.valid(),"missing ID accepted");
    invalid=s;invalid.contentIds[1]=invalid.contentIds[0];check(!invalid.valid(),"duplicate ID accepted");
    invalid=s;invalid.count=9;check(!invalid.valid(),"excess count accepted");
    invalid=snapshot;invalid.contentIds[7]=77;check(!invalid.valid(),"nonzero unused ID accepted");
    DigitalPanelFrameSample negative;
    check(negative.add(1,-1099511627776.0) && negative.valid(),"bounded negative time rejected");
    DigitalPanelFrameSample signs;check(signs.add(1,-0.0),"negative zero rejected");
    check(!signs.add(2,0.0),"different exact double bit pattern accepted");
    DigitalPanelFrameSample foreign;check(foreign.add(10,time) && foreign.add(20,time) && foreign.add(31,time),"foreign sample construction");
    check(foreign!=snapshot,"foreign set not distinguishable from expected artifact IDs");
    constexpr std::array<std::uint8_t,16> pixels{};
    const CaptureResult image{2,2,VK_FORMAT_R8G8B8A8_UNORM,nullptr};
    {
        CaptureLifecycle lifecycle(2); CaptureOutcome first{},second{};unsigned calls=0;
        check(lifecycle.request([&](const auto& out){first=out;++calls;})==CaptureAdmission::Accepted,"first admission");
        check(lifecycle.prepareReadback(0,image,VK_IMAGE_USAGE_TRANSFER_SRC_BIT,false,{},snapshot)==16,"first recording");
        lifecycle.markSubmitted(0);
        auto later=snapshot;later.logicalSeconds+=5;
        check(lifecycle.request([&](const auto& out){second=out;++calls;})==CaptureAdmission::Accepted,"second admission");
        check(lifecycle.beginRecording(1,image,{},later),"second recording");lifecycle.markSubmitted(1);
        later.contentIds[0]=999; // Pending slot owns its exact prior value.
        lifecycle.complete(1,pixels.data());lifecycle.complete(0,pixels.data());
        check(calls==2 && first.status==CaptureStatus::Completed && first.submitted && first.digitalPanels==snapshot,"first slot lost its sample");
        check(second.status==CaptureStatus::Completed && second.submitted && second.digitalPanels.logicalSeconds==time+5 && second.digitalPanels.contentIds[0]==10,"second slot lost its sample");
    }
    {
        CaptureLifecycle lifecycle(1);CaptureOutcome cancelled{};
        check(lifecycle.request([&](const auto& out){cancelled=out;})==CaptureAdmission::Accepted,"cancellation admission");
        check(lifecycle.beginRecording(0,image,{},snapshot),"cancellation recording");
        lifecycle.stop();check(cancelled.status==CaptureStatus::Cancelled && !cancelled.submitted && cancelled.digitalPanels.empty(),"unsubmitted sample leaked");
    }
    {
        CaptureLifecycle lifecycle(1);CaptureOutcome cancelled{};
        check(lifecycle.request([&](const auto& out){cancelled=out;})==CaptureAdmission::Accepted,"submitted cancellation admission");
        check(lifecycle.beginRecording(0,image,{},snapshot),"submitted cancellation recording");lifecycle.markSubmitted(0);
        lifecycle.stop();check(cancelled.status==CaptureStatus::Cancelled && cancelled.submitted && cancelled.digitalPanels.empty(),"cancelled sample leaked");
    }
    {
        CaptureLifecycle lifecycle(1);CaptureOutcome failed{};
        check(lifecycle.request([&](const auto& out){failed=out;})==CaptureAdmission::Accepted,"failure admission");
        auto malformed=snapshot;malformed.contentIds[7]=2;
        check(!lifecycle.beginRecording(0,image,{},malformed),"malformed receipt admitted");
        check(lifecycle.beginRecording(0,image,{},snapshot),"queued request lost after malformed receipt");lifecycle.markSubmitted(0);
        lifecycle.complete(0,nullptr);check(failed.status==CaptureStatus::Failed && failed.submitted && failed.digitalPanels.empty(),"failed readback exposed sample");
    }
    {
        CaptureLifecycle lifecycle(1);CaptureOutcome stat{};
        check(lifecycle.request([&](const auto& out){stat=out;})==CaptureAdmission::Accepted,"static admission");
        check(lifecycle.beginRecording(0,image),"static recording");lifecycle.markSubmitted(0);lifecycle.complete(0,pixels.data());
        check(stat.status==CaptureStatus::Completed && stat.digitalPanels.empty(),"static default changed");
    }
    std::cout << "digital panel frame sample and capture lifecycle passed\n";
}

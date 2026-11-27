#include "mgfx/vk/FrameTiming.h"
#include <cstdlib>
#include <iostream>
#include <type_traits>

using namespace mgfx::vk;
namespace {
void require(bool value,const char* message) {
    if(!value){std::cerr<<"recorded view origins: "<<message<<'\n';std::exit(1);}
}
constexpr bool originsContract() {
    RecordedViewOrigins origins{};
    if(origins.complete() || origins.eyes[0]!=RecordedViewOrigin::Unknown ||
       origins.eyes[1]!=RecordedViewOrigin::Unknown)return false;
    if(resolvedViewOrigin(false,false,true,RecordedViewOrigin::Unknown)!=RecordedViewOrigin::DesktopCamera ||
       resolvedViewOrigin(true,true,true,RecordedViewOrigin::LiveOpenXr)!=RecordedViewOrigin::LiveOpenXr ||
       resolvedViewOrigin(true,true,true,RecordedViewOrigin::SyntheticDiagnostic)!=RecordedViewOrigin::SyntheticDiagnostic ||
       resolvedViewOrigin(true,true,true,RecordedViewOrigin::Unknown)!=RecordedViewOrigin::Unknown ||
       resolvedViewOrigin(true,true,true,RecordedViewOrigin::DesktopCamera)!=RecordedViewOrigin::Unknown ||
       resolvedViewOrigin(true,false,true,RecordedViewOrigin::LiveOpenXr)!=RecordedViewOrigin::Unknown ||
       resolvedViewOrigin(false,true,true,RecordedViewOrigin::LiveOpenXr)!=RecordedViewOrigin::Unknown ||
       resolvedViewOrigin(false,false,false,RecordedViewOrigin::Unknown)!=RecordedViewOrigin::Unknown)return false;
    origins.viewCount=2;
    origins.eyes={RecordedViewOrigin::LiveOpenXr,RecordedViewOrigin::SyntheticDiagnostic};
    if(!origins.complete() || origins.eyes[0]==origins.eyes[1])return false;
    origins.eyes[1]=RecordedViewOrigin::Unknown;
    if(origins.complete())return false;
    origins.eyes[1]=static_cast<RecordedViewOrigin>(255);
    if(origins.complete())return false;
    origins.eyes[1]=RecordedViewOrigin::Unknown;
    origins.viewCount=1;
    if(!origins.complete())return false;
    origins.eyes[1]=RecordedViewOrigin::LiveOpenXr;
    if(origins.complete())return false; // trailing stale eye must not be attributed
    origins.viewCount=3;
    return !origins.complete();
}
static_assert(originsContract());
static_assert(std::is_trivially_copyable_v<RecordedViewOrigins>);
}
int main() {
    FrameTimingSample attempt{};
    require(!attempt.sampled && !attempt.submitted && !attempt.viewOrigins.complete(),"fresh attempt must be unknown");
    attempt.sampled=true;
    attempt.viewOrigins={1,{RecordedViewOrigin::DesktopCamera,RecordedViewOrigin::Unknown}};
    require(attempt.viewOrigins.complete() && !attempt.submitted,"known origin alone is not submission");
    attempt={};
    require(!attempt.viewOrigins.complete() && attempt.viewOrigins.viewCount==0,"attempt reset retained an origin");
    std::cout<<"recorded view origins contract passed\n";
}

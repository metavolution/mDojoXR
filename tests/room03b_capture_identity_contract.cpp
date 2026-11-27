#include "app/ScreenshotCapture.h"
#include "persistence/PresentationEvidenceWriter.h"
#include <cstdlib>
#include <iostream>
#include <string_view>
using namespace mdojo;
namespace {
void check(bool ok,std::string_view why){if(!ok){std::cerr<<"Room03B capture identity: "<<why<<'\n';std::exit(1);}}
Room03BFacts facts(){
    auto r=room03b::parse("room03b");check(bool(r),"parse fixture");room03b::pinRecipe(*r,room03b::Tier::High);
    Room03BFacts f;f.uri=room03b::canonicalUri(*r);f.worldVariant="zen";f.tierName="high";f.winningSeed=r->seed;
    f.recipeSha256=std::string(64,'a');f.modulesSha256=std::string(64,'b');f.budgetSha256=std::string(64,'c');f.outputSha256=std::string(64,'d');
    Room03BDomainFacts domain;domain.id="floor";domain.contentSha256=std::string(64,'e');f.domains.push_back(domain);
    f.uniqueTriangles=10;f.expandedTriangles=10;f.instances=1;f.materials=1;f.staticBatches=3;f.replayItems=3;
    return f;
}
SceneAdoptionFacts adoption(const Room03BFacts& f){SceneAdoptionFacts a;a.requestedRoom=a.effectiveRoom="room03b";a.roomAdopted=true;a.room03b=f;
    a.requestedProceduralUri=room03b::canonicalUri(*room03b::parse("room03b"));return a;}
}
int main(){
    auto f=facts();check(room03bFactsValid(f),"fixture facts invalid");auto a=adoption(f);
    auto captured=room03bCaptureForAdoption(a);check(captured&&captured->valid()&&captured->matches(f),"native adoption not bound");
    PresentationCaptureStamp stamp;stamp.qualityGeneration=7;stamp.stylePublicationSha256=std::string(64,'f');stamp.room03bCapture=captured;
    check(prepareCapturePresentationSample(stamp,5,2.f)&&stamp.presentationSample&&stamp.valid(),"target step rejected");
    ScreenshotEvidence screenshot(5);screenshot.markAdmission(true,stamp);
    check(screenshot.captureStamp()&&!screenshot.captureStamp()->room03bCapture->hasRenderedTime(),"time pre-populated before draw");
    screenshot.bindRoom03B2RenderedTime(6,2.25,2.25f);check(!screenshot.captureStamp()->room03bCapture->hasRenderedTime(),"wrong step bound time");
    screenshot.bindRoom03B2RenderedTime(5,2.25,2.5f);check(!screenshot.captureStamp()->room03bCapture->hasRenderedTime(),"mismatched wind time bound");
    screenshot.bindRoom03B2RenderedTime(5,2.25,2.25f);const auto* bound=screenshot.captureStamp();
    check(bound->room03bCapture->hasRenderedTime()&&bound->room03bCapture->renderedTimeValid(),"rendered time not latched");
    ScreenshotEvidence unsubmitted(5);unsubmitted.markAdmission(true,*bound);
    mgfx::vk::CaptureOutcome noSubmission{};noSubmission.status=mgfx::vk::CaptureStatus::Completed;noSubmission.submitted=false;
    completeScreenshotCapture(unsubmitted,noSubmission,"unused-fixture.ppm");
    check(unsubmitted.status()==ScreenshotEvidenceStatus::ReadbackFailed,"unsubmitted capture accepted");
    check(room03bCaptureMatchesAdoption(*bound,a,7)&&!room03bCaptureMatchesAdoption(*bound,a,8),"stale generation accepted");
    auto bad=a;bad.room03b->outputSha256=std::string(64,'1');check(!room03bCaptureMatchesAdoption(*bound,bad,7),"changed output digest accepted");
    bad=a;bad.room03b->uri+="&bad=1";check(!room03bCaptureMatchesAdoption(*bound,bad,7),"changed effective URI accepted");
    bad=a;bad.requestedProceduralUri="procedural2B://room03b?world=zen&seed=2";check(!room03bCaptureForAdoption(bad)->valid(),"changed request accepted");
    bad=a;bad.room03b.reset();check(room03bCaptureForAdoption(bad)&&!room03bCaptureForAdoption(bad)->valid(),"missing facts silently omitted");
    bad=a;bad.room03b2.emplace();check(!room03bCaptureForAdoption(bad)->valid(),"successor facts accepted");
    bad=a;check(!room03bCaptureForAdoption(bad)->valid(),"world facts accepted");
    auto mixed=*bound;check(!mixed.valid(),"two families in capture accepted");
    PresentationEvidence evidence;evidence.requestedFrame=5;evidence.imagePath="fixture.ppm";evidence.imageBytes=20;evidence.imageWidth=2;evidence.imageHeight=2;
    bindPresentationCaptureStamp(evidence,*bound);check(presentationEvidenceIsValid(evidence),"bound evidence invalid");
    const auto doc=nlohmann::json::parse(presentationEvidenceJson(evidence,1,5));const auto& capture=doc.at("room03bCapture");
    check(capture.at("schema")=="mdojoxr.room03b.capture.v1"&&capture.at("clock")=="renderer-monotonic-f64-wind-f32-v1"&&
        capture.at("completedStep")==5&&capture.at("sourcePresentationTimeSeconds")==2.f&&capture.at("presentationTimeSeconds")==2.25&&capture.at("windUniformTimeSeconds")==2.25&&
        capture.at("qualityGeneration")==7&&capture.at("outputSha256")==f.outputSha256&&capture.at("effectiveUri")==f.uri,"serialized fields disagree");
    evidence.room03bCapture->presentationTimeSeconds.reset();check(!presentationEvidenceIsValid(evidence),"partial clock accepted");
}

#include "../../3dEpiSculpTMorph/island01/IslandRuntimeSequence.h"

#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace island = epi::island01;
using nlohmann::json;

namespace {
void require(bool condition, const char* message) {
    if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
template<class F> void rejects(F&& f, const char* message) {
    try { f(); } catch (const std::exception&) { return; }
    require(false, message);
}
json document() {
    return {{"schemaVersion",1},{"commands",json::array({
        {{"action","save-session"},{"delaySeconds",2.0}},
        {{"action","capture"},{"delaySeconds",1.0},{"settled",false}},
        {{"action","capture"},{"delaySeconds",0.0}}
    })}};
}
}

int main() {
    const auto parsed = island::parseIslandRuntimeSequence(document());
    require(parsed.size()==3 && parsed[0].settled && !parsed[1].settled,
            "default/explicit readiness incorrect");
    island::IslandRuntimeSequence sequence(parsed);
    require(sequence.cursor()==0 && sequence.count()==3 && !sequence.complete(),"initial cursor incorrect");
    require(!sequence.next(1.99,true),"first delay did not start at session zero");
    require(!sequence.next(2.0,false),"settled command ran while unready");
    require(!sequence.next(4.0,false),"unready command dispatched after delay");
    const auto first=sequence.next(4.1,true);
    require(first && first->action==island::IslandRuntimeAction::SaveSession && sequence.cursor()==1,
            "first command missing or duplicated");
    require(!sequence.next(5.0,true),"next delay ignored actual delayed dispatch");
    require(!sequence.next(std::numeric_limits<double>::quiet_NaN(),true) &&
            !sequence.next(std::numeric_limits<double>::infinity(),true) &&
            !sequence.next(-1.0,true) && !sequence.next(4.9,true) && sequence.cursor()==1,
            "invalid or backward clock dispatched work");
    auto second=sequence.next(5.1,false);
    require(second && second->action==island::IslandRuntimeAction::Capture && sequence.cursor()==2,
            "unsettled command was blocked or delay wrong");
    require(!sequence.next(5.1,false),"settled zero-delay command bypassed readiness");
    const auto third=sequence.next(5.1,true);
    require(third && third->action==island::IslandRuntimeAction::Capture && sequence.complete(),
            "zero-delay command failed or did not complete");
    require(!sequence.next(100.0,true) && sequence.cursor()==3,"completed command replayed");

    const std::vector<std::string> names={"save-session","next-seed","adjust-rock-hue","toggle-tier",
        "next-lake-method","load-session","capture","toggle-pause","reconstruct-device","quit"};
    json all={{"schemaVersion",1},{"commands",json::array()}};
    for (const auto& name:names) all["commands"].push_back({{"action",name},{"delaySeconds",120}});
    const auto values=island::parseIslandRuntimeSequence(all);
    require(values.size()==names.size(),"known action set incomplete");
    for (std::size_t i=0;i<names.size();++i)
        require(names[i]==island::islandRuntimeActionName(values[i].action),"action name round trip failed");

    auto invalid=document();invalid["schemaVersion"]=2;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"future schema accepted");
    invalid=document();invalid["schemaVersion"]=1.0;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"floating schema accepted");
    invalid=document();invalid["extra"]=true;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"unknown root field accepted");
    invalid=document();invalid["commands"][0]["extra"]=true;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"unknown command field accepted");
    invalid=document();invalid["commands"][0]["action"]="click";
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"unknown action accepted");
    invalid=document();invalid["commands"][0]["settled"]=1;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"non-boolean settled accepted");
    invalid=document();invalid["commands"][0]["settled"]=false;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"unsettled mutation accepted");
    invalid=document();invalid["commands"][0]={{"action","reconstruct-device"},{"delaySeconds",0},{"settled",false}};
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"unsettled reconstruction accepted");
    invalid=document();invalid["commands"][0].erase("delaySeconds");
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"missing delay accepted");
    for (double bad : {-0.01,120.01,std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity()}) {
        invalid=document();invalid["commands"][0]["delaySeconds"]=bad;
        rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"invalid delay accepted");
    }
    invalid=document();invalid["commands"][0]["delaySeconds"]=true;
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"boolean delay accepted");
    invalid=document();invalid["commands"]=json::array();
    for (int i=0;i<129;++i) invalid["commands"].push_back({{"action","capture"},{"delaySeconds",0}});
    rejects([&]{ (void)island::parseIslandRuntimeSequence(invalid); },"oversized sequence accepted");
    island::IslandRuntimeSequence survivor(parsed);
    require(survivor.next(2.0,true).has_value(),"survivor failed initial command");
    try { survivor=island::IslandRuntimeSequence(island::parseIslandRuntimeSequence(invalid)); }
    catch (const std::exception&) {}
    require(survivor.cursor()==1 && survivor.count()==3,"failed parse mutated live sequence");
    auto badCommand=parsed;badCommand[0].action=static_cast<island::IslandRuntimeAction>(999);
    rejects([&]{ island::IslandRuntimeSequence bad(badCommand); },"invalid typed action accepted");
    badCommand=parsed;badCommand[0].settled=false;
    rejects([&]{ island::IslandRuntimeSequence bad(badCommand); },"unsettled typed mutation accepted");
    island::IslandRuntimeSequence skipped(parsed);
    require(skipped.peek() && skipped.peek()->action==island::IslandRuntimeAction::SaveSession,
            "peek changed first command");
    skipped.skip();
    require(skipped.cursor()==1 && skipped.peek() && skipped.peek()->action==island::IslandRuntimeAction::Capture,
            "skip did not advance to next command");
    island::IslandRuntimeSequence empty;
    require(empty.complete() && !empty.next(0.0,true),"empty sequence dispatched work");
}

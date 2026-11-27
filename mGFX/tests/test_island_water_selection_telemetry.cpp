#include "island01/IslandTelemetry.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

using epi::island01::IslandTelemetry;
using epi_sculpt::water::WaterProvenance;
namespace {
void require(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
WaterProvenance clock(double time,std::uint64_t steps=1,std::uint64_t epoch=1) {
    WaterProvenance p;p.bodyId="ocean";p.implementationId="fixture";p.configurationId="fixed";
    p.instanceId=1;p.resetEpoch=epoch;p.domainGeneration=1;p.deviceGeneration=1;p.transportGeneration=1;
    p.acceptedTimeSeconds=time;p.acceptedSteps=steps;return p;
}
}
int main() {
    try {
        IslandTelemetry t;
        auto p=clock(0),s=clock(0);
        auto sample=[&](double wall,const WaterProvenance* producer,const WaterProvenance* selected,
                        double time,bool intended=true,bool paused=false) {
            t.recordWaterSelectionProgress(0,producer,selected,time,wall,intended,paused);
        };
        sample(0,&p,&s,0);sample(1,&p,&s,0);sample(4,&p,&s,0);
        auto r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["longestBothClocksHeldSeconds"]==4 && r["maxSelectedWallStalenessSeconds"]==4 &&
                r["maxSelectedSimulationLagSeconds"]==0 && r["maxSampleGapSeconds"]==3 &&
                r["producer"]["eligibleAdvanceSeconds"]==0 && r["selected"]["eligibleAdvanceSeconds"]==0,
                "co-stall incorrectly appeared to advance or fresh");
        sample(5,&p,nullptr,0);sample(8,&p,nullptr,0);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["missingSubmissionWallSeconds"]==3 && r["longestMissingSubmissionSeconds"]==3 &&
                r["maxSelectedWallStalenessSeconds"]==8,"missing selection erased staleness");
        // Pause is explicit, reported, and cannot erase the missing interval.
        sample(9,&p,nullptr,0,true,true);sample(11,&p,nullptr,0,true,true);
        sample(12,&p,nullptr,0,true,false);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["pausedWallSeconds"]==3 && r["longestPauseSeconds"]==3 &&
                r["missingSubmissionWallSeconds"]==7 && r["longestMissingSubmissionSeconds"]==7,
                "pause exclusion or missing interval accounting is wrong");
        // An epoch change starts separate rates, while session maxima survive.
        p=clock(0,1,2);s=clock(0,1,2);sample(13,&p,&s,0);
        p=clock(2,2,2);s=clock(2,2,2);sample(14,&p,&s,1.5);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["producer"]["lineageChanges"]==1 && r["selected"]["lineageChanges"]==1 &&
                r["producer"]["eligibleAdvanceSeconds"]==2 && r["selected"]["eligibleAdvanceSeconds"]==1.5 &&
                r["maxSelectedSimulationLagSeconds"]==0.5 && r["longestBothClocksHeldSeconds"]==4 &&
                r["longestMissingSubmissionSeconds"]==8,
                "lineage transition erased session history or interpolation lag");
        auto regressed=clock(1,1,2);sample(15,&regressed,&regressed,1);
        sample(14,&p,&s,1.5);sample(std::numeric_limits<double>::quiet_NaN(),&p,&s,1.5);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["producer"]["regressedSamples"]==1 && r["selected"]["regressedSamples"]==1 &&
                r["droppedWallSamples"]==2,"regressions or dropped wall samples hidden");
        t.resetWaterSelectionProgress();
        r=t.report()["waterSelectionProgress"];
        require(r["measurementResets"]==1 && r["slots"][0]["availability"]=="unavailable",
                "explicit warm-window reset did not clear the prior window");
        sample(30,nullptr,nullptr,0);sample(32,nullptr,nullptr,0);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["startWallSeconds"]==30 && r["missingSubmissionWallSeconds"]==2 &&
                r["maxSelectedWallStalenessSeconds"]==2 && r["maxSelectedSimulationLagSeconds"].is_null(),
                "absent body or warm-window origin incorrectly reported");
        t.resetWaterSelectionProgress();
        auto other=clock(0,1,3);
        sample(40,&p,&other,0);sample(41,&p,&s,3);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["lineageOrTimeMismatches"]==1 && r["invalidClocks"]==1 && r["lagSamples"]==0,
                "incompatible lineage or invalid interpolated time produced a lag");
        t.resetWaterSelectionProgress();
        sample(50,nullptr,nullptr,0,false);sample(52,nullptr,nullptr,0,false);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["intendedWallSeconds"]==0 && r["missingSubmissionWallSeconds"]==0,
                "unconfigured body was treated as a missing intended body");
        sample(54,nullptr,nullptr,0,true);sample(55,nullptr,nullptr,0,true);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["maxSelectedWallStalenessSeconds"]==1 && r["missingSubmissionWallSeconds"]==1,
                "staleness included time before the body became intended");
        t.resetWaterSelectionProgress();
        p=clock(0);s=clock(0);sample(60,&p,&s,0);
        p=clock(1,2);s=clock(1,2);sample(61,&p,&s,1);sample(62,&p,nullptr,0);
        sample(70,&p,nullptr,0);p=clock(2,3);s=clock(2,3);sample(71,&p,&s,2);
        r=t.report()["waterSelectionProgress"]["slots"][0];
        require(r["eligibleIntendedWallSeconds"]==11 && r["selected"]["lineageIntendedEligibleWallSeconds"]==11 &&
                r["selected"]["presentEligibleWallSeconds"]==2 &&
                std::abs(r["selected"]["secondsPerLineageIntendedEligibleWallSecond"].get<double>()-1.0/11.0)<1e-9 &&
                r["longestMissingSubmissionSeconds"]==9,
                "refusal time was omitted from the current-lineage pace denominator");
        std::cout<<"Island selected-water liveness telemetry passed\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}

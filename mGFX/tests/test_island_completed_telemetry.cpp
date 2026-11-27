#include "island01/IslandTelemetry.h"
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace epi::island01;
namespace {
void require(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
}
int main() {
    try {
        IslandTelemetry telemetry;
        require(telemetry.report()["completedRendererFrames"]["availability"]=="unavailable",
                "empty observer must report unavailable");
        IslandCompletedRendererFrame frame;
        frame.deviceEpoch=1;frame.submissionSerial=10;frame.targetGeneration=3;
        frame.viewCount=1;frame.viewPixelCounts={1920u*1080u,0};frame.graphMilliseconds=12;
        frame.cpuSampled=true;frame.drawCollectionMilliseconds=1;
        frame.renderPlanMilliseconds=2;frame.graphRecordMilliseconds=3;frame.gpuTruncated=true;
        telemetry.recordCompletedRendererFrame(frame,{{"EarlyOpaqueScene",4},{"Water.Cache.7.Upload",.5}});
        telemetry.recordCompletedRendererFrame(frame,{{"EarlyOpaqueScene",4}});
        auto report=telemetry.report();
        require(report["completedGpuFrames"]==1 && report["completedRendererFrames"]["entries"].size()==1,
                "repeated completed submission must not be counted twice");
        const auto& first=report["completedRendererFrames"]["entries"][0];
        require(first["deviceEpoch"]==1 && first["submissionSerial"]==10 && first["targetGeneration"]==3 &&
                first["viewPixelCounts"][0]==1920u*1080u && first["viewPixelCounts"][1].is_null() &&
                first["cpuSampled"]==true && first["drawCollectionMilliseconds"]==1 &&
                first["graphRecordMilliseconds"]==3 && first["gpuTruncated"]==true &&
                first["passMilliseconds"]["EarlyOpaqueScene"]==4 && first["omittedPassCount"]==1 &&
                first["passValuesTruncated"]==true,
                "completed sample lost identity, values or truncation");
        frame.submissionSerial=11;frame.targetGeneration=0;frame.cpuSampled=false;frame.gpuTruncated=false;
        std::map<std::string,double> manyPasses;
        for(unsigned i=0;i<70;++i)manyPasses.emplace("Other."+std::to_string(i),1);
        manyPasses.emplace("PlanarReflection",7);
        telemetry.recordCompletedRendererFrame(frame,manyPasses);
        frame.submissionSerial=12;frame.cpuSampled=true;
        frame.duplicatePassNameCount=1;
        frame.renderPlanMilliseconds=std::numeric_limits<double>::quiet_NaN();
        telemetry.recordCompletedRendererFrame(frame,{});
        report=telemetry.report();
        const auto& absent=report["completedRendererFrames"]["entries"][1];
        require(absent["targetGeneration"].is_null() && absent["cpuSampled"]==false &&
                absent["drawCollectionMilliseconds"].is_null() && absent["passMilliseconds"]["PlanarReflection"]==7 &&
                absent["omittedPassCount"].get<unsigned>()>0 && absent["passValuesTruncated"]==true &&
                absent["gpuTruncated"]==false,"missing data or bounded pass priority is incorrect");
        require(report["completedRendererFrames"]["entries"][2]["renderPlanMilliseconds"].is_null() &&
                report["completedRendererFrames"]["entries"][2]["duplicatePassNameCount"]==1 &&
                report["completedRendererFrames"]["entries"][2]["passValuesTruncated"]==true &&
                report["completedRendererFrames"]["entries"][2]["duplicateNameCoverageComplete"]==false,
                "nonfinite CPU span or duplicate pass names were not marked");
        frame.submissionSerial=13;frame.duplicatePassNameCount=3;
        telemetry.recordCompletedRendererFrame(frame,{{"EarlyOpaqueScene",4},{"PlanarReflection",7},
            {"Water.Cache.7.Upload",.5}}, {"PlanarReflection","Water.Cache.7.Upload","PlanarReflection"});
        report=telemetry.report();
        const auto& named=report["completedRendererFrames"]["entries"][3];
        require(named["duplicateNameCoverageComplete"]==true && named["duplicatePassNameCount"]==3 &&
                named["duplicatePassNames"]==nlohmann::json::array({"PlanarReflection"}) &&
                named["passMilliseconds"]["EarlyOpaqueScene"]==4 && named["passMilliseconds"]["PlanarReflection"]==7 &&
                named["omittedPassCount"]==1 && named["passValuesTruncated"]==true,
                "retained named duplicate attribution or omitted cache coverage incorrect");
        frame.deviceEpoch=2;frame.submissionSerial=1;frame.cpuSampled=false;frame.duplicatePassNameCount=0;
        for(std::uint64_t serial=1;serial<=4096;++serial) {
            frame.submissionSerial=serial;telemetry.recordCompletedRendererFrame(frame,{});
        }
        report=telemetry.report();
        require(report["completedRendererFrames"]["entries"].size()==4096 &&
                report["completedRendererFrames"]["evicted"]==4 &&
                report["completedRendererFrames"]["entries"][0]["deviceEpoch"]==2 &&
                report["completedRendererFrames"]["entries"][4095]["submissionSerial"]==4096,
                "bounded window or device-epoch reset is incorrect");
        std::cout<<"Island completed-renderer telemetry contracts passed\n";
    } catch(const std::exception& e) { std::cerr<<e.what()<<'\n';return 1; }
}

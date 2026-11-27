#include "app/Room03aSelection.h"
#include "app/QuestRoomSelection.h"
#include "app/SceneAssetSelection.h"
#include "render/procedural2A/Room03aRecipes.h"
#include "mgfx/procedural2A/SceneCompiler.h"
#include <iostream>
#include "app/TrackingPipelineConfigResolver.h"
#include "tracking/MockTrackingSource.h"
#include "mgfx/vk/XRDiagnosticViewRecipe.h"
#include <stdexcept>

void check(bool result,const char*message){if(!result)throw std::runtime_error(message);}
int main() {try {
    using namespace mdojo;
    // Shared product cases must produce the same synthetic tracking and stereo
    // head, including the neutral acquisition interval and retained fixed pose.
    for(auto view:{QuestDiagnosticView::Front,QuestDiagnosticView::Rear,QuestDiagnosticView::Left,
                  QuestDiagnosticView::Right,QuestDiagnosticView::Ceiling,QuestDiagnosticView::Floor,
                  QuestDiagnosticView::Botany,QuestDiagnosticView::Emission}) {
        AppOptions options;options.questAutomatedTest=true;options.questDiagnosticView=view;
        const auto tracking=resolveTrackingPipelineConfig(options);
        auto recipe=mgfx::vk::kXRDiagnosticViewRecipe;
        recipe.yawRadians.fill(*questDiagnosticHeadYaw(view));recipe.yawRadians[0]=0;
        recipe.yawBoundariesSeconds[0]=kQuestDiagnosticViewSettleSeconds;
        if(questDiagnosticSpatialView(view)) {
            recipe.revision=2;const auto pose=questDiagnosticPose(view);
            recipe.pitchRadians=pose.pitchRadians;recipe.headHeightM=pose.headHeightM;
            recipe.headOffsetM={pose.x,pose.z};
        }
        check(recipe.valid(),"diagnostic view recipe valid");
        for(double time:{0.,.999,1.,2.5,17.,1000.}) {
            const auto sample=mockQuestAutomationSample(time,tracking.mockQuestHeadYaw,
                tracking.mockQuestHeadYawStartSeconds,tracking.mockQuestViewPose);
            const auto head=recipe.headAtTime(time);
            const auto orientation=recipe.orientationAtTime(time);
            for(unsigned i=0;i<3;++i)check(std::abs(head[i]-sample.head.position[i])<1e-6f,"diagnostic tracking/stereo position parity");
            for(unsigned i=0;i<4;++i)check(std::abs(orientation[i]-sample.head.orientation[i])<1e-6f,"diagnostic tracking/stereo orientation parity");
            const auto control=mockQuestAutomationSample(time);
            for(unsigned i=0;i<3;++i)check(sample.rightPose.position[i]==control.rightPose.position[i],"diagnostic view preserves scripted hand interaction");
        }
        auto wrong=recipe;wrong.revision=1;wrong.pitchRadians=.5f;
        check(!wrong.valid(),"v1 cannot smuggle spatial pose");
    }
    AppOptions quest;applyQuestRoomSelection(quest,QuestRoom::Room03a,"unused.glb");
    char exe[]="test",old[]="--room=room02s1",room[]="--room=room03a";
    char*argv[]{exe,old,room};auto desktop=parseOptions(3,argv);
    check(desktop.roomAsset==quest.roomAsset,"desktop/Quest canonical URI");
    check(desktop.room01sRenderRecipe==Room01sRenderRecipe::Direct4,"last room selection clears earlier preset");
    check(desktop.graphicsProfile=="mobile"&&desktop.graphicsDetail=="high","fixed graphics request");
    check(selectSceneAssets(desktop).usesProceduralRoom,"no Room03a GLB selection");
    // Validation visits every fixed-room predicate, not just the winning route.
    // Room04a1's canonical URI must never be revalidated as a Room03a recipe.
    char room04a1[]="--room=room04a1";char* a1argv[]{exe,room04a1};
    auto a1=parseOptions(2,a1argv);
    check(a1.roomAsset==kRoom04a1Uri,"Room04a1 canonical URI selected");
    check(!isRoom03a(a1.roomAsset),"Room04a1 excluded from Room03a family");
    const auto* a1Route=findProceduralRoomRoute(a1.roomAsset);
    check(a1Route && a1Route->workloadId=="room04a1","Room04a1 route retained");
    check(selectSceneAssets(a1).roomAssetPath==kRoom04a1Uri,"Room04a1 scene URI retained");
    bool rejected=false;try{resolveRoom03a("procedural2a://room03a/unknown-v1");}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"unknown recipe rejected");
    auto invalid=desktop;invalid.sceneRenderScale=.5f;rejected=false;
    try{validateRoom03aSelection(invalid);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"fixed render policy cannot silently lower extent");
    for(auto name:kRoom03aVariants) {
        auto recipe=room03aRecipe("procedural2a://room03a/"+std::string(name));
        auto candidate=mgfx::proc2a::compile(recipe,mgfx::proc2a::limitsFor(recipe.quality));
        if(!candidate) {
            const bool unavailable=(name=="hangar-v1"&&!MGFX_PROC2A_STARFIELD)||
                (name=="forest-v1"&&!MGFX_PROC2A_FOREST)||
                (name=="mycelium-study-v1"&&!MGFX_PROC2A_MYCELIUM)||
                (name=="cells-study-v1"&&!MGFX_PROC2A_CELLS)||
                (name=="lichen-study-v1"&&!MGFX_PROC2A_REACTION_DIFFUSION);
            check(unavailable&&candidate.error().code==mgfx::proc2a::ErrorCode::MissingCapability,candidate.error().message.c_str());
        } else check(candidate->report.outputSha256.size()==64,"fixed recipe CPU identity");
    }
    auto staticRecipe=room03aRecipe(kRoom03aUri);
    auto movingRecipe=room03aRecipe("procedural2a://room03a/zen-breathe-v1");
    auto fixed=mgfx::proc2a::compile(staticRecipe,mgfx::proc2a::limitsFor(staticRecipe.quality));
    auto moving=mgfx::proc2a::compile(movingRecipe,mgfx::proc2a::limitsFor(movingRecipe.quality));
    check(bool(fixed)&&bool(moving)&&fixed->report.outputSha256==moving->report.outputSha256,"botanical D0/D1 geometry and material parity");
    std::cout<<"Room03a selection/recipe contracts passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}}

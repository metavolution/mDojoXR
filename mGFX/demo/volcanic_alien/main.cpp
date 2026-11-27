// Host control -> accepted OpenCL snapshot -> native mGFX observation.
#include "VolcanicInstances.h"
#include "VolcanicSky.h"
#include "VolcanicScenery.h"
#include "VolcanicMath.h"
#include "mgfx/Engine.h"
#ifdef MGFX_VOLCANIC_STB_LOCAL
#include <stb_image_write.h>
#else
#include "epi/third_party/stb_image_write.h"
#endif
#include <GLFW/glfw3.h>
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <iomanip>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <sstream>
#include <vector>
using namespace mgfx;
namespace va=epi_sculpt::volcanic;
namespace {
struct Options { unsigned frames=0; double time=0, runSeconds=0, captureAt=-1; bool inspection=false, validation=false, ash=true, sky=true, profile=false, fullscreen=false; std::string capture; };
Options parse(int argc,char** argv) {
    Options o;
    for(int i=1;i<argc;++i) {
        std::string a=argv[i];
        auto value=[&]() -> std::string { if(++i>=argc) throw std::invalid_argument("Missing value for "+a); return argv[i]; };
        if(a=="--frames") { auto v=value(); size_t n=0; auto f=std::stoul(v,&n); if(n!=v.size()||v[0]=='-'||f>1000000) throw std::invalid_argument("Invalid frame count"); o.frames=f; }
        else if(a=="--time") { auto v=value(); size_t n=0; o.time=std::stod(v,&n); if(n!=v.size()||!std::isfinite(o.time)||o.time<0||o.time>86400) throw std::invalid_argument("Time must be in [0,86400]"); }
        else if(a=="--run-seconds" || a=="--capture-at") { auto v=value(); size_t n=0; double seconds=std::stod(v,&n); if(n!=v.size()||!std::isfinite(seconds)||seconds<0||seconds>86400||(a=="--run-seconds"&&seconds==0)) throw std::invalid_argument("Invalid duration for "+a); if(a=="--run-seconds") o.runSeconds=seconds; else o.captureAt=seconds; }
        else if(a=="--capture") o.capture=value();
        else if(a=="--fullscreen") o.fullscreen=true;
        else if(a=="--profile-producer") o.profile=true;
        else if(a=="--no-sky") o.sky=false;
        else if(a=="--no-ash") o.ash=false;
        else if(a=="--inspection") o.inspection=true;
        else if(a=="--validation") o.validation=true;
        else if(a=="--help") { std::cout<<"Volcanic Alien World: --frames N --time S --run-seconds S --capture file.png --capture-at S --fullscreen --inspection --validation --no-ash --no-sky --profile-producer\nWASD move, Q/E height, arrows look, P pause, R reset time, O orbit, Space capture, Esc exit\n"; std::exit(0); }
        else throw std::invalid_argument("Unknown option: "+a);
    }
    if(!o.capture.empty()&&o.frames!=0&&o.frames<40) throw std::invalid_argument("Capture requires at least 40 frames");
    if(o.captureAt>=0 && o.capture.empty()) throw std::invalid_argument("--capture-at requires --capture");
    if(o.runSeconds>0 && o.captureAt>=o.runSeconds) throw std::invalid_argument("--capture-at must precede --run-seconds");
    return o;
}
vk::Mesh terrain(vk::Context& ctx) {
    constexpr int n=401; // 200 m across, exactly the producer's 0.5-m triangles.
    std::vector<vk::Vertex> vertices(n*n); std::vector<std::uint32_t> indices;
    indices.reserve((n-1)*(n-1)*6);
    for(int z=0;z<n;++z) for(int x=0;x<n;++x) {
        float px=-100+x*0.5f, pz=-100+z*0.5f, h=va_height(px,pz);
        auto& v=vertices[z*n+x]; v.position={px,h,pz};
        v.normal=glm::normalize(math::vec3(va_height(px-0.25f,pz)-va_height(px+0.25f,pz),0.5f,va_height(px,pz-0.25f)-va_height(px,pz+0.25f)));
        v.uv={px*0.1f,pz*0.1f};
        // Low-contrast deposits and exposed slopes, rather than contour-map bands.
        float mottling=va_noise(px*0.37f+5,pz*0.37f-17);
        float strata=0.5f+0.5f*std::sin(h*1.7f+2.0f*mottling);
        float exposed=1.0f-std::clamp(v.normal.y,0.0f,1.0f);
        float shade=0.035f*mottling+0.010f*strata+0.025f*exposed;
        v.color={0.085f+shade,0.075f+shade,0.090f+shade,1};
        if(x<n-1&&z<n-1) { unsigned a=z*n+x,b=a+1,c=a+n,d=c+1;
            indices.insert(indices.end(),{a,c,b,b,c,d}); }
    }
    return vk::Mesh(ctx,vertices,indices);
}
// Soft radial vertex alpha avoids a texture resource and hard billboard edges.
vk::Mesh ashPuff(vk::Context& ctx) {
    constexpr unsigned segments=24, rings=4;
    std::vector<vk::Vertex> vertices;
    std::vector<std::uint32_t> indices;
    vk::Vertex center{}; center.normal={0,0,1}; center.position={0,0,0}; center.uv={0.5f,0.5f};
    vertices.push_back(center);
    for(unsigned ring=1;ring<=rings;++ring) {
        float r=float(ring)/rings;
        for(unsigned j=0;j<segments;++j) {
            float angle=6.28318530718f*j/segments;
            vk::Vertex v{}; v.position={r*std::cos(angle),r*std::sin(angle),0};
            v.normal={0,0,1}; v.uv={v.position.x*0.5f+0.5f,v.position.y*0.5f+0.5f};
            v.color={1,1,1,(1-r*r)*(1-r*r)}; vertices.push_back(v);
            unsigned a=1+(ring-1)*segments+j, b=1+(ring-1)*segments+(j+1)%segments;
            if(ring==1) indices.insert(indices.end(),{0,b,a});
            else { unsigned c=a-segments,d=b-segments; indices.insert(indices.end(),{c,b,a,c,d,b}); }
        }
    }
    return vk::Mesh(ctx,vertices,indices);
}
struct Selection { double time; std::uint64_t generation; math::vec3 eye,target; bool confirmed; };
}
int main(int argc,char** argv) try {
    const auto options=parse(argc,argv);
    va::Producer producer(options.profile); producer.evaluate(options.time);
    auto shaders=std::filesystem::path(MGFX_FOREST_SHADER_DIR);
#ifndef MGFX_VOLCANIC_STB_LOCAL
    auto beside=std::filesystem::absolute(argv[0]).parent_path()/"shaders";
    if(std::filesystem::is_directory(beside)) shaders=beside;
#endif
    vk::Context ctx(vk::Context::CreateInfo{.width=1280,.height=720,.title="Volcanic Alien World",
        .enableValidation=options.validation,.desktopFullscreenWindowed=options.fullscreen,.preferX11CurrentMode=options.fullscreen,.shaderBinaryDirectory=shaders});
    vk::Swapchain swap(ctx); vk::FrameLoop loop(ctx,swap);
    Engine::Config config{};
    config.maxInstancesPerFrame=VA_COUNT+256; // Bounded lava/ejecta plus basalt scenery.
    config.shaderSourceDir=MGFX_DEMO_SHADER_DIR; config.text.fontPath=MGFX_DEMO_FONT_PATH;
    config.quality=RenderQuality::standard(); config.quality.shadowsEnabled=false; config.quality.shadowAtlasEnabled=false;
    config.directionalPairLighting=true; config.directionalPairAmbientStrength=0.65f;
    config.backgroundSkyEnabled=true; config.backgroundSunSuppression=0.96f; config.postProcess.exposure=1.1f;
    Engine engine(ctx,swap,loop,config); engine.setAutoExposureEnabled(false);
    pbr::Atmosphere atmo;
    atmo.zenithTint={0.012f,0.006f,0.035f}; atmo.horizonTint={0.12f,0.035f,0.09f};
    atmo.groundTint={0.08f,0.035f,0.10f}; atmo.worldRadiance=0.65f; engine.setAtmosphere(atmo);
    pbr::LightSourceRegistry lights;
    const auto sunlight=va::sunLights();
    std::copy(sunlight.begin(),sunlight.end(),lights.slots.begin());
    lights.activeCount=static_cast<std::uint32_t>(sunlight.size());
    engine.setLights(lights);
    const auto skyGeometry=va::makeSkyGeometry();
    vk::Mesh skyMesh(ctx,skyGeometry.vertices,skyGeometry.indices);
    pbr::Material skyMaterial; skyMaterial.unlit=true; skyMaterial.doubleSided=true;
    auto sky=engine.materials()->createMaterial(skyMaterial);
    auto puff=ashPuff(ctx);
    auto ground=terrain(ctx); auto sphere=vk::Mesh::makeSphere(ctx,1,10,6);
    const auto basaltGeometry=va::makeBasaltGeometry();
    vk::Mesh column(ctx,basaltGeometry.vertices,basaltGeometry.indices);
    pbr::Material material; material.roughness=0.85f;
    auto rock=engine.materials()->createMaterial(material);
    material.roughness=0.45f; auto lava=engine.materials()->createMaterial(material);
    pbr::Material ashMaterial;
    ashMaterial.alphaMode=pbr::AlphaMode::Blend; ashMaterial.unlit=true; ashMaterial.doubleSided=true;
    auto ash=engine.materials()->createMaterial(ashMaterial);
    va::Instances instances;
    instances.update(producer.samples());
    const auto spires=va::makeBasaltScenery(instances.molten());
    auto* window=ctx.window().glfw(); bool paused=options.inspection, orbit=false;
    std::array<bool,GLFW_KEY_LAST+1> previous{};
    auto pressed=[&](int k) { bool down=glfwGetKey(window,k)==GLFW_PRESS; bool edge=down&&!previous[k]; previous[k]=down; return edge; };
    math::vec3 eye(0,25,59); float yaw=0,pitch=-0.20f;
    auto previousTime=std::chrono::steady_clock::now(); const auto startTime=previousTime; double pendingDt=0,orbitTime=0;
    unsigned frames=0,presented=0; bool pending=false,captured=false,autoRequested=false;
    std::map<std::uint64_t,Selection> selections;
    while(!ctx.shouldClose()&&(!options.frames||frames<options.frames)) {
        ctx.pollEvents(); auto now=std::chrono::steady_clock::now();
        const double elapsed=std::chrono::duration<double>(now-startTime).count();
        if(options.runSeconds>0 && elapsed>=options.runSeconds) break;
        double dt=std::clamp(std::chrono::duration<double>(now-previousTime).count(),0.0,0.1); previousTime=now;
        if(pressed(GLFW_KEY_ESCAPE)) break;
        if(pressed(GLFW_KEY_P)) { paused=!paused; pendingDt=0; }
        if(pressed(GLFW_KEY_O)) orbit=!orbit;
        if(pressed(GLFW_KEY_R)) { producer.evaluate(0); pendingDt=0; instances.update(producer.samples()); }
        if(!paused) {
            pendingDt+=dt;
            if(pendingDt>=1.0/30.0) { producer.evaluate(std::min(86400.0,producer.time()+pendingDt)); pendingDt=0; instances.update(producer.samples()); }
        }
        if(!options.inspection) {
            auto key=[&](int k){return glfwGetKey(window,k)==GLFW_PRESS?1.0f:0.0f;};
            yaw+=(key(GLFW_KEY_RIGHT)-key(GLFW_KEY_LEFT))*float(dt);
            pitch=std::clamp(pitch+(key(GLFW_KEY_UP)-key(GLFW_KEY_DOWN))*float(dt),-1.3f,1.3f);
            math::vec3 forward(std::sin(yaw),0,-std::cos(yaw)),right(std::cos(yaw),0,std::sin(yaw));
            eye+=float(dt)*14.0f*(forward*(key(GLFW_KEY_W)-key(GLFW_KEY_S))+right*(key(GLFW_KEY_D)-key(GLFW_KEY_A))+math::vec3(0,key(GLFW_KEY_E)-key(GLFW_KEY_Q),0));
            eye.x=std::clamp(eye.x,-65.0f,65.0f); eye.z=std::clamp(eye.z,-65.0f,65.0f);
            eye.y=std::clamp(eye.y,va_surface(eye.x,eye.z)+2.0f,65.0f);
        }
        math::vec3 target=eye+math::vec3(std::sin(yaw)*std::cos(pitch),std::sin(pitch),-std::cos(yaw)*std::cos(pitch));
        if(orbit) { orbitTime+=dt; eye={float(std::sin(orbitTime*0.09)*60),28,float(std::cos(orbitTime*0.09)*60)}; target={0,6,-10}; }
        Camera camera{.eye=eye,.target=target,.fovYRad=math::radians(65.0f),.zfar=va::skyFarPlane};
        bool automatic=!options.capture.empty()&&!autoRequested&&(options.captureAt>=0 ? elapsed>=options.captureAt : frames>=20);
        if((pressed(GLFW_KEY_SPACE)||automatic)&&!pending) {
            auto path=std::filesystem::path(automatic?options.capture:"snapshots/volcanic-alien/frame-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count())+".png");
            if(path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
            auto admission=loop.requestCaptureOutcome([&,path](const vk::CaptureOutcome& result) {
                pending=false;
                if(result.status!=vk::CaptureStatus::Completed) { selections.clear(); return; }
                const auto s=selections.at(result.submissionSerial); const auto& img=result.image;
                std::vector<unsigned char> pixels(img.pixels,img.pixels+size_t(img.width)*img.height*4);
                if(img.format==VK_FORMAT_B8G8R8A8_SRGB||img.format==VK_FORMAT_B8G8R8A8_UNORM)
                    for(size_t i=0;i<pixels.size();i+=4) std::swap(pixels[i],pixels[i+2]);
                using File=std::unique_ptr<std::FILE,decltype(&std::fclose)>;
                File png(std::fopen(path.c_str(),"wbx"),&std::fclose);
                if(!png) throw std::runtime_error("Cannot create capture without overwriting: "+path.string());
                File metadata(std::fopen((path.string()+".json").c_str(),"wbx"),&std::fclose);
                if(!metadata) throw std::runtime_error("Cannot create capture metadata without overwriting: "+path.string()+".json");
                auto write=[](void* context,void* data,int size) { std::fwrite(data,1,static_cast<size_t>(size),static_cast<std::FILE*>(context)); };
                if(!stbi_write_png_to_func(write,png.get(),img.width,img.height,4,pixels.data(),img.width*4) || std::ferror(png.get())) throw std::runtime_error("Capture write failed");
                std::ostringstream meta;
                meta<<std::setprecision(17)<<"{\"schema_version\":1,\"room\":\"volcanic-alien\",\"recipe_version\":6,\"backend\":\"opencl\",\"time\":"<<s.time<<",\"generation\":"<<s.generation
                    <<",\"scenery_recipe_version\":"<<va::sceneryRecipeVersion
                    <<",\"background_sun_suppression\":"<<config.backgroundSunSuppression
                    <<",\"sun_lighting_recipe_version\":"<<va::sunLightingRecipeVersion
                    <<",\"sky_recipe_version\":"<<va::skyRecipeVersion<<",\"sky_enabled\":"<<(options.sky?"true":"false")
                    <<",\"ash_enabled\":"<<(options.ash?"true":"false")<<",\"periods\":[7,11,17],\"phase_offsets\":[0,3,6],\"submission_serial\":"<<result.submissionSerial<<",\"presentation_confirmed\":"<<(s.confirmed?"true":"false")
                    <<",\"eye\":["<<s.eye.x<<','<<s.eye.y<<','<<s.eye.z<<"],\"target\":["<<s.target.x<<','<<s.target.y<<','<<s.target.z<<"]}\n";
                const auto metaText=meta.str();
                if(std::fwrite(metaText.data(),1,metaText.size(),metadata.get())!=metaText.size() || std::fflush(metadata.get())!=0 || std::fflush(png.get())!=0) throw std::runtime_error("Capture write failed");
                captured=true; selections.clear();
            });
            if(admission==vk::CaptureAdmission::Accepted) { pending=true; if(automatic) autoRequested=true; }
        }
        const auto ashInstances=instances.ashForView(eye,target-eye);
        auto outcome=engine.runFrame(camera,[&](Drawable& draw) {
            if(options.sky) draw.draw(skyMesh,sky,glm::translate(math::mat4(1),eye));
            draw.draw(ground,rock,math::mat4(1)); draw.drawInstanced(column,rock,spires);
            draw.drawInstanced(sphere,lava,instances.molten());
            if(!instances.ejecta().empty()) draw.drawInstanced(sphere,lava,instances.ejecta());
            if(options.ash && !ashInstances.empty()) draw.drawTranslucentInstanced(puff,ash,ashInstances);
            char hud[280]; std::snprintf(hud,sizeof(hud),"VOLCANIC ALIEN WORLD | OpenCL | t %.2f | vents 7 / 11 / 17 s | %zu ejecta | %zu ash%s\nWASD + Q/E / arrows | O orbit | P pause | R reset | Space capture",producer.time(),instances.ejecta().size(),options.ash?instances.ashCount():0,paused?" | PAUSED":"");
            draw.drawText(hud,{18,22},17);
        });
        if(pending&&vk::frameOutcomeSubmitted(outcome)) selections.emplace(loop.lastSubmittedSerial(),Selection{producer.time(),producer.generation(),eye,target,vk::frameOutcomePresentationConfirmed(outcome)});
        if(vk::frameOutcomePresentationConfirmed(outcome)) ++presented;
        if(vk::frameOutcomeRequiresHostRecovery(outcome)) throw std::runtime_error("Presentation recovery required; restart room");
        ++frames;
    }
    engine.waitIdle();
    std::cout<<"Volcanic: "<<presented<<'/'<<frames<<" presented; generation "<<producer.generation()<<" time "<<producer.time()<<" capture "<<captured<<'\n';
    if(options.profile) {
        const auto t=producer.timing();
        std::cout<<"Producer last accepted generation "<<t.generation<<" ms: host="<<t.hostMs
                 <<" validation="<<t.validationMs<<" device_available="<<t.deviceAvailable
                 <<" kernel="<<t.kernelMs<<" readback="<<t.readbackMs<<" (not frame timing)\n";
    }
    return !options.capture.empty()&&!captured ? 2:0;
} catch(const std::exception& e) { std::cerr<<"Volcanic room: "<<e.what()<<'\n'; return 1; }

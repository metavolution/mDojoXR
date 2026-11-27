// Static dense-light reference. Private shader sets select the normal
// clustered consumer, an unconditional direct span, or a synthetic
// first-128-slot truncation negative control; authored inputs stay identical.
#include "Recipe.h"
#include "TexturedGeometry.h"
#include "LightReferenceRig.h"
#include "mgfx/Engine.h"
#include "mgfx/nature/ProceduralMaterialBake.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
template<class T> bool number(std::string_view s, T& value) {
    const auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),value);
    return ec==std::errc{} && end==s.data()+s.size();
}
bool writePpm(const std::string& path,const mgfx::vk::CaptureResult& image) {
    const bool bgra=image.format==VK_FORMAT_B8G8R8A8_SRGB || image.format==VK_FORMAT_B8G8R8A8_UNORM;
    const bool rgba=image.format==VK_FORMAT_R8G8B8A8_SRGB || image.format==VK_FORMAT_R8G8B8A8_UNORM;
    if (!image.pixels || (!bgra && !rgba)) return false;
    std::ofstream out(path,std::ios::binary);
    out<<"P6\n"<<image.width<<' '<<image.height<<"\n255\n";
    for(std::size_t i=0,n=std::size_t(image.width)*image.height;i<n;++i) {
        const auto* p=image.pixels+4*i;
        const char rgb[]{char(p[bgra?2:0]),char(p[1]),char(p[bgra?0:2])};
        out.write(rgb,3);
    }
    out.close();return bool(out);
}
void module(std::ostream& out,const char* prefix,const std::string& path,
            const mgfx::ShaderModuleContentIdentity& id) {
    constexpr char hex[]="0123456789abcdef";
    out<<prefix<<"_path="<<path<<'\n'<<prefix<<"_bytes="<<id.byteCount<<'\n'<<prefix<<"_sha256=";
    for(auto b:id.sha256)out<<hex[b>>4u]<<hex[b&15u];
    out<<'\n';
}
bool writeReceipt(const std::string& path,std::string_view mode,const std::filesystem::path& shaderDir,
                  const mgfx::pbr::LightSourceRegistry& lights,const mgfx::MeshRecipeReport& report,
                  const mgfx::vk::CaptureOutcome& outcome,double requestedAt) {
    const auto stats=lights.snapshot();
    std::ofstream out(path+".lighting.txt");
    out<<std::setprecision(9)<<"reference_path="<<mode<<'\n'
       <<"shader_directory="<<shaderDir.string()<<'\n'
       <<"submission="<<outcome.submissionSerial<<'\n'<<"capture_request_seconds="<<requestedAt<<'\n'
       <<"capture_extent="<<outcome.image.width<<'x'<<outcome.image.height<<'\n'
       <<"authored_active="<<stats.activeCount<<'\n'<<"occupied_slot_span="<<stats.occupiedSlotSpan<<'\n'
       <<"registry_capacity="<<stats.capacity<<'\n'<<"holes_in_span="<<(stats.occupiedSlotSpan-stats.activeCount)<<'\n'
       <<"intersection_basis=all 160 point lights have range zero, which the current culler treats as unlimited\n"
       <<"gpu_cluster_count=unobserved (no readback)\n"
       <<"cluster_policy=up to 128 intersecting slots use a list; larger counts walk the full occupied span\n"
       <<"truncated_control=synthetic first 128 registry slots only; not a reproduction of the prior culler\n"
       <<"camera_eye=4,3,6\ncamera_target=0,0.2,0\nfov_y_degrees=45\nexposure=1\n"
       <<"rock_material_generator=3\nrock_seed=42\ntexture_extent=512\n"
       <<"shadow_policy=disabled for light contribution comparison\n";
    const auto shader=std::find_if(report.main.shaders.begin(),report.main.shaders.end(),[](const auto& e){
        return e.surface==mgfx::MeshRecipeSurface::Opaque && !e.doubleSided && !e.compact &&
               !e.waterVertex && !e.reflectionClip && e.loadedIdentityVerified;
    });
    const bool verified=report.main.status==mgfx::MeshRecipeStatus::Ready && shader!=report.main.shaders.end();
    out<<"mesh_loaded_identity_verified="<<(verified?"true":"false")<<'\n';
    if(verified) {
        module(out,"vertex",shader->vertexPath,shader->shaders.vertex);
        module(out,"fragment",shader->fragmentPath,shader->shaders.fragment);
    }
    for(std::uint32_t i=0;i<stats.occupiedSlotSpan;++i) {
        const auto& light=lights.slots[i];
        if(light.kind==mgfx::pbr::LightKind::None) {out<<"slot "<<i<<" none\n";continue;}
        out<<"slot "<<i<<" point position "<<light.positionOrDirection.x<<' '<<light.positionOrDirection.y<<' '
           <<light.positionOrDirection.z<<" color "<<light.color.x<<' '<<light.color.y<<' '<<light.color.z
           <<" radiance "<<light.radiance<<" range "<<light.rangeMeters<<'\n';
    }
    out.close();return bool(out) && verified;
}
}

int main(int argc,char** argv) try {
    std::string mode="clustered",capture,shaderDirectory;
    double seconds=0,captureAt=5;
    for(int i=1;i<argc;++i) {
        const std::string_view arg(argv[i]);
        if(arg=="--help") {
            std::cout<<"nature_light_reference [--path clustered|direct|truncated] [--shader-dir DIR] "
                       "[--seconds N] [--capture FILE.ppm --capture-at N]\n";
            return 0;
        }
        if(++i>=argc)throw std::runtime_error("missing option value");
        const std::string_view value(argv[i]);
        if(arg=="--path" && (value=="clustered" || value=="direct" || value=="truncated")) {mode=value;continue;}
        if(arg=="--shader-dir" && !value.empty()) {shaderDirectory=value;continue;}
        if(arg=="--seconds" && number(value,seconds) && std::isfinite(seconds) && seconds>0)continue;
        if(arg=="--capture-at" && number(value,captureAt) && std::isfinite(captureAt) && captureAt>=0)continue;
        if(arg=="--capture" && !value.empty()) {capture=value;continue;}
        throw std::runtime_error("invalid option or value: "+std::string(arg));
    }
    if(!capture.empty() && seconds>0 && captureAt>=seconds)throw std::runtime_error("capture must precede shutdown");
    if(shaderDirectory.empty()) {
        if(mode!="clustered")throw std::runtime_error("direct/truncated requires a prepared shader directory");
#ifdef MGFX_NATURE_SHADER_DIR
        shaderDirectory=MGFX_NATURE_SHADER_DIR;
#else
        throw std::runtime_error("--shader-dir is required");
#endif
    }
    const auto marker=std::filesystem::path(shaderDirectory)/"light-reference.mode";
    if(std::filesystem::exists(marker)) {
        std::ifstream in(marker);std::string recorded;std::getline(in,recorded);
        if(!in || recorded!=mode)throw std::runtime_error("shader set does not match requested reference path");
    } else if(mode!="clustered") throw std::runtime_error("prepared reference marker missing");

    using namespace mgfx;
    const nature_example::Recipe recipe{};
    const auto source=nature_example::unwrapRockSeam(nature_example::build(recipe));
    std::vector<vk::Vertex> vertices;vertices.reserve(source.vertices.size());
    for(const auto& v:source.vertices) {
        vk::Vertex d{};d.position={v.p.x,v.p.y,v.p.z};d.normal={v.n.x,v.n.y,v.n.z};
        d.uv={v.uv.x,v.uv.y};d.color={v.c.x,v.c.y,v.c.z,v.alpha};
        const auto t=nature_example::rockTangent(v);d.tangent={t.x,t.y,t.z,1};vertices.push_back(d);
    }
    auto indices=source.indices;
    for(std::size_t i=0;i+2<indices.size();i+=3)std::swap(indices[i+1],indices[i+2]);
    vk::Context::CreateInfo ci{};ci.title="mGFX clustered light reference";ci.shaderBinaryDirectory=shaderDirectory;
    vk::Context context(ci);vk::Swapchain swap(context);vk::FrameLoop loop(context,swap);
    Engine::Config config{};config.quality=RenderQuality::basic();
    config.quality.shadowsEnabled=false;config.quality.shadowAtlasEnabled=false;
    config.clusteredStudioPbr=true;config.meshRecipes.enabled=true;
    config.postProcess.exposure=1.0f;
#ifdef MGFX_DEMO_SHADER_DIR
    config.shaderSourceDir=MGFX_DEMO_SHADER_DIR;
#endif
    Engine engine(context,swap,loop,config);engine.setAutoExposureEnabled(false);
    vk::Mesh rockMesh(context,vertices,indices);
    auto groundMesh=vk::Mesh::makePlane(context,8.0f,1);
    pbr::Material surface{};surface.baseColorFactor=math::vec4(1.0f);surface.metallic=0;surface.roughness=.85f;
    const auto surfaceHandle=engine.materials()->createUniqueMaterial(surface);
    nature::SurfaceMaterialRecipe materialRecipe;materialRecipe.family=nature::MaterialFamily::Rock;materialRecipe.seed=42;
    const auto materialImages=nature::bakeMaterial(context,materialRecipe,512);
    engine.materials()->updateMaterialImageBindings(surfaceHandle,nature::materialBindings(*materialImages));

    const auto lights=nature_example::denseLightReferenceRig();
    const auto stats=lights.snapshot();
    if(stats.activeCount!=160 || stats.occupiedSlotSpan!=199 || stats.capacity!=pbr::kMaxLightSlots)
        throw std::runtime_error("unexpected dense light fixture");
    engine.setLights(lights);
    const auto report=engine.meshRecipeReport();
    if(report.main.status!=MeshRecipeStatus::Ready)throw std::runtime_error("mesh reference recipe not ready: "+report.main.diagnostic);
    std::cout<<"path="<<mode<<" active="<<stats.activeCount<<" span="<<stats.occupiedSlotSpan
             <<" holes="<<(stats.occupiedSlotSpan-stats.activeCount)<<" capacity="<<stats.capacity
             <<" unbounded_range_lights=160 cluster_count=unobserved\n";
    const Camera camera{.eye={4,3,6},.target={0,.2f,0},.fovYRad=math::radians(45.0f)};
    math::mat4 groundModel(1);groundModel[3].y=-.38f;
    const auto start=std::chrono::steady_clock::now();
    bool requested=false,captureFailed=false;
    auto* window=context.window().glfw();
    while(!context.shouldClose()) {
        context.pollEvents();
        const double elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
        if(glfwGetKey(window,GLFW_KEY_ESCAPE)==GLFW_PRESS)break;
        if(!capture.empty() && !requested && elapsed>=captureAt) {
            const auto captureReport=engine.meshRecipeReport();
            const auto admission=loop.requestCaptureOutcome([&,elapsed,captureReport](const vk::CaptureOutcome& outcome) {
                if(outcome.status!=vk::CaptureStatus::Completed || !writePpm(capture,outcome.image) ||
                   !writeReceipt(capture,mode,shaderDirectory,lights,captureReport,outcome,elapsed)) {
                    std::cerr<<"capture or loaded shader receipt failed\n";captureFailed=true;return;
                }
                std::cout<<"capture requested at "<<elapsed<<" s; submission "<<outcome.submissionSerial<<" -> "<<capture<<'\n';
            });
            if(admission==vk::CaptureAdmission::Accepted)requested=true;
        }
        engine.runFrame(camera,[&](Drawable& draw){
            draw.draw(rockMesh,surfaceHandle,math::mat4(1));
            draw.draw(groundMesh,surfaceHandle,groundModel);
        });
        if(seconds>0 && elapsed>=seconds)break;
    }
    if(loop.finishCaptures()!=VK_SUCCESS)throw std::runtime_error("capture retirement failed");
    engine.waitIdle();
    return ((!capture.empty() && !requested) || captureFailed)?1:0;
} catch(const std::exception& e) {
    std::fprintf(stderr,"nature light reference: %s\n",e.what());return 1;
}

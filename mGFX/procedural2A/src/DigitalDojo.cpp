#include "mgfx/procedural2A/DigitalDojo.h"
#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TexturePayload.h"
#include "Canonical.h"
#include "MeshStaging.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <new>
#include <optional>
#include <utility>

namespace mgfx::proc2a {
namespace {
constexpr unsigned kSurfaceCount = 4;
enum SurfaceIndex : unsigned { Wood, Paper, Tatami, Plaster };

struct SurfaceRequirements {
    unsigned edge;
    std::uint64_t pixels, textureBytes;
};

SurfaceRequirements surfaceRequirements(Quality quality, unsigned textureEdge) {
    const unsigned edge=std::min(textureEdge,quality==Quality::Low?64u:128u);
    if(edge<8) fail(ErrorCode::Budget,"dojo texture edge too small");
    std::uint64_t textureBytes=0;
    for(unsigned e=edge;;e=std::max(1u,e/2)) {
        textureBytes+=std::uint64_t(e)*e*4;
        if(e==1) break;
    }
    return {edge,std::uint64_t(edge)*edge,textureBytes};
}

float srgb(float v) {
    v=std::clamp(v,0.f,1.f);
    return v<=.0031308f ? v*12.92f : 1.055f*std::pow(v,1.f/2.4f)-.055f;
}

scene::TextureSource makeSurface(unsigned kind, const DigitalDojoRecipe& r,
                                 const SurfaceRequirements& requirements,
                                 WorkBudget& w, Report& report) {
    PhaseScope timing(w,Phase::Surface);
    const unsigned edge=requirements.edge;
    const std::uint64_t pixels=requirements.pixels, base=pixels*4;
    // Full mip pyramid is less than twice the base level. Charge before decode,
    // filtering scratch, payload and shared owner allocations.
    if(report.textureBytes>w.limits.textureBytes ||
       requirements.textureBytes>w.limits.textureBytes-report.textureBytes)
        fail(ErrorCode::Budget,"dojo texture budget");
    w.allocate(base*4+1024); w.spend(pixels*8);
    scene::DecodedImage image; image.width=edge; image.height=edge; image.ok=true;
    image.pixels=scene::DecodedImage::pixels_type(new std::uint8_t[base], scene::DecodedImage::Deleter{false});
    const float phase=unit(seed(r.masterSeed,"digital-dojo-surface",kind))*6.2831853f;
    const std::array<vec3,kSurfaceCount> colors{{{.105f,.075f,.052f},{.48f,.47f,.40f},
                                                  {.26f,.265f,.195f},{.17f,.18f,.17f}}};
    for(unsigned y=0;y<edge;++y) {
        const float v=(float(y)+.5f)/edge;
        const float rowCos=std::cos(6.2831853f*v);
        const float woodRowSin=kind==Wood?std::sin(6.2831853f*v):0.f;
        for(unsigned x=0;x<edge;++x) {
            const float u=(float(x)+.5f)/edge;
            float shade=.91f+.055f*rowCos+.025f*std::sin(6.2831853f*u+phase);
            if(kind==Wood) shade*=.91f+.09f*std::sin(6.2831853f*u*5+.4f*woodRowSin+phase);
            if(kind==Paper) shade*=.96f+.04f*std::cos(6.2831853f*u*3);
            if(kind==Tatami) {
                // Metric UVs repeat every metre. Dark borders live in the texture,
                // so the play envelope has no raised mat edges or extra geometry.
                const bool border=u<.035f||u>.965f||v<.018f||v>.982f;
                shade*=border?.40f:(.93f+.07f*std::cos(6.2831853f*u*16));
            }
            for(unsigned c=0;c<3;++c) image.pixels[(y*edge+x)*4+c]=
                static_cast<std::uint8_t>(std::lround(srgb(colors[kind][c]*shade)*255));
            image.pixels[(y*edge+x)*4+3]=255;
        }
    }
    scene::TextureSource source; source.role=scene::TextureSource::Role::Color; source.sRGB=true;
    auto payload=scene::TexturePayload::fromDecodedRgba8(image,source);
    if(!scene::validateTexturePayload(payload).ok||payload.bytes().size()!=requirements.textureBytes)
        fail(ErrorCode::Geometry,"invalid dojo texture");
    report.textureBytes+=payload.bytes().size();
    report.textureSha256.emplace_back(payload.contentSha256());
    source.verifiedContentSha256=std::string(payload.contentSha256());
    source.preparedPayload=std::make_shared<const scene::TexturePayload>(std::move(payload));
    return source;
}

constexpr Box kPlayKeepout{{-3,0,-6},{3,3.5f,3}};

struct BoxSource {
    const vec3 size;
    std::optional<Mesh> mesh{};
};

void addStagedBox(detail::MeshStaging& staging, Mesh& target, BoxSource& source, vec3 center) {
    // Strict intersection permits the floor's top face to meet y=0, but
    // prevents any positive-volume geometry in the swept play envelope.
    const Box bounds{center-source.size*.5f,center+source.size*.5f};
    if(!finite(source.size)||!finite(center)||glm::any(glm::lessThanEqual(source.size,vec3(0)))||
       overlaps(bounds,kPlayKeepout))
        fail(ErrorCode::Placement,"dojo structure intersects play keepout or has invalid bounds");
    // Admission and lazy construction use the same immutable dimensions.
    if(!source.mesh) source.mesh.emplace(box(source.size));
    staging.appendPiece(target,*source.mesh,glm::translate(mat4(1),center));
}

// Normal points inward, with v=0 at the top. The two triangles' winding
// follows that normal, independent of which side wall receives the panel.
void panel(Mesh& m, float x, float z, bool left,
           const std::optional<DigitalDojoPanelSize>& size, bool readableUvs) {
    const vec3 n=left?vec3(1,0,0):vec3(-1,0,0);
    const vec3 tangent=left?vec3(0,0,1):vec3(0,0,-1);
    // Keep the original literal operations on the absent-size path. Computing
    // the old bottom from top minus height can change its float representation.
    const float half=size ? size->width*.5f : .65f;
    const float top=3.75f, bottom=size ? top-size->height : 1.40f;
    if(overlaps(Box{{x,bottom,z-half},{x,top,z+half}},kPlayKeepout))
        fail(ErrorCode::Placement,"code panel intersects play keepout");
    const auto start=static_cast<std::uint32_t>(m.vertices.size());
    const vec3 center(x,0,z);
    for(auto uv:{vec2(0,0),vec2(1,0),vec2(1,1),vec2(0,1)}) {
        vec3 p=center+tangent*((uv.x-.5f)*2*half); p.y=top+(bottom-top)*uv.y;
        m.vertices.push_back({p,n,uv,vec4(1),vec4(tangent,1)});
        if(readableUvs) {
            auto& vertex=m.vertices.back();
            vertex.uv.x=1.f-vertex.uv.x;
            vertex.tangent=vec4(-tangent,-1.f);
        }
    }
    for(auto i:{0u,1u,2u,0u,2u,3u}) m.indices.push_back(start+i);
}

scene::MeshData convert(Mesh&& m, std::string_view name, float floorY, bool illuminate=false) {
    scene::MeshData out; out.name=name;
    out.sourceHasNormals=out.sourceHasUv0=out.sourceHasTangents=out.sourceHasColors=true;
    out.vertices.reserve(m.vertices.size());
    for(const auto& v:m.vertices) {
        scene::Vertex s; s.normal=v.normal; s.uv=v.uv;
        // Static, broad light field for unlit materials; this is not shadow
        // transport. Height softens the lower walls while overhead-facing
        // surfaces receive a modest lift. Code panels retain their own color.
        const float height=std::clamp(v.position.y/4.5f,0.f,1.f);
        const float light=illuminate ? .72f+.18f*height+.08f*std::max(0.f,v.normal.y) : 1.f;
        s.position=v.position; s.position.y+=floorY;
        s.color=v.color*vec4(vec3(light),1); s.tangent=v.tangent; out.vertices.push_back(s);
    }
    out.indices=std::move(m.indices);
    return out;
}
void addSceneMesh(scene::Scene& s, scene::MeshData mesh, scene::TextureSource tex,
                  std::string_view name) {
    scene::MaterialDef material; material.name=name; material.unlit=true;
    material.metallicFactor=0; material.roughnessFactor=1;
    material.baseColor=static_cast<scene::TextureIndex>(s.textures.size());
    scene::SceneObject object; object.name=name;
    object.mesh=static_cast<scene::MeshIndex>(s.meshes.size());
    object.material=static_cast<scene::MaterialIndex>(s.materials.size()); object.castShadows=false;
    s.textures.push_back(std::move(tex)); s.materials.push_back(std::move(material));
    s.meshes.push_back(std::move(mesh)); s.objects.push_back(std::move(object));
}

Id shortHash(std::string_view s) {
    Id n=0; for(unsigned i=0;i<16;++i) { char c=s[i]; n=(n<<4)|Id(c<='9'?c-'0':c-'a'+10); } return n;
}
void hashScene(Canonical& h,const scene::Scene& s) {
    h.text(s.sourceFormat); h.u64(s.meshes.size());
    for(const auto& m:s.meshes) {
        h.text(m.name); h.u64(m.vertices.size()); h.u64(m.indices.size());
        for(const auto& v:m.vertices) {h.vector(v.position);h.vector(v.normal);h.vector(v.uv);h.vector(v.color);h.vector(v.tangent);}
        for(auto i:m.indices) h.u32(i);
    }
    h.u64(s.textures.size());
    for(const auto& t:s.textures) {
        h.text(t.verifiedContentSha256); h.u8(t.sRGB); h.u32(static_cast<unsigned>(t.role));
        h.u32(static_cast<unsigned>(t.wrapU)); h.u32(static_cast<unsigned>(t.wrapV));
        h.u32(static_cast<unsigned>(t.mag)); h.u32(static_cast<unsigned>(t.min));
        const auto& p=*t.preparedPayload; h.u32(static_cast<unsigned>(p.format()));
        h.u32(p.width()); h.u32(p.height()); h.u32(p.mipLevels());
    }
    h.u64(s.materials.size());
    for(const auto& m:s.materials) {
        h.text(m.name);h.vector(m.baseColorFactor);h.number(m.metallicFactor);h.number(m.roughnessFactor);
        h.vector(m.emissiveFactor);h.number(m.emissiveStrength);h.u32(static_cast<std::uint32_t>(m.baseColor));
        h.u32(static_cast<unsigned>(m.alphaMode));h.u8(m.unlit);h.u8(m.doubleSided);
    }
    h.u64(s.objects.size());
    for(const auto& o:s.objects) {h.text(o.name);h.matrix(o.transform);h.u32(o.mesh);h.u32(o.material);h.u8(o.castShadows);}
}
void identities(DigitalDojoEnvironment& out,const DigitalDojoRecipe& r,const Limits& l) {
    Canonical recipe("proc2a-digital-dojo-recipe-v2"); recipe.u64(r.masterSeed); recipe.u8(static_cast<unsigned>(r.quality));
    recipe.number(r.floorY);
    recipe.u64(r.rain.masterSeed);recipe.u32(r.rain.columns);recipe.u32(r.rain.rows);recipe.u32(r.rain.cellPixels);
    recipe.u32(r.rain.frameCount);recipe.number(r.rain.framesPerSecond);recipe.number(r.rain.density);
    // Preserve the original v2 preimage for the default style; non-default
    // controls are encoded in a versioned extension in a fixed byte order.
    if(r.rain.direction!=CodeRainDirection::Down||r.rain.trailRows!=0||r.rain.palette.has_value()) {
        recipe.text("code-rain-style-v1");
        recipe.u32(static_cast<std::uint32_t>(r.rain.direction));
        recipe.u32(r.rain.trailRows);
        recipe.u8(r.rain.palette.has_value());
        if(r.rain.palette) {
            for(auto channel:r.rain.palette->head) recipe.u8(channel);
            for(auto channel:r.rain.palette->trail) recipe.u8(channel);
            for(auto channel:r.rain.palette->background) recipe.u8(channel);
        }
    }
    // Cadence changes authored intent even if a sparse flipbook aliases or no
    // columns are visible. Keep all earlier default/style preimages intact.
    if(r.rain.cycleMultiplier!=1) {
        recipe.text("code-rain-cadence-v1");
        recipe.u32(r.rain.cycleMultiplier);
    }
    // Glyph transport is authored intent even when no columns are visible or
    // sampling aliases the motion. Keep prior recipe preimages byte-identical.
    if(r.rain.glyphMotion!=CodeRainGlyphMotion::FixedCells) {
        recipe.text("code-rain-glyph-motion-v1");
        recipe.u32(static_cast<std::uint32_t>(r.rain.glyphMotion));
    }
    // Per-column flow is authored intent even if inactive or one-row panels
    // produce identical pixels. Uniform retains every earlier recipe preimage.
    if(r.rain.columnFlow!=CodeRainColumnFlow::Uniform) {
        recipe.text("code-rain-column-flow-v1");
        recipe.u32(static_cast<std::uint32_t>(r.rain.columnFlow));
    }
    if(r.panelSize) {
        recipe.text("code-rain-panel-size-v1");
        recipe.number(r.panelSize->width);recipe.number(r.panelSize->height);
    }
    if(r.readablePanelUvs) recipe.text("viewer-readable-panel-uv-v1");
    out.report.recipeSha256=recipe.finish();out.report.recipeHash=shortHash(out.report.recipeSha256);
    Canonical modules("proc2a-digital-dojo-modules");modules.text("core");modules.u32(1);modules.text("animation");modules.u32(1);
    out.report.modulesSha256=modules.finish();out.report.moduleHash=shortHash(out.report.modulesSha256);
    Canonical budget("proc2a-digital-dojo-budget");
    for(auto n:{l.uniqueTriangles,l.expandedTriangles,l.instances,l.materials,l.textureBytes,l.transientBytes,l.nodes,l.edges,l.work}) budget.u64(n);
    for(auto n:{l.textureEdge,l.animationChannels,l.dynamicInstances,l.drawCommands}) budget.u32(n);
    out.report.budgetSha256=budget.finish();
    Canonical layout("proc2a-digital-dojo-layout");layout.box(out.layout.bounds);layout.u64(out.layout.keepouts.size());
    for(const auto& b:out.layout.keepouts)layout.box(b);
    layout.u64(out.layout.groundKeepouts.size());for(const auto& b:out.layout.groundKeepouts)layout.box(b);
    layout.u64(out.layout.anchors.size());for(const auto& a:out.layout.anchors){layout.u64(a.id);layout.vector(a.root);layout.box(a.reservation);}
    out.report.layoutSha256=layout.finish();out.report.layoutHash=shortHash(out.report.layoutSha256);
    Canonical output("proc2a-digital-dojo-output");hashScene(output,out.architecture);output.u64(out.codeFrames.size());
    for(const auto& f:out.codeFrames)hashScene(output,f);
    out.report.outputSha256=output.finish();out.report.outputHash=shortHash(out.report.outputSha256);
    Canonical animation("proc2a-digital-dojo-animation");animation.number(out.framesPerSecond);animation.u64(out.codeFrames.size());
    for(const auto& f:out.codeFrames) animation.text(f.textures.front().verifiedContentSha256);
    out.report.animationSha256=animation.finish();
}
} // namespace

std::expected<DigitalDojoEnvironment,Error> compileDigitalDojo(
    const DigitalDojoRecipe& r,const Limits& limits,const bool* cancelled) {
    try {
#if !MGFX_PROC2A_ANIMATION
        fail(ErrorCode::MissingCapability,"digital dojo requires animation module");
#endif
        if(static_cast<unsigned>(r.quality)>static_cast<unsigned>(Quality::High))
            fail(ErrorCode::InvalidRecipe,"invalid dojo quality");
        if(!std::isfinite(r.floorY)||r.floorY < -10.f||r.floorY > 10.f)
            fail(ErrorCode::InvalidRecipe,"invalid dojo floor elevation");
        // The bounded footprint fits the existing side bays between posts and
        // rails; it does not change the play keepout or the texture recipe.
        if(r.panelSize&&(!std::isfinite(r.panelSize->width)||!std::isfinite(r.panelSize->height)||
                         r.panelSize->width<.1f||r.panelSize->width>3.2f||
                         r.panelSize->height<.1f||r.panelSize->height>2.4f))
            fail(ErrorCode::InvalidRecipe,"invalid dojo code panel size");
        // Reject invalid rain before building the room. The baker repeats this
        // same admission against its remaining texture allowance before baking.
        const auto rainRequirements=preflightCodeRain(r.rain,limits);
        if(!rainRequirements) return std::unexpected(rainRequirements.error());
        const auto surfaces=surfaceRequirements(r.quality,limits.textureEdge);
        // All four surfaces share one resolved edge. Admit the complete resident
        // set before geometry or pixel preparation; subtraction cannot wrap.
        const auto architectureTextureBytes=kSurfaceCount*surfaces.textureBytes;
        if(architectureTextureBytes>limits.textureBytes||
           rainRequirements->textureBytes>limits.textureBytes-architectureTextureBytes)
            fail(ErrorCode::Budget,"digital dojo combined resident texture budget");
        constexpr std::uint64_t architectureBoxes=96;
        constexpr std::uint64_t archTriangles=architectureBoxes*12, frameTriangles=8;
        const std::uint64_t frames=r.rain.frameCount, resident=archTriangles+frames*frameTriangles;
        const std::uint64_t active=archTriangles+frameTriangles, materials=kSurfaceCount+frames;
        if(resident>limits.uniqueTriangles||active>limits.expandedTriangles||materials>limits.materials||
           kSurfaceCount+frames>limits.instances||kSurfaceCount+1>limits.drawCommands||
           limits.animationChannels<1||frames>limits.dynamicInstances)
            fail(ErrorCode::Budget,"digital dojo resident or active scene budget");
        const auto start=std::chrono::steady_clock::now(); WorkBudget w{limits};w.cancelled=cancelled;w.spend();
        // Bounds include temporary proc2a meshes, their conversions, scene and
        // frame metadata. Separate baker/surface allocations are charged below.
        w.allocate(architectureBoxes*(120*sizeof(Vertex)+180*sizeof(std::uint32_t)+24*sizeof(scene::Vertex)+36*sizeof(std::uint32_t))+
                   frames*(16*sizeof(Vertex)+24*sizeof(std::uint32_t)+16*sizeof(scene::Vertex)+24*sizeof(std::uint32_t)+
                           sizeof(scene::Scene)+sizeof(scene::MeshData)+sizeof(scene::MaterialDef)+sizeof(scene::TextureSource)+sizeof(scene::SceneObject)+1024)+8192);
        // Charge mesh creation, validation, conversion and canonical traversal
        // before they run. A vertex contributes many scalar hash operations.
        w.spend(architectureBoxes*(24*32+36*4)+frames*(16*32+24*4)+4096+
                architectureBoxes*architectureBoxes*36); // conservative geometry-work allowance
        DigitalDojoEnvironment out;
        Box playKeepout=kPlayKeepout;
        playKeepout.min.y+=r.floorY; playKeepout.max.y+=r.floorY;
        out.layout.keepouts.push_back(playKeepout);
        out.architecture.sourceFormat="PROCEDURAL";
        w.enterPhase(Phase::Geometry);
        std::array<Mesh,kSurfaceCount> meshes;
        for(auto& m:meshes){m.vertices.reserve(architectureBoxes*24);m.indices.reserve(architectureBoxes*36);}
        detail::MeshStaging staging;
        const auto addBox=[&](Mesh& target, BoxSource& source, vec3 center) {
            addStagedBox(staging,target,source,center);
        };
        const auto addSingleBox=[&](Mesh& target, vec3 size, vec3 center) {
            BoxSource source{size};
            addStagedBox(staging,target,source,center);
        };
        // Enclosure surfaces are complete; all details sit on their inner faces.
        addSingleBox(meshes[Tatami],{15,.05f,21},{0,-.025f,-2});
        addSingleBox(meshes[Plaster],{15,.08f,21},{0,4.54f,-2});
        {
            BoxSource sideWall{{.08f,4.5f,21}}, endWall{{15,4.5f,.08f}};
            addBox(meshes[Wood],sideWall,{-7.54f,2.25f,-2});
            addBox(meshes[Wood],sideWall,{7.54f,2.25f,-2});
            addBox(meshes[Wood],endWall,{0,2.25f,-12.54f});
            addBox(meshes[Wood],endWall,{0,2.25f,8.54f});
        }
        // Paper bays and dark framing are merged by surface, not by slat.
        {
            BoxSource post{{.16f,4.5f,.16f}};
            {
                BoxSource sidePaper{{.025f,2.6f,3.24f}}, sideVertical{{.045f,2.55f,.055f}},
                          sideHorizontal{{.045f,.055f,3.20f}}, sideRail{{.15f,.16f,20.9f}};
                for(float side:{-1.f,1.f}) {
                    for(int i=0;i<6;++i) {
                        float z=-10.75f+3.5f*i;
                        addBox(meshes[Paper],sidePaper,{side*7.48f,2.62f,z});
                        addBox(meshes[Wood],sideVertical,{side*7.43f,2.62f,z});
                        addBox(meshes[Wood],sideHorizontal,{side*7.43f,2.62f,z});
                    }
                    for(int i=0;i<7;++i) {
                        float z=-12.45f+3.4833333f*i;
                        addBox(meshes[Wood],post,{side*7.40f,2.25f,z});
                    }
                    addBox(meshes[Wood],sideRail,{side*7.40f,1.25f,-2});
                    addBox(meshes[Wood],sideRail,{side*7.40f,3.98f,-2});
                }
            }
            {
                BoxSource endPaper{{4.76f,2.6f,.025f}}, endVertical{{.055f,2.55f,.045f}},
                          endHorizontal{{4.72f,.055f,.045f}}, endRail{{14.8f,.16f,.15f}};
                for(float z:{-12.40f,8.40f}) {
                    for(float x:{-5.f,0.f,5.f}) {
                        addBox(meshes[Paper],endPaper,{x,2.62f,z});
                        const float gridZ=z<0?z+.04f:z-.04f;
                        addBox(meshes[Wood],endVertical,{x,2.62f,gridZ});
                        addBox(meshes[Wood],endHorizontal,{x,2.62f,gridZ});
                    }
                    for(float x:{-7.4f,-2.5f,2.5f,7.4f}) addBox(meshes[Wood],post,{x,2.25f,z});
                    addBox(meshes[Wood],endRail,{0,1.25f,z});
                    addBox(meshes[Wood],endRail,{0,3.98f,z});
                }
            }
        }
        {
            BoxSource ceilingBeam{{14.65f,.18f,.20f}};
            for(float z:{-10.f,-7.f,-4.f,-1.f,2.f,5.f})
                addBox(meshes[Wood],ceilingBeam,{0,4.32f,z});
        }
        // Reconcile the fixed preflight count with the actual geometry before
        // conversion, so changes to the composition cannot bypass the limits.
        std::uint64_t actual=0;for(const auto& m:meshes)actual+=m.indices.size()/3;
        if(actual!=archTriangles)fail(ErrorCode::Geometry,"digital dojo fixed box count changed");
        if(actual+frames*frameTriangles>limits.uniqueTriangles||actual+frameTriangles>limits.expandedTriangles)
            fail(ErrorCode::Budget,"digital dojo triangle budget");
        for(unsigned i=0;i<kSurfaceCount;++i) {
            finish(meshes[i]);validate(meshes[i]);
        }
        Mesh panels;panels.vertices.reserve(16);panels.indices.reserve(24);
        // Bay centres avoid the load-bearing posts; the vertical extent also
        // clears both horizontal rails. Panels sit in front of screen mullions.
        for(float z:{-7.25f,3.25f}) {panel(panels,-7.36f,z,true,r.panelSize,r.readablePanelUvs);panel(panels,7.36f,z,false,r.panelSize,r.readablePanelUvs);}
        finish(panels);validate(panels);
        out.layout.bounds=meshes[0].bounds;
        for(const auto& m:meshes) {
            out.layout.bounds.min=glm::min(out.layout.bounds.min,m.bounds.min);
            out.layout.bounds.max=glm::max(out.layout.bounds.max,m.bounds.max);
        }
        out.layout.bounds.min.y+=r.floorY; out.layout.bounds.max.y+=r.floorY;
        w.enterPhase(Phase::Compile);
        for(unsigned i=0;i<kSurfaceCount;++i) {
            auto tex=makeSurface(i,r,surfaces,w,out.report);
            addSceneMesh(out.architecture,convert(std::move(meshes[i]),"dojo-surface-"+std::to_string(i),r.floorY,true),std::move(tex),"dojo-surface-"+std::to_string(i));
        }
        if(out.report.textureBytes!=architectureTextureBytes)
            fail(ErrorCode::Geometry,"digital dojo architecture texture accounting mismatch");
        // The child receives an explicit remaining allowance. The shared work
        // budget keeps its original host limits throughout preparation.
        auto sequence=bakeCodeRain(r.rain,w,limits.textureBytes-out.report.textureBytes);
        if(!sequence) return std::unexpected(sequence.error());
        if(sequence->textureBytes!=rainRequirements->textureBytes)
            fail(ErrorCode::Geometry,"digital dojo rain texture accounting mismatch");
        out.report.textureBytes+=sequence->textureBytes;
        out.report.textureSha256.insert(out.report.textureSha256.end(),sequence->textureSha256.begin(),sequence->textureSha256.end());
        out.framesPerSecond=sequence->framesPerSecond;out.codeFrames.reserve(frames);
        // Geometry is identical across the flipbook; only the texture changes.
        // Each scene still owns its mesh. Transfer the prototype into the last
        // frame so the existing resident-mesh allowance also covers this owner.
        auto panelMesh=convert(std::move(panels),"dojo-code-panels",r.floorY);
        for(auto& tex:sequence->frames) {
            scene::Scene frame;frame.sourceFormat="PROCEDURAL";
            auto frameMesh=&tex==&sequence->frames.back() ? std::move(panelMesh) : panelMesh;
            addSceneMesh(frame,std::move(frameMesh),std::move(tex),"dojo-code-panels");
            if(scene::validateScene(frame).hasErrors())fail(ErrorCode::Geometry,"invalid dojo frame");
            out.codeFrames.push_back(std::move(frame));
        }
        if(scene::validateScene(out.architecture).hasErrors())fail(ErrorCode::Geometry,"invalid dojo architecture");
        out.report.uniqueTriangles=actual+frames*frameTriangles;out.report.expandedTriangles=actual+frameTriangles;
        out.report.instances=kSurfaceCount+frames;out.report.materials=static_cast<std::uint32_t>(materials);
        out.report.dynamicInstances=static_cast<std::uint32_t>(frames);out.report.requestedFeatures=out.report.admittedFeatures=1;
        out.report.work=w.work;out.report.transientBytes=w.allocationBytes;out.report.nodes=w.nodes;out.report.edges=w.edges;
        identities(out,r,limits);w.enterPhase(w.activePhase);out.report.phaseMs=w.phaseMs;
        out.report.compileMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        return out;
    } catch(const Failure& e) {return std::unexpected(e.error);}
      catch(const std::bad_alloc&) {return std::unexpected(Error{ErrorCode::Budget,"digital dojo allocation failed"});}
}
} // namespace mgfx::proc2a

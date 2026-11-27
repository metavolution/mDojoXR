#include "mgfx/procedural2A/Geometry.h"
#include "mgfx/procedural2A/Patterns.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
namespace mgfx::proc2a {
void finish(Mesh&m) {
    if(m.indices.empty()) {m.bounds={};return;}
    m.bounds={vec3(std::numeric_limits<float>::max()),vec3(std::numeric_limits<float>::lowest())};
    for(auto i:m.indices){if(i>=m.vertices.size())fail(ErrorCode::Geometry,"index outside bounds source");const auto&v=m.vertices[i];m.bounds.min=glm::min(m.bounds.min,v.position);m.bounds.max=glm::max(m.bounds.max,v.position);}
}
void validate(const Mesh&m) {
    if(m.indices.empty()||m.indices.size()%3||m.vertices.size()>1'000'000||m.indices.size()>3'000'000)
        fail(ErrorCode::Geometry,"empty/oversized/non-triangular mesh");
    if(!finite(m.bounds.min)||!finite(m.bounds.max)||glm::any(glm::greaterThan(m.bounds.min,m.bounds.max)))
        fail(ErrorCode::Geometry,"invalid mesh bounds");
    for(auto&v:m.vertices) {
        if(!finite(v.position)||!finite(v.normal)||!finite(vec3(v.color))||!std::isfinite(v.color.w)||
           !finite(vec3(v.tangent))||!std::isfinite(v.tangent.w)||!std::isfinite(v.uv.x)||!std::isfinite(v.uv.y)||
           std::abs(glm::length(v.normal)-1)>.002f||std::abs(glm::length(vec3(v.tangent))-1)>.002f||
           std::abs(glm::dot(v.normal,vec3(v.tangent)))>.002f||std::abs(std::abs(v.tangent.w)-1)>.002f)
            fail(ErrorCode::Geometry,"invalid vertex or tangent basis");
    }
    for(std::size_t i=0;i<m.indices.size();i+=3) {
        auto a=m.indices[i],b=m.indices[i+1],c=m.indices[i+2];
        if(a>=m.vertices.size()||b>=m.vertices.size()||c>=m.vertices.size())fail(ErrorCode::Geometry,"index outside mesh");
        auto cross=glm::cross(m.vertices[b].position-m.vertices[a].position,m.vertices[c].position-m.vertices[a].position);
        for(auto j:{a,b,c})if(glm::any(glm::lessThan(m.vertices[j].position,m.bounds.min-vec3(1e-5f)))||glm::any(glm::greaterThan(m.vertices[j].position,m.bounds.max+vec3(1e-5f))))
            fail(ErrorCode::Geometry,"referenced geometry outside bounds");
        if(!finite(cross)||glm::dot(cross,cross)<1e-16f)fail(ErrorCode::Geometry,"zero area triangle");
        if(glm::dot(cross,m.vertices[a].normal+m.vertices[b].normal+m.vertices[c].normal)<=0)
            fail(ErrorCode::Geometry,"winding contradicts normals");
    }
}
void append(Mesh&t,const Mesh&s,const mat4&x) {
    if(t.vertices.size()+s.vertices.size()>1'000'000||t.indices.size()+s.indices.size()>3'000'000)
        fail(ErrorCode::Budget,"mesh capacity");
    const auto base=static_cast<std::uint32_t>(t.vertices.size());
    auto n=glm::transpose(glm::inverse(glm::mat3(x)));
    // The transform is constant for the whole mesh, including tangent handedness.
    const bool mirrored=glm::determinant(glm::mat3(x))<0;
    for(auto v:s.vertices) {
        v.position=vec3(x*vec4(v.position,1));v.normal=glm::normalize(n*v.normal);
        vec3 tangent=glm::mat3(x)*vec3(v.tangent);tangent-=v.normal*glm::dot(v.normal,tangent);
        v.tangent=vec4(glm::normalize(tangent),v.tangent.w*(mirrored?-1.f:1.f));
        t.vertices.push_back(v);
    }
    for(std::size_t i=0;i<s.indices.size();i+=3){t.indices.push_back(base+s.indices[i]);t.indices.push_back(base+s.indices[i+(mirrored?2:1)]);t.indices.push_back(base+s.indices[i+(mirrored?1:2)]);}
    finish(t);
}
Mesh box(vec3 size) {
    if(!finite(size)||glm::any(glm::lessThanEqual(size,vec3(0))))fail(ErrorCode::InvalidRecipe,"box dimensions");
    Mesh m;
    for(unsigned axis=0;axis<3;++axis)for(int sign:{-1,1}) {
        vec3 normal(0);normal[axis]=float(sign);
        vec3 u(0);u[(axis+1)%3]=1;vec3 v=glm::cross(normal,u);
        const auto base=static_cast<unsigned>(m.vertices.size());
        for(auto uv:{vec2(0,0),vec2(1,0),vec2(1,1),vec2(0,1)}) {
            vec3 p=(normal+u*(2*uv.x-1)+v*(2*uv.y-1))*size*.5f;
            // A metric chart prevents a 10m beam from inheriting a 10cm texel scale.
            m.vertices.push_back({p,normal,uv*vec2(glm::dot(glm::abs(u),size),glm::dot(glm::abs(v),size)),vec4(1),vec4(u,1)});
        }
        for(auto i:{0u,1u,2u,0u,2u,3u})m.indices.push_back(base+i);
    }
    finish(m);return m;
}
Mesh stone(Id seedValue,vec3 size,Quality quality,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    if(!finite(size)||glm::any(glm::lessThanEqual(size,vec3(0))))fail(ErrorCode::InvalidRecipe,"stone dimensions");
    const unsigned sides=quality==Quality::Low?8:12,rings=quality==Quality::Low?3:5;
    const unsigned vertexCount=(rings-1)*(sides+1)+2,indexCount=(rings-1)*sides*6;
    w.allocate(vertexCount*sizeof(Vertex)+indexCount*sizeof(std::uint32_t));
    Mesh mesh;mesh.vertices.reserve(vertexCount);mesh.indices.reserve(indexCount);
    const float phase=unit(seed(seedValue,"stone-shape"))*6.283185307f;
    for(unsigned i=1;i<rings;++i)for(unsigned j=0;j<=sides;++j) {
        w.spend();const float theta=float(i)*3.14159265f/float(rings),phi=float(j%sides)*6.283185307f/float(sides);
        const vec3 direction(std::sin(theta)*std::cos(phi),std::cos(theta),std::sin(theta)*std::sin(phi));
        // Low-frequency radial harmonics retain a readable stone silhouette.
        const float rough=1+.10f*std::sin(phi*3+phase)*std::sin(theta)*std::sin(theta);
        const vec3 position=direction*size*.5f*vec3(rough,1,rough);
        const vec3 normal=glm::normalize(direction/size);
        vec3 tangent(-std::sin(phi),0,std::cos(phi));tangent=glm::normalize(tangent-normal*glm::dot(normal,tangent));
        mesh.vertices.push_back({position,normal,{float(j)/float(sides),float(i)/float(rings)},vec4(1),vec4(tangent,1)});
    }
    for(unsigned i=0;i+2<rings;++i)for(unsigned j=0;j<sides;++j) {
        const auto a=i*(sides+1)+j,b=a+sides+1;
        for(auto k:{a,a+1,b,a+1,b+1,b})mesh.indices.push_back(k);
    }
    const auto top=static_cast<unsigned>(mesh.vertices.size()),bottom=top+1;
    mesh.vertices.push_back({{0,size.y*.5f,0},{0,1,0},{.5f,0},vec4(1),{1,0,0,1}});
    mesh.vertices.push_back({{0,-size.y*.5f,0},{0,-1,0},{.5f,1},vec4(1),{1,0,0,1}});
    for(unsigned j=0;j<sides;++j) {
        for(auto k:{top,j+1,j})mesh.indices.push_back(k);
        const auto a=(rings-2)*(sides+1)+j;
        for(auto k:{bottom,a,a+1})mesh.indices.push_back(k);
    }
    finish(mesh);return mesh;
}
Mesh leaf(float length,float width,std::uint32_t segments) {
    if(length<=0||width<=0||!std::isfinite(length)||!std::isfinite(width)||segments<2||segments>16)
        fail(ErrorCode::InvalidRecipe,"leaf dimensions");
    Mesh m;
    // Open opaque double-sided lens. Tip keeps finite width to avoid degeneracy.
    for(unsigned j=0;j<=segments;++j) {
        float t=float(j)/float(segments),w=width*(.025f+.975f*std::sin(t*3.14159265f));
        for(int s:{-1,1})m.vertices.push_back({{s*w*.5f,.09f*length*std::sin(t*3.14159265f),t*length},{0,1,0},{float(s+1)*.5f,t},vec4(1),{1,0,0,-1}});
    }
    for(unsigned j=0;j<segments;++j){auto a=2*j;for(auto i:{a,a+2,a+1,a+1,a+2,a+3})m.indices.push_back(i);}
    // Recompute exact vertex normals for the arched surface.
    for(unsigned j=0;j<=segments;++j){float t=float(j)/float(segments);vec3 n=glm::normalize(vec3(0,1,-.09f*3.14159265f*std::cos(t*3.14159265f)));m.vertices[2*j].normal=m.vertices[2*j+1].normal=n;}
    finish(m);return m;
}
Mesh sweep(std::span<const vec3> points,std::span<const float> radii,std::uint32_t sides,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    if(points.size()<2||points.size()!=radii.size()||points.size()>4096||sides<3||sides>16)
        fail(ErrorCode::InvalidRecipe,"sweep dimensions");
    if(glm::distance(points.front(),points.back())<1e-6f)fail(ErrorCode::Geometry,"closed sweep requires an explicit loop frame contract");
    Mesh m;vec3 previousNormal(1,0,0),previousTangent(0,1,0);float distance=0;
    const auto vertices=points.size()*(sides+1)+2*(sides+1);
    const auto indices=(points.size()-1)*sides*6+2*sides*3;
    w.allocate(vertices*sizeof(Vertex)+indices*sizeof(std::uint32_t));
    m.vertices.reserve(vertices);m.indices.reserve(indices);
    for(unsigned i=0;i<points.size();++i) {
        if(!finite(points[i])||!std::isfinite(radii[i])||radii[i]<=0)fail(ErrorCode::Geometry,"sweep point/radius");
        vec3 delta=i+1<points.size()?points[i+1]-points[i]:points[i]-points[i-1];
        if(glm::length(delta)<1e-6f)fail(ErrorCode::Geometry,"zero sweep segment");
        vec3 tangent=glm::normalize(delta);
        vec3 normal=previousNormal;
        if(i==0||glm::dot(tangent,previousTangent)<-.999f) {
            vec3 helper=std::abs(tangent.y)<.9f?vec3(0,1,0):vec3(1,0,0);
            normal=glm::normalize(glm::cross(tangent,helper));
        } else {
            // Minimal rotation transports the frame through straight/inflection points.
            vec3 axis=glm::cross(previousTangent,tangent);float c=glm::dot(previousTangent,tangent);
            normal=normal+glm::cross(axis,normal)+glm::cross(axis,glm::cross(axis,normal))/(1+c);
            normal=glm::normalize(normal-tangent*glm::dot(normal,tangent));
        }
        vec3 binormal=glm::cross(tangent,normal);
        if(i)distance+=glm::distance(points[i],points[i-1]);
        for(unsigned j=0;j<=sides;++j) {
            w.spend();float angle=float(j%sides)/float(sides)*6.283185307f;
            vec3 outward=normal*std::cos(angle)+binormal*std::sin(angle);
            vec3 du=-normal*std::sin(angle)+binormal*std::cos(angle);
            m.vertices.push_back({points[i]+outward*radii[i],outward,{float(j)/float(sides),distance},vec4(1),vec4(du,1)});
        }
        previousNormal=normal;previousTangent=tangent;
    }
    for(unsigned i=0;i+1<points.size();++i)for(unsigned j=0;j<sides;++j) {
        unsigned a=i*(sides+1)+j,b=a+sides+1;
        for(auto k:{a,a+1,b,a+1,b+1,b})m.indices.push_back(k);
    }
    // Individual branch overlaps are permitted; caps avoid visible open ends.
    for(unsigned end:{0u,static_cast<unsigned>(points.size()-1)}) {
        const vec3 normal=end?previousTangent:glm::normalize(points[0]-points[1]);
        const auto base=static_cast<unsigned>(m.vertices.size());
        vec3 u=vec3(m.vertices[end*(sides+1)].tangent);vec3 v=glm::cross(normal,u);
        m.vertices.push_back({points[end],normal,{.5f,.5f},vec4(1),vec4(u,1)});
        for(unsigned j=0;j<sides;++j){auto p=m.vertices[end*(sides+1)+j].position;vec3 q=p-points[end];m.vertices.push_back({p,normal,{.5f+glm::dot(q,u),.5f+glm::dot(q,v)},vec4(1),vec4(u,1)});}
        for(unsigned j=0;j<sides;++j){m.indices.push_back(base);m.indices.push_back(base+1+(end?j:(j+1)%sides));m.indices.push_back(base+1+(end?(j+1)%sides:j));}
    }
    finish(m);return m;
}
Mesh graphMesh(const PatternGraph&g,Representation rep,std::uint32_t sides,WorkBudget&w) {
    PhaseScope timing(w,Phase::Geometry);
    if(rep!=Representation::Tube&&rep!=Representation::Ribbon)fail(ErrorCode::InvalidRecipe,"graph mesh requires tube or ribbon representation");
    validate(g);Mesh m;
    const auto vertexLimit=g.edges.size()*(rep==Representation::Tube?4*(sides+1):4);
    const auto indexLimit=g.edges.size()*(rep==Representation::Tube?12*sides:6);
    w.allocate(vertexLimit*sizeof(Vertex)+indexLimit*sizeof(std::uint32_t));
    m.vertices.reserve(vertexLimit);m.indices.reserve(indexLimit);
    for(auto e:g.edges) {
        const auto&a=g.nodes[e.a];const auto&b=g.nodes[e.b];
        if(rep==Representation::Tube) {
            std::array<vec3,2> p{a.position,b.position};std::array<float,2> r{a.radius,b.radius};
            auto piece=sweep(p,r,sides,w);
            for(auto&v:piece.vertices)v.uv.y+=a.distance;
            append(m,piece);
        } else {
            vec3 d=b.position-a.position;float length=glm::length(d);
            vec3 tangent=glm::normalize(d);vec3 across=glm::cross(tangent,vec3(0,0,1));
            if(glm::length(across)<1e-5f)across=glm::cross(tangent,vec3(0,1,0));
            across=glm::normalize(across);vec3 normal=glm::normalize(glm::cross(across,tangent));
            Mesh piece;piece.vertices={
                {a.position-across*a.radius,normal,{0,a.distance},vec4(1),vec4(across,1)},
                {a.position+across*a.radius,normal,{1,a.distance},vec4(1),vec4(across,1)},
                {b.position+across*b.radius,normal,{1,a.distance+length},vec4(1),vec4(across,1)},
                {b.position-across*b.radius,normal,{0,a.distance+length},vec4(1),vec4(across,1)}};
            piece.indices={0,1,2,0,2,3};w.spend(4);append(m,piece);
        }
    }
    finish(m);return m;
}
float sandField(vec2 p,std::span<const vec2> stones,float wavelength) {
    if(!std::isfinite(wavelength)||wavelength<.01f)fail(ErrorCode::InvalidRecipe,"sand wavelength");
    float distance=p.y;
    for(auto s:stones)distance=std::min(distance,glm::distance(p,s));
    return .5f+.5f*std::sin(distance*6.283185307f/wavelength);
}
} // namespace mgfx::proc2a

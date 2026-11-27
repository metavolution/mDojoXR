// Execute the production packing and reflected-membership blocks against their
// retained pre-optimization bodies. GPU resources and geometry are controlled.
#include "island01/IslandPopulation.h"
#include "mgfx/vk/Instance.h"
#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <new>
#include <random>
#include <stdexcept>
#include <utility>
#include <vector>

static std::atomic<std::size_t> allocations{0};
void* operator new(std::size_t size) {
    allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* p=std::malloc(size ? size : 1)) return p;
    throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace epi::island01 {
using mgfx::math::vec3;
#include "scene_helpers.inc"
namespace legacy {
// Distinct names prevent ADL from mixing current and reference predicates.
#define isBankStyleGrass legacyIsBankStyleGrass
#define isGrass legacyIsGrass
#define hasDetailVariants legacyHasDetailVariants
#include "previous_helpers.inc"
#undef hasDetailVariants
#undef isGrass
#undef isBankStyleGrass
}
enum class IslandInspectionMode { Off, PlantId, PlantLod };
struct Selected { const IslandInstance* p; bool detailed; float radius; };
struct Slot {
    IslandPopulationLayer layer;
    unsigned variant;
    bool detailed, bark, emergentAccent=false;
    std::uint32_t first=99, count=99;
};
struct Metrics {
    std::uint64_t triangles=0;
    std::array<std::uint64_t,kIslandPopulationLayerCount> residentDrawRecordsByLayer{},trianglesByLayer{};
};
struct Geometry {
    struct Mesh { std::uint64_t count; std::uint64_t triangleCount() const { return count; } } mesh;
    const Mesh* get(IslandPopulationLayer layer,unsigned variant,bool detailed,bool bark) {
        mesh.count=100*static_cast<unsigned>(layer)+10*variant+2*detailed+bark+1;
        return &mesh;
    }
    const Mesh* emergentAccent(unsigned variant) { mesh.count=1000+variant; return &mesh; }
};
struct Result { std::vector<mgfx::vk::InstanceData> instances; std::array<std::vector<Slot>,5> slots; Metrics metrics; };

std::vector<Slot> makeSlots(bool previous, bool accents=false) {
    // Corresponds to IslandSceneStage constructor's documented slot order.
    std::vector<Slot> slots;
    for (unsigned l=1;l<=kIslandPopulationLayerCount;++l) for (unsigned v=0;v<3;++v) {
        const auto layer=static_cast<IslandPopulationLayer>(l);
        const bool detailed=previous ? legacy::legacyHasDetailVariants(layer) : hasDetailVariants(layer);
        for (unsigned d=0;d<(detailed ? 2u : 1u);++d)
            slots.push_back({layer,v,d!=0,false});
        if (accents && layer==IslandPopulationLayer::EmergentGrass)
            slots.push_back({layer,v,false,false,true});
        if (layer==IslandPopulationLayer::Tree) slots.push_back({layer,v,false,true});
    }
    return slots;
}
struct Pack {
    std::vector<mgfx::vk::InstanceData> instances_;
    Metrics metrics_;
    Geometry geometry_;
    IslandInspectionMode inspectionMode_;
    explicit Pack(IslandInspectionMode mode):inspectionMode_(mode) {}
    Result current(const std::array<std::vector<Selected>,5>& groups, bool accents=false) {
        Result result; for (auto& s:result.slots) s=makeSlots(false,accents);
#include "current_append.inc"
        for (std::size_t i=0;i<groups.size();++i) append(groups[i],result.slots[i],i==0);
        result.instances=std::move(instances_); result.metrics=metrics_; return result;
    }
    Result previous(const std::array<std::vector<Selected>,5>& groups) {
        Result result; for (auto& s:result.slots) s=makeSlots(true);
        const auto hasDetailVariants=legacy::legacyHasDetailVariants;
        const auto isBankStyleGrass=legacy::legacyIsBankStyleGrass;
        const auto isGrass=legacy::legacyIsGrass;
#include "previous_append.inc"
        for (std::size_t i=0;i<groups.size();++i) append(groups[i],result.slots[i],i==0);
        result.instances=std::move(instances_); result.metrics=metrics_; return result;
    }
};
std::vector<Selected> currentMembership(const IslandPopulation* population_, const std::vector<Selected>& main,
                                       const std::vector<Selected>& reflected) {
#include "current_reflected_only.inc"
    return reflectedOnly;
}
std::vector<Selected> previousMembership(const IslandPopulation* population_, const std::vector<Selected>& main,
                                        const std::vector<Selected>& reflected) {
#include "previous_reflected_only.inc"
    return reflectedOnly;
}
}
using namespace epi::island01;
static std::uint64_t checks=0;
void require(bool value,const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
bool equal(const mgfx::vk::InstanceData& a,const mgfx::vk::InstanceData& b) {
    for(unsigned x=0;x<4;++x) {
        if(a.baseColorTint[x]!=b.baseColorTint[x] || a.pbrOverride[x]!=b.pbrOverride[x] || a.velocity[x]!=b.velocity[x])return false;
        for(unsigned y=0;y<4;++y)if(a.model[x][y]!=b.model[x][y])return false;
    }
    return true;
}
void compare(const Result& a,const Result& b) {
    require(a.instances.size()==b.instances.size(),"instance count mismatch");
    for(std::size_t i=0;i<a.instances.size();++i)
        require(equal(a.instances[i],b.instances[i]),"slot payload mismatch");
    for(unsigned view=0;view<a.slots.size();++view) {
        require(a.slots[view].size()==39 && a.slots[view].size()==b.slots[view].size(),"slot count mismatch");
        for(std::size_t i=0;i<a.slots[view].size();++i) {
            const auto& x=a.slots[view][i]; const auto& y=b.slots[view][i];
            require(x.layer==y.layer && x.variant==y.variant && x.detailed==y.detailed && x.bark==y.bark &&
                    x.first==y.first && x.count==y.count,"slot range mismatch");
        }
    }
    require(a.metrics.triangles==b.metrics.triangles && a.metrics.trianglesByLayer==b.metrics.trianglesByLayer &&
            a.metrics.residentDrawRecordsByLayer==b.metrics.residentDrawRecordsByLayer,"metrics mismatch");
}
void compareMembership(const IslandPopulation& population,const std::vector<Selected>& main,
                       const std::vector<Selected>& reflected) {
    const auto current=currentMembership(&population,main,reflected);
    const auto previous=previousMembership(&population,main,reflected);
    require(current.size()==previous.size(),"reflected membership mismatch");
    for(std::size_t i=0;i<current.size();++i)
        require(current[i].p==previous[i].p && current[i].detailed==previous[i].detailed &&
                current[i].radius==previous[i].radius,"reflected membership mismatch");
}
void trials() {
    IslandPopulation population;
    // Repeated IDs deliberately cannot stand in for object identity: membership
    // is based on each instance's ordinal in immutable population storage.
    for(unsigned layer=1;layer<=7;++layer) for(unsigned variant=0;variant<3;++variant)
        for(unsigned detail=0;detail<2;++detail) for(unsigned duplicate=0;duplicate<3;++duplicate) {
            IslandInstance p; p.layer=static_cast<IslandPopulationLayer>(layer);
            p.id=variant+3u*(detail+duplicate); p.x=float(layer*2+duplicate); p.y=float(variant)-2;
            p.z=float(detail+duplicate); p.scale=.25f+.3f*float(duplicate+layer);
            p.yaw=.2f*float(layer+variant+detail); p.windSpeedLimit=float(layer*4+duplicate);
            population.instances.push_back(p);
        }
    population.instances[2].id=population.instances[0].id;
    std::mt19937 rng(90210);
    // Exhaust every layer/variant/detail combination in each of the five
    // presentation domains, in several input orders, including duplicated IDs.
    std::array<std::vector<Selected>,5> exhaustive;
    for(std::size_t i=0;i<population.instances.size();++i) {
        const Selected item{&population.instances[i],bool((i/3u)%2u),float(i%7)};
        for(auto& group:exhaustive)group.push_back(item);
    }
    std::reverse(exhaustive[1].begin(),exhaustive[1].end());
    std::shuffle(exhaustive[2].begin(),exhaustive[2].end(),rng);
    const auto base=Pack(IslandInspectionMode::Off).current(exhaustive);
    const auto accented=Pack(IslandInspectionMode::Off).current(exhaustive,true);
    require(base.instances.size()==accented.instances.size(),"accent duplicated packed instances");
    for (std::size_t i=0;i<base.instances.size();++i)
        require(equal(base.instances[i],accented.instances[i]),"accent changed packed instances");
    for (const auto& slots:accented.slots) for (unsigned v=0;v<3;++v) {
        const Slot* card=nullptr; const Slot* accent=nullptr;
        for (const auto& slot:slots) if (slot.layer==IslandPopulationLayer::EmergentGrass && slot.variant==v) {
            if (slot.emergentAccent) accent=&slot;
            else if (!slot.detailed) card=&slot;
        }
        require(card && accent && card->count>0 && card->first==accent->first && card->count==accent->count,
                "accent does not share coarse card range");
    }
    for(auto mode:{IslandInspectionMode::Off,IslandInspectionMode::PlantId,IslandInspectionMode::PlantLod})
        compare(Pack(mode).current(exhaustive),Pack(mode).previous(exhaustive));
    const std::vector<Selected> oneMain{{&population.instances[0],false,0}};
    const std::vector<Selected> sameIdOtherOrdinal{{&population.instances[2],true,1}};
    const auto nonAliased=currentMembership(&population,oneMain,sameIdOtherOrdinal);
    require(nonAliased.size()==1 && nonAliased[0].p==&population.instances[2],"duplicate IDs aliased population ordinals");
    compareMembership(population,oneMain,sameIdOtherOrdinal);
    for(unsigned trial=0;trial<128;++trial) {
        std::array<std::vector<Selected>,5> groups;
        std::vector<Selected> main,reflected;
        for(std::size_t i=0;i<population.instances.size();++i) {
            const Selected item{&population.instances[i],bool((i/3u+trial)%2u),float(i%7)};
            const auto draw=rng();
            for(unsigned v=0;v<groups.size();++v) if ((draw>>(v*3u))&1u) groups[v].push_back(item);
            if(draw&256u)main.push_back(item);
            if((draw&512u) && trial%4!=0)reflected.push_back(item);
        }
        // Empty lists and reused slots must reset first/count rather than retain
        // ranges from a prior partition. Input order remains intentionally varied.
        if(trial%7==0)groups[1].clear();
        if(trial%11==0)groups[2].clear();
        compareMembership(population,main,reflected);
        if(reflected.empty()) {
            auto before=allocations.load(std::memory_order_relaxed);
            auto only=currentMembership(&population,main,reflected);
            auto after=allocations.load(std::memory_order_relaxed);
            require(only.empty() && before==after,"empty reflection allocated membership");
        }
        for(auto mode:{IslandInspectionMode::Off,IslandInspectionMode::PlantId,IslandInspectionMode::PlantLod})
            compare(Pack(mode).current(groups),Pack(mode).previous(groups));
    }
}
int main() {
    try { trials(); std::cout << checks << " checks passed\n"; return 0; }
    catch(const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}

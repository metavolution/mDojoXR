#include "ResourceMemoryBudget.h"
#include "island01/IslandGraphNamePool.h"
#include "water/WaterOwnedVector.h"
#include <atomic>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

namespace {
void require(bool value,const char* text) { if(!value) throw std::runtime_error(text); }
}
int main() try {
    auto budget=std::make_shared<epi::ResourceMemoryBudget>(100,200);
    auto token=budget->reserve(70,150,"first");
    require(bool(token),"initial admission");
    require(!budget->reserve(31,0,"refused") && !budget->reserve(0,51,"refused"),"independent pool limits");
    require(!budget->reserve(UINT64_MAX,UINT64_MAX,"overflow"),"overflow-safe admission");
    auto before=budget->snapshot();
    require(!token->shrink(71,0) && !token->shrink(0,151),"shrink cannot grow either pool");
    require(budget->snapshot().total.deviceBytes==before.total.deviceBytes,"refused shrink must be atomic");
    require(token->shrink(30,50),"shrink");
    auto next=budget->reserve(70,150,"second");
    require(bool(next),"reuse released capacity");
    auto alias=token; token.reset();
    require(budget->snapshot().total.hostBytes==100,"alias must retain charge");
    alias.reset(); next.reset();
    auto snapshot=budget->snapshot();
    require(snapshot.total.hostBytes==0 && snapshot.total.deviceBytes==0 && snapshot.total.liveReservations==0,
            "last alias must release both pools");
    require(snapshot.total.peakHostBytes==100 && snapshot.categories.at("first").peakDeviceBytes==150,"stable peaks");
    auto held=budget->reserve(1,1,"outlive"); budget.reset(); held.reset();

    budget=std::make_shared<epi::ResourceMemoryBudget>(4096,4096);
    std::atomic<bool> valid{true};
    std::vector<std::thread> threads;
    for(unsigned n=0;n<8;++n) threads.emplace_back([&] {
        for(unsigned i=0;i<1000;++i) {
            auto charge=budget->reserve(100,200,"concurrent");
            auto s=budget->snapshot();
            if(s.total.hostBytes>4096 || s.total.deviceBytes>4096 ||
               s.total.hostBytes!=s.categories.at("concurrent").hostBytes) valid=false;
        }
    });
    for(auto& thread:threads)thread.join();
    require(valid && budget->snapshot().total.liveReservations==0,"coherent concurrent accounting");
    auto vector=epi_sculpt::water::WaterOwnedVectorFactory::make<int>(10,budget);
    std::weak_ptr<std::vector<int>> weak=vector;
    require(budget->snapshot().total.hostBytes>=10*sizeof(int),"vector capacity charge");
    vector.reset();
    require(weak.expired() && budget->snapshot().total.hostBytes==0,"weak cache cannot retain storage charge");
    epi::island01::IslandGraphNamePool names;
    std::vector<std::shared_ptr<int>> owners;
    for(std::size_t i=0;i<names.kCapacity;++i) {
        owners.push_back(std::make_shared<int>(int(i)));
        require(names.acquire(owners.back())==i,"simultaneous samples must have distinct graph names");
    }
    auto extra=std::make_shared<int>(99);
    require(!names.acquire(extra),"live graph name exhaustion must refuse");
    require(names.acquire(owners[3])==3,"retained sample graph identity must be stable");
    owners[3].reset();
    require(names.acquire(extra)==3,"expired sample must release its graph slot");
    owners.clear();extra.reset();
    for(unsigned i=0;i<10000;++i) {
        auto sample=std::make_shared<int>(int(i));
        require(names.acquire(sample)==0,"publication count must not grow persistent graph names");
    }
    std::cout<<"Island aggregate budget ownership contracts passed\n";
} catch(const std::exception& error) { std::cerr<<error.what()<<'\n';return 1; }

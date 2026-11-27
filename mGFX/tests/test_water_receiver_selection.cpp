// Fixture executes the real Drawable transaction and extracted host cleanup.
#include <array>
#include "mgfx/DrawSelection.h"
#include <functional>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

void require(bool condition,const char* reason) {if(!condition)throw std::runtime_error(reason);}
struct Loop {bool frameActive() const{return true;}};
struct Engine {Loop loop;Loop& frameLoop(){return loop;}};
struct Queue {std::vector<int> m_items{7};void rollbackItems(std::size_t n){m_items.resize(n);}};
struct FixtureDrawable {
    Engine* m_engine;Queue* m_dq;
    mgfx::DrawSelectionScope* m_drawSelectionScope=nullptr;
    bool tryOwnedAlternatives(const std::function<bool()>& fallback,
                              const std::function<bool()>& candidate,bool& candidateSelected);
};
using mgfx::DrawSelectionScope;
struct Fixture {
    Engine engine;Queue queue;FixtureDrawable draw{&engine,&queue};
    int lake=42,publication=7;
    int* frameLakeSurface=nullptr;
    std::array<bool,4> waterDrawn{},frameInspectionDataAvailable{},switchDrawAttempted{};
    std::array<int*,4> frameWater{};
    std::array<std::optional<int>,4> frameWaterPresentation,frameInspectionAge;
    std::vector<int> frameWetnessPresented,frameWetnessObservations;
    bool familyDrawn=false;
    std::string message;
    void stageLake() {
        frameLakeSurface=&lake;waterDrawn[1]=true;frameWater[1]=&publication;
        frameWaterPresentation[1]=11;frameInspectionAge[1]=12;frameInspectionDataAvailable[1]=true;
        frameWetnessPresented={1};frameWetnessObservations={2};queue.m_items.push_back(99);
    }
    bool family(bool fallback,bool candidate);
    bool single(bool fallback,bool candidate,unsigned i);
    bool lakeCleared() const {
        return !frameLakeSurface && !waterDrawn[1] && !frameWater[1] &&
            !frameWaterPresentation[1] && !frameInspectionAge[1] && !frameInspectionDataAvailable[1];
    }
};

#include "receiver_selection_branches.inc"

int main() try {
    {
        Fixture f;
        require(!f.family(false,true),"rejected family fallback unexpectedly admitted");
        require(f.lakeCleared() && f.frameWetnessPresented.empty() && f.frameWetnessObservations.empty(),
                "rejected family fallback retained receiver facts");
        require(f.queue.m_items==std::vector<int>{7},"family draw queue did not roll back");
    }
    {
        Fixture f;
        require(f.family(true,false) && f.frameLakeSurface==&f.lake && f.waterDrawn[1] &&
                f.queue.m_items==std::vector<int>({7,99}),"accepted family fallback lost selected lake");
    }
    {
        Fixture f;
        require(!f.single(false,true,1),"rejected single fallback unexpectedly admitted");
        require(f.lakeCleared() && !f.switchDrawAttempted[1],"rejected single fallback retained receiver facts");
        require(f.queue.m_items==std::vector<int>{7},"single draw queue did not roll back");
    }
    {
        Fixture f;
        require(f.single(true,false,1) && f.frameLakeSurface==&f.lake && f.waterDrawn[1] &&
                f.queue.m_items==std::vector<int>({7,99}),"accepted single fallback lost selected lake");
    }
    std::cout<<"receiver selection rollback contracts passed\n";
    return 0;
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}

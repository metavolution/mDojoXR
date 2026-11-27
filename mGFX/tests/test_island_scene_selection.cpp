// Production scene ticket, recording scopes, callback and fallback branches;
// only native preparation/submission and draw effects are controlled.
#include "mgfx/DrawSelection.h"
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

constexpr int VK_ERROR_DEVICE_LOST=-4, VK_ERROR_SURFACE_LOST_KHR=-1000000000;
namespace mgfx::vk {
class VulkanError : public std::runtime_error {
public:
    explicit VulkanError(int value) : std::runtime_error("controlled Vulkan error"), value_(value) {}
    int result() const noexcept { return value_; }
private:
    int value_;
};
}
struct Loop {
    std::vector<std::function<void(bool)>> callbacks;
    bool frameActive() const { return true; }
    bool enqueueSubmitCommit(std::function<void(bool)> callback) {
        callbacks.push_back(std::move(callback)); return true;
    }
    void settle(bool submitted) {
        auto pending=std::move(callbacks); callbacks.clear();
        for (auto& callback:pending) callback(submitted);
    }
};
struct Engine { Loop loop; Loop& frameLoop() { return loop; } };
struct Draw {
    Engine* m_engine=nullptr;
    Draw* m_dq=this;
    mgfx::DrawSelectionScope* m_drawSelectionScope=nullptr;
    std::vector<std::string> m_items;
    const auto& items() const { return m_items; }
    void rollbackItems(std::size_t n) { m_items.resize(n); }
    void eraseItems(std::size_t first,std::size_t last) { m_items.erase(m_items.begin()+first,m_items.begin()+last); }
    bool tryAtomicOwnedDraws(const std::function<bool()>& record);
    bool tryOwnedAlternatives(const std::function<bool()>& fallback,
                              const std::function<bool()>& candidate,bool& selected);
    mgfx::DrawSelection drawSelection();
};
using mgfx::DrawSelection;
using mgfx::DrawSelectionScope;
#include "scene_drawable.inc"

unsigned checks=0;
void require(bool condition,const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}

struct Scene {
#include "scene_ticket.inc"
    struct Selection { int generation=0; };
    struct Prepared { int generation=0; };
    Engine& engine_;
    Draw& drawable;
    std::shared_ptr<Selection> acceptedSelection_,pendingSelection_;
    std::shared_ptr<SelectionSubmission> pendingSelectionSubmission_,lastTicket;
    bool dirty_=false,usingSelectionFallback_=false;
    bool candidateSucceeds=true,fallbackSucceeds=true,throwCandidate=false;
    std::string selectionDiagnostic_;
    explicit Scene(Engine& engine,Draw& draw):engine_(engine),drawable(draw) {}

    bool consume() {
#include "scene_pending.inc"
        return true;
    }
    bool begin(bool oldReady=true) {
        auto candidate=std::make_shared<Selection>(Selection{2});
        std::shared_ptr<SelectionSubmission> candidateSubmission;
        bool ready=true;
        std::string candidateFailure;
#include "scene_registration.inc"
        require(ready,"submit callback was not registered");
        lastTicket=candidateSubmission;
#include "scene_install.inc"
        Prepared prepared{2},oldPrepared{1};
        std::string recordFailure;
        const auto record=[&](const Prepared& chosen) {
            drawable.m_items.push_back("scene:"+std::to_string(chosen.generation));
            if (chosen.generation==2 && throwCandidate) throw std::runtime_error("candidate");
            const bool ok=chosen.generation==2 ? candidateSucceeds : fallbackSucceeds;
            if (!ok) recordFailure="controlled draw rejection";
            return ok;
        };
#include "scene_append.inc"
#include "scene_fallback.inc"
#include "scene_eligibility.inc"
        return true;
    }
};

void cases() {
    {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw);
        require(scene.begin(),"ordinary candidate record failed");
        require(!scene.consume(),"unresolved ticket allowed reuse");
        engine.loop.settle(true);
        require(scene.lastTicket->resolved && scene.lastTicket->accepted,"successful submission rejected candidate");
        require(scene.consume() && scene.acceptedSelection_ && scene.acceptedSelection_->generation==2,
                "successful ticket did not promote candidate");
    }
    {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw);
        scene.acceptedSelection_=std::make_shared<Scene::Selection>(Scene::Selection{1});
        require(scene.begin(),"candidate record failed"); engine.loop.settle(false);
        require(scene.lastTicket->resolved && !scene.lastTicket->accepted,"failed submission promoted candidate");
        require(scene.consume() && scene.dirty_ && scene.acceptedSelection_->generation==1,
                "failed submission lost previous selection");
    }
    {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw);
        scene.acceptedSelection_=std::make_shared<Scene::Selection>(Scene::Selection{1});
        draw.m_items.push_back("unrelated");
        require(!draw.tryAtomicOwnedDraws([&] { require(scene.begin(),"nested scene failed"); return false; }),
                "outer rollback unexpectedly accepted");
        require(draw.m_items.size()==1 && draw.m_items[0]=="unrelated","rollback lost unrelated draw");
        unsigned cleanup=0; engine.loop.enqueueSubmitCommit([&](bool){++cleanup;});
        engine.loop.settle(true);
        require(!scene.lastTicket->accepted,"outer rollback promoted discarded selection");
        require(cleanup==1,"discarded scene skipped native cleanup");
        require(scene.consume() && scene.dirty_ && scene.acceptedSelection_->generation==1,
                "outer rollback lost previous selection");
    }
    {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw); bool selected=false;
        require(draw.tryOwnedAlternatives([&] { return scene.begin(); },[&] {
            draw.m_items.push_back("new candidate"); return true; },selected) && selected,
            "replacement recording failed");
        engine.loop.settle(true);
        require(!scene.lastTicket->accepted,"replaced scene selection promoted");
        require(scene.consume() && !scene.acceptedSelection_ && scene.dirty_,"replaced scene became accepted");
    }
    {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw); bool selected=true;
        require(draw.tryOwnedAlternatives([&] { return scene.begin(); },[&] {
            draw.m_items.push_back("failed candidate"); return false; },selected) && !selected,
            "fallback alternative failed");
        engine.loop.settle(true);
        require(scene.lastTicket->accepted,"retained fallback scene not selected");
        require(scene.consume() && scene.acceptedSelection_,"retained fallback failed promotion");
    }
    for (bool exception : {false,true}) {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw);
        scene.acceptedSelection_=std::make_shared<Scene::Selection>(Scene::Selection{1});
        scene.candidateSucceeds=false; scene.throwCandidate=exception;
        require(scene.begin(),"failed append failed to record existing fallback");
        require(scene.usingSelectionFallback_ && draw.m_items.size()==1 && draw.m_items[0]=="scene:1",
                "failed append left candidate or omitted fallback");
        engine.loop.settle(true);
        require(scene.lastTicket->resolved && !scene.lastTicket->accepted,"failed append promoted candidate");
        require(scene.acceptedSelection_->generation==1 && !scene.pendingSelection_,"failed append lost previous selection");
    }
    {
        Engine engine; Draw draw; draw.m_engine=&engine; Scene scene(engine,draw);
        scene.candidateSucceeds=false;
        require(!scene.begin(false),"failed append without fallback succeeded");
        require(draw.m_items.empty(),"failed candidate left partial draws"); engine.loop.settle(true);
        require(scene.lastTicket->resolved && !scene.lastTicket->accepted,"failed append promoted candidate");
    }
}

int main() {
    try { cases(); std::cout << checks << " checks passed\n"; return 0; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

// CPU sinks around the extracted production factory and description predicate.
// No native panel, Vulkan work, queue submission, or GPU completion is exercised.
#include "mgfx/DigitalPanelTypes.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace mgfx {
#include "panel_validation.inc"
namespace scene { struct TexturePayload {}; }
constexpr int VK_IMAGE_ASPECT_COLOR_BIT = 1;
constexpr int VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT = 2;
constexpr int VK_ACCESS_2_SHADER_SAMPLED_READ_BIT = 4;
struct Image { unsigned mipLevels() const { return 7; } };
struct Range { int aspect; unsigned baseMip, levels, baseLayer, layers; };
struct GraphicsImageImport { std::shared_ptr<Image> owner; Range range; int stages, access; };
namespace vk {
struct FrameLoop {
    enum class SubmissionCompletionPoll { Complete, Pending, DeviceLost, InvalidSerial, Unavailable };
    bool active = false;
    SubmissionCompletionPoll status = SubmissionCompletionPoll::Complete;
    std::uint64_t last = 47, polled = 0;
    unsigned polls = 0;
    bool frameActive() const { return active; }
    std::uint64_t lastSubmittedSerial() const { return last; }
    unsigned framesInFlight() const { return 2; }
    SubmissionCompletionPoll pollSubmissionCompletion(std::uint64_t serial) {
        ++polls; polled = serial; return status;
    }
};
}
struct Trace {
    std::vector<std::string> events;
    unsigned constructs = 0, destructs = 0, waits = 0, imports = 0;
    bool failWait = false, failConstruct = false, acceptImport = true;
    std::weak_ptr<Image> candidateAtlas;
};
struct Context {
    struct Families { unsigned transfer = 0, graphics = 0; } families;
    struct Device { Families* families; const Families& queueFamilies() const { return *families; } };
    Trace* trace;
    Device device() { return Device{&families}; }
};
struct DigitalPanel {
    DigitalPanelDescription desc;
    std::shared_ptr<Image> m_atlas;
    Trace* trace;
    DigitalPanel(Context& ctx, int*, int, unsigned, const DigitalPanelDescription& description,
                 const scene::TexturePayload&) : desc(description), trace(ctx.trace) {
        ++trace->constructs; trace->events.emplace_back("construct");
        if (trace->failConstruct) throw std::runtime_error("injected construction failure");
        m_atlas = std::make_shared<Image>();
        trace->candidateAtlas = m_atlas;
    }
    ~DigitalPanel() { ++trace->destructs; trace->events.emplace_back("destroy"); }
    const DigitalPanelDescription& description() const { return desc; }
};
struct Engine {
    struct Config { bool digitalPanels = true; } m_cfg;
    int m_digitalPanelSetLayout = 1;
    vk::FrameLoop loop;
    vk::FrameLoop* m_loop = &loop;
    Trace trace;
    Context context{{}, &trace};
    Context* m_ctx = &context;
    std::unique_ptr<int> m_drawQueue = std::make_unique<int>(0);
    std::array<std::shared_ptr<DigitalPanel>, 8> m_digitalPanels{};
    std::vector<std::shared_ptr<Image>> ledger;
    DigitalPanel* expectedSlotAtImport = nullptr;
    bool importBeforePublish = true, importFieldsValid = true;
    void waitIdle() {
        ++trace.waits; trace.events.emplace_back("wait");
        if (trace.failWait) throw std::runtime_error("injected wait failure");
    }
    bool enqueueGraphicsImports(const std::array<GraphicsImageImport, 1>& imports, std::initializer_list<int>) {
        ++trace.imports; trace.events.emplace_back("import");
        importBeforePublish = m_digitalPanels[0].get() == expectedSlotAtImport;
        const auto& entry = imports[0];
        auto atlas = trace.candidateAtlas.lock();
        importFieldsValid = atlas && entry.owner == atlas && entry.range.aspect == VK_IMAGE_ASPECT_COLOR_BIT &&
            entry.range.baseMip == 0 && entry.range.levels == atlas->mipLevels() &&
            entry.range.baseLayer == 0 && entry.range.layers == 1 &&
            entry.stages == VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT &&
            entry.access == VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        if (!trace.acceptImport) return false;
        ledger.push_back(entry.owner);
        return true;
    }
    std::shared_ptr<DigitalPanel> createDigitalPanel(const DigitalPanelDescription&, const scene::TexturePayload&);
};
#include "panel_factory.inc"

void require(bool condition, const char* message) {
    if (!condition) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
DigitalPanelDescription description(std::uint64_t id) { DigitalPanelDescription d; d.contentId = id; return d; }
enum class Error { None, Invalid, Length, Logic, Runtime, Other };
Error attempt(Engine& e, const DigitalPanelDescription& d) {
    try { (void)e.createDigitalPanel(d, {}); }
    catch (const std::invalid_argument&) { return Error::Invalid; }
    catch (const std::length_error&) { return Error::Length; }
    catch (const std::logic_error&) { return Error::Logic; }
    catch (const std::runtime_error&) { return Error::Runtime; }
    catch (...) { return Error::Other; }
    return Error::None;
}
void fill(Engine& e) {
    for (unsigned i = 0; i < e.m_digitalPanels.size(); ++i)
        e.m_digitalPanels[i] = std::make_shared<DigitalPanel>(e.context, nullptr, 1, 2, description(100 + i), scene::TexturePayload{});
    e.trace.events.clear(); e.trace.constructs = e.trace.destructs = 0;
    e.trace.candidateAtlas.reset();
}
void pollCheck(const Engine& e) { require(e.loop.polls == 1 && e.loop.polled == e.loop.last, "poll exact last submitted serial"); }
void unsafe(bool full) {
    using Poll = vk::FrameLoop::SubmissionCompletionPoll;
    for (auto status : {Poll::DeviceLost, Poll::InvalidSerial, Poll::Unavailable}) {
        for (bool distinct : {false, true}) {
            Engine e; e.context.families.transfer = distinct; e.loop.status = status;
            if (full) fill(e);
            std::array<std::weak_ptr<DigitalPanel>, 8> owners;
            for (unsigned i = 0; i < owners.size(); ++i) owners[i] = e.m_digitalPanels[i];
            auto sentinel = std::make_shared<Image>(); e.ledger.push_back(sentinel);
            const auto result = attempt(e, description(1));
            require(result == Error::Runtime && e.trace.waits == 0 && e.trace.constructs == 0 && e.trace.imports == 0,
                    full ? "unsafe full refuses before wait" : "unsafe empty refuses before construction");
            pollCheck(e);
            for (unsigned i = 0; i < owners.size(); ++i)
                require((full && !owners[i].expired() && owners[i].lock() == e.m_digitalPanels[i]) ||
                        (!full && !e.m_digitalPanels[i]), "unsafe refusal preserves slots");
            require(e.ledger.size() == 1 && e.ledger[0] == sentinel, "unsafe refusal preserves import ledger");
        }
    }
}
void healthy(vk::FrameLoop::SubmissionCompletionPoll status) {
    for (bool distinct : {false, true}) {
        Engine e; e.context.families.transfer = distinct; e.loop.status = status;
        const auto result = attempt(e, description(1));
        require(result == Error::None && e.m_digitalPanels[0] && e.trace.constructs == 1 && e.trace.waits == 0,
                status == vk::FrameLoop::SubmissionCompletionPoll::Pending ? "pending admitted and published" : "complete admitted and published");
        pollCheck(e);
        require(e.trace.imports == unsigned(distinct) && e.ledger.size() == unsigned(distinct) &&
                e.importBeforePublish && e.importFieldsValid &&
                e.trace.events == (distinct ? std::vector<std::string>{"construct", "import"} : std::vector<std::string>{"construct"}),
                "healthy import precedes publication with expected fields");
        if (distinct) require(e.ledger[0] == e.m_digitalPanels[0]->m_atlas, "import ledger owns candidate atlas");
    }
}
void recycling() {
    using Poll = vk::FrameLoop::SubmissionCompletionPoll;
    for (auto status : {Poll::Complete, Poll::Pending}) for (bool distinct : {false, true}) {
        Engine e; e.context.families.transfer = distinct; e.loop.status = status; fill(e);
        std::weak_ptr<DigitalPanel> old = e.m_digitalPanels[0];
        e.expectedSlotAtImport = e.m_digitalPanels[0].get();
        require(attempt(e, description(1)) == Error::None && old.expired() && e.trace.waits == 1 && e.trace.constructs == 1 &&
                e.trace.imports == unsigned(distinct) && e.importBeforePublish && e.importFieldsValid &&
                e.trace.events.size() >= 2 && e.trace.events[0] == "wait" && e.trace.events[1] == "construct",
                "recycling waits before construction and replacement");
        pollCheck(e);
    }
    for (bool distinct : {false, true}) for (bool failWait : {false, true}) {
        Engine e; e.context.families.transfer = distinct; fill(e); auto* old = e.m_digitalPanels[0].get();
        std::weak_ptr<DigitalPanel> owner = e.m_digitalPanels[0];
        e.trace.failWait = failWait; e.trace.failConstruct = !failWait;
        require(attempt(e, description(1)) == Error::Runtime && e.m_digitalPanels[0].get() == old && !owner.expired() &&
                e.trace.waits == 1 && e.trace.constructs == unsigned(!failWait) && e.trace.imports == 0,
                "wait or constructor exception preserves prior slot");
        pollCheck(e);
    }
    for (bool distinct : {false, true}) {
        Engine e; e.context.families.transfer = distinct; fill(e); auto held = e.m_digitalPanels;
        require(attempt(e, description(1)) == Error::Length && e.trace.waits == 0 && e.trace.constructs == 0 && e.trace.imports == 0,
                "externally held slots refuse capacity without native work");
        pollCheck(e);
        for (unsigned i = 0; i < held.size(); ++i) require(held[i] == e.m_digitalPanels[i], "capacity preserves slots");
    }
}
void precedence() {
    for (int mode = 0; mode < 5; ++mode) {
        Engine e; e.loop.status = vk::FrameLoop::SubmissionCompletionPoll::DeviceLost;
        auto d = description(1);
        std::shared_ptr<DigitalPanel> held;
        if (mode == 0) { e.m_cfg.digitalPanels = false; e.m_digitalPanelSetLayout = 0; e.loop.active = true; d.contentId = 0; }
        if (mode == 1) { e.m_digitalPanelSetLayout = 0; e.loop.active = true; d.contentId = 0; }
        if (mode == 2) { e.loop.active = true; d.contentId = 0; }
        if (mode == 3) d.contentId = 0;
        if (mode == 4) { fill(e); held = e.m_digitalPanels[0]; d.contentId = held->description().contentId; }
        require(attempt(e, d) == (mode < 3 ? Error::Logic : Error::Invalid) && e.loop.polls == 0 &&
                e.trace.waits == 0 && e.trace.constructs == 0 && e.trace.imports == 0,
                "preflight precedence refuses before poll");
    }
}
void late() {
    Engine e; e.context.families.transfer = 1; fill(e);
    auto* old = e.m_digitalPanels[0].get(); std::weak_ptr<DigitalPanel> owner = e.m_digitalPanels[0];
    e.expectedSlotAtImport = old; auto sentinel = std::make_shared<Image>(); e.ledger.push_back(sentinel);
    e.trace.acceptImport = false;
    const auto result = attempt(e, description(1));
    require(result == Error::Length && e.m_digitalPanels[0].get() == old && !owner.expired() &&
            e.trace.destructs == 1 && e.trace.candidateAtlas.expired() && e.ledger.size() == 1 && e.ledger[0] == sentinel,
            "late refusal preserves old slot and destroys candidate");
    require(e.trace.waits == 1 && e.trace.constructs == 1 && e.trace.imports == 1 && e.importBeforePublish && e.importFieldsValid &&
            e.trace.events == std::vector<std::string>{"wait", "construct", "import", "destroy"},
            "late refusal follows one unpublished import attempt");
    pollCheck(e);
}
} // namespace mgfx
int main(int argc, char** argv) {
    using namespace mgfx;
    const std::string selected = argc == 2 ? argv[1] : "all";
    if (selected == "all" || selected == "unsafe-empty") unsafe(false);
    if (selected == "all" || selected == "unsafe-full") unsafe(true);
    if (selected == "all") healthy(vk::FrameLoop::SubmissionCompletionPoll::Complete);
    if (selected == "all" || selected == "pending") healthy(vk::FrameLoop::SubmissionCompletionPoll::Pending);
    if (selected == "all") { recycling(); precedence(); }
    if (selected == "all" || selected == "late") late();
    std::cout << "panel admission: 12 unsafe, 4 empty healthy, 4 recycled, 4 exceptions, 2 capacity, 5 preflight, 1 late refusal cases passed\n";
}

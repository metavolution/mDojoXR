// The Python driver substitutes the exact completion loop and StreamState enum
// extracted from the production sample into the markers below.
#include "ReplayPublication.h"
#include "ReplayBounds.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

void check(bool ok, const char* message);
namespace scene = mgfx::scene;
using Cost = scene::SceneReplayCost;

struct Tracker { int created = 0; int destroyed = 0; int adopted = 0; };
struct Token {
    Tracker* tracker;
    int id;
    Token(Tracker& owner, int value) : tracker(&owner), id(value) { ++tracker->created; }
    ~Token() { ++tracker->destroyed; }
};
namespace mgfx::scene {
inline bool throwOnEstimate = false;
inline void (*beforeInstall)(void*) = nullptr;
inline void* installContext = nullptr;
struct SceneHandle {
    std::shared_ptr<Token> token;
    SceneReplayCost cost{};
    SceneHandle() = default;
    SceneHandle(std::shared_ptr<Token> owner, SceneReplayCost value)
        : token(std::move(owner)), cost(value) {}
    SceneHandle(const SceneHandle&) = delete;
    SceneHandle& operator=(const SceneHandle&) = delete;
    SceneHandle(SceneHandle&&) noexcept = default;
    SceneHandle& operator=(SceneHandle&& other) noexcept {
        if (beforeInstall) beforeInstall(installContext);
        token = std::move(other.token);
        cost = other.cost;
        return *this;
    }
};
inline SceneReplayCost estimateSceneReplayCost(const SceneHandle& h) {
    if (throwOnEstimate) throw std::runtime_error("estimate failed");
    return h.cost;
}
}
struct Scene { Cost cost{}; int id = 0; };
struct Sources { bool dismissed = false; void dismiss() { dismissed = true; } };
struct PreparedChunk {
    std::optional<int> fit{77};
    std::optional<streaming_showcase::ReplayBounds> replayBounds{
        streaming_showcase::ReplayBounds{{1, 2, 3}, {4, 5, 6}}};
    Sources sources;
    struct { Scene scene; } outcome;
};
@ENUM@;
struct StreamedChunk {
    StreamState state = StreamState::Waiting;
    std::string label;
    std::string failureReason;
    scene::SceneHandle handle;
    Cost replayCost{};
    int fit = 0;
    std::optional<streaming_showcase::ReplayBounds> replayBounds;
    std::unique_ptr<PreparedChunk> ready;
};
struct Engine {
    Tracker& tracker;
    bool throwOnAdopt = false;
    scene::SceneHandle adopt(const Scene& source) {
        ++tracker.adopted;
        if (throwOnAdopt) throw std::runtime_error("adopt failed");
        return {std::make_shared<Token>(tracker, source.id), source.cost};
    }
};
std::unique_ptr<PreparedChunk> takeReadyPreparation(StreamedChunk& c) {
    if (c.state != StreamState::Pending) return nullptr;
    return std::move(c.ready);
}

struct Fixture {
    Tracker tracker;
    Engine engine{tracker};
    std::vector<StreamedChunk> chunks;
    Cost admittedReplayCost{};
    Cost replayLimits{10, 100};
    std::vector<Cost> activeReplayCosts;
    std::vector<std::size_t> activeReplayIndices;
    std::size_t replayWindowCapacity = 0;
    std::size_t nearestReplayCapacity = 0;
    bool replayBoundsEnabled = false;
    std::vector<StreamState> statesBeforeInstall;
    Cost costBeforeInstall{};
    std::size_t observedInstalls = 0;

    static void observeInstall(void* context) {
        auto& f = *static_cast<Fixture*>(context);
        bool unchanged = f.chunks.size() == f.statesBeforeInstall.size() &&
                         f.admittedReplayCost.queueItems == f.costBeforeInstall.queueItems &&
                         f.admittedReplayCost.dynamicInstanceBytes == f.costBeforeInstall.dynamicInstanceBytes;
        for (std::size_t i = 0; i < f.chunks.size(); ++i)
            unchanged = unchanged && f.chunks[i].state == f.statesBeforeInstall[i];
        check(unchanged, "candidate installation precedes state and cost publication");
        ++f.observedInstalls;
    }
    void complete() {
        statesBeforeInstall.clear();
        for (const auto& c : chunks) statesBeforeInstall.push_back(c.state);
        costBeforeInstall = admittedReplayCost;
        scene::installContext = this;
        scene::beforeInstall = &Fixture::observeInstall;
        struct ResetObserver {
            ~ResetObserver() { scene::beforeInstall = nullptr; scene::installContext = nullptr; }
        } resetObserver;
        auto& chunks = this->chunks;
        auto& engine = this->engine;
        auto& admittedReplayCost = this->admittedReplayCost;
        auto& replayLimits = this->replayLimits;
        auto& activeReplayCosts = this->activeReplayCosts;
        auto& activeReplayIndices = this->activeReplayIndices;
        auto replayWindowCapacity = this->replayWindowCapacity;
        auto nearestReplayCapacity = this->nearestReplayCapacity;
        auto replayBoundsEnabled = this->replayBoundsEnabled;
@LOOP@
    }
    void resident(int id, Cost cost) {
        StreamedChunk c;
        c.state = StreamState::Loaded;
        c.label = "resident";
        c.handle = {std::make_shared<Token>(tracker, id), cost};
        c.replayCost = cost;
        c.fit = id;
        c.replayBounds = streaming_showcase::ReplayBounds{{double(id), 0, 0}, {double(id), 1, 1}};
        chunks.push_back(std::move(c));
    }
    void pending(int id, Cost cost, bool bounds = true) {
        StreamedChunk c;
        c.state = StreamState::Pending;
        c.label = "candidate";
        c.ready = std::make_unique<PreparedChunk>();
        c.ready->outcome.scene = {cost, id};
        if (!bounds) c.ready->replayBounds.reset();
        chunks.push_back(std::move(c));
    }
};

void check(bool ok, const char* message) {
    if (!ok) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool same(Cost cost, std::size_t items, std::size_t bytes) {
    return cost.queueItems == items && cost.dynamicInstanceBytes == bytes;
}
void appendSuccess() {
    Fixture f;
    f.resident(1, {2, 20});
    const auto* oldOwner = f.chunks[0].handle.token.get();
    f.admittedReplayCost = {2, 20};
    f.pending(2, {3, 30});
    f.complete();
    check(f.chunks[1].state == StreamState::Loaded && f.chunks[1].handle.token &&
          f.chunks[1].handle.token->id == 2 && same(f.chunks[1].replayCost, 3, 30) &&
          f.observedInstalls == 1 && f.chunks[1].fit == 77 && f.chunks[1].replayBounds &&
          f.chunks[1].replayBounds->minimum[0] == 1 && f.chunks[1].replayBounds->maximum[2] == 6,
          "accepted candidate installed before loaded");
    check(f.chunks[0].state == StreamState::Loaded && f.chunks[0].handle.token.get() == oldOwner &&
          same(f.admittedReplayCost, 5, 50) && f.tracker.destroyed == 0,
          "append retains resident and commits aggregate");
}
void rejectCandidate(std::size_t window, std::size_t nearest, Cost candidate = {11, 1}) {
    Fixture f;
    f.replayWindowCapacity = window;
    f.nearestReplayCapacity = nearest;
    f.resident(10, {2, 20});
    f.resident(11, {3, 30});
    f.admittedReplayCost = {5, 50};
    auto* first = f.chunks[0].handle.token.get();
    auto* second = f.chunks[1].handle.token.get();
    f.pending(12, candidate);
    f.complete();
    check(f.tracker.created == 3 && f.tracker.destroyed == 1 && !f.chunks[2].handle.token,
          "refused candidate must be destroyed");
    check(f.chunks[2].state == StreamState::Failed && !f.chunks[2].failureReason.empty() &&
          f.chunks[0].state == StreamState::Loaded && f.chunks[1].state == StreamState::Loaded &&
          f.chunks[0].handle.token.get() == first && f.chunks[1].handle.token.get() == second &&
          same(f.chunks[0].replayCost, 2, 20) && same(f.chunks[1].replayCost, 3, 30) &&
          f.chunks[0].fit == 10 && f.chunks[1].fit == 11 &&
          f.chunks[0].replayBounds && f.chunks[0].replayBounds->minimum[0] == 10 &&
          f.chunks[1].replayBounds && f.chunks[1].replayBounds->minimum[0] == 11 &&
          same(f.admittedReplayCost, 5, 50), "refusal retains resident state and cost");
}
void windowSuccess() {
    Fixture f;
    f.replayWindowCapacity = 2;
    f.resident(1, {2, 20});
    f.resident(2, {3, 30});
    f.admittedReplayCost = {5, 50};
    auto* old = f.chunks[0].handle.token.get();
    f.pending(3, {4, 40});
    f.complete();
    check(f.chunks[0].state == StreamState::Dormant && f.chunks[0].handle.token.get() == old &&
          f.chunks[1].state == StreamState::Loaded && f.chunks[2].state == StreamState::Loaded &&
          f.chunks[2].handle.token && f.chunks[2].handle.token->id == 3 &&
          same(f.admittedReplayCost, 7, 70) && f.observedInstalls == 1 && f.tracker.destroyed == 0,
          "window drops oldest only after successful install");
}
void nearestSuccess() {
    Fixture f;
    f.nearestReplayCapacity = 1;
    f.resident(1, {2, 20});
    f.admittedReplayCost = {2, 20};
    f.pending(2, {4, 40});
    f.complete();
    check(f.chunks[1].state == StreamState::Dormant && f.chunks[1].handle.token &&
          f.chunks[1].handle.token->id == 2 && same(f.chunks[1].replayCost, 4, 40) &&
          f.chunks[0].state == StreamState::Loaded && same(f.admittedReplayCost, 2, 20),
          "nearest publishes dormant without changing selected total");
}
void exceptionsKeepResident() {
    for (bool missingBounds : {true, false}) {
        Fixture f;
        f.resident(1, {2, 20});
        f.admittedReplayCost = {2, 20};
        auto* old = f.chunks[0].handle.token.get();
        f.replayBoundsEnabled = missingBounds;
        f.engine.throwOnAdopt = !missingBounds;
        f.pending(2, {3, 30}, !missingBounds);
        bool threw = false;
        try { f.complete(); } catch (const std::exception&) { threw = true; }
        check(threw && f.chunks[0].state == StreamState::Loaded && f.chunks[0].handle.token.get() == old &&
              same(f.admittedReplayCost, 2, 20) && !f.chunks[1].handle.token &&
              f.chunks[1].state == StreamState::Pending && f.tracker.destroyed == 0 &&
              f.tracker.adopted == (missingBounds ? 0 : 1),
              "bounds and adoption exceptions retain resident state");
    }
}
void estimationExceptionKeepsResident() {
    Fixture f;
    f.resident(1, {2, 20});
    f.admittedReplayCost = {2, 20};
    auto* old = f.chunks[0].handle.token.get();
    f.pending(2, {3, 30});
    scene::throwOnEstimate = true;
    bool threw = false;
    try { f.complete(); } catch (const std::exception&) { threw = true; }
    scene::throwOnEstimate = false;
    check(threw && f.tracker.adopted == 1 && f.tracker.created == 2 && f.tracker.destroyed == 1 &&
          f.chunks[0].state == StreamState::Loaded && f.chunks[0].handle.token.get() == old &&
          same(f.chunks[0].replayCost, 2, 20) && same(f.admittedReplayCost, 2, 20) &&
          f.chunks[1].state == StreamState::Pending && !f.chunks[1].handle.token,
          "estimator exception destroys candidate and retains resident");
}
int main() {
    appendSuccess();
    rejectCandidate(0, 0);
    rejectCandidate(0, 0, {6, 1}); // individually affordable, aggregate exceeds limit
    rejectCandidate(2, 0);
    rejectCandidate(0, 1);
    windowSuccess();
    nearestSuccess();
    exceptionsKeepResident();
    estimationExceptionKeepsResident();
    std::cout << "extracted completion publication ownership fixture passed\n";
}

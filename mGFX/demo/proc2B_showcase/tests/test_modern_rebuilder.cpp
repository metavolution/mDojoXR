#include <array>
#include <iostream>
#include <memory>
#include <vector>

#include "../ModernRebuilder.h"

namespace {
using mgfx::proc2b_showcase::ModernRebuilder;
using Intent = ModernRebuilder::Intent;
using Tier = ModernRebuilder::Tier;
using Composition = ModernRebuilder::Composition;
using WorkState = ModernRebuilder::WorkState;
using FailureKind = ModernRebuilder::FailureKind;
constexpr auto tier = Tier::Med;
int checks = 0, failures = 0;
void require(bool value, const char* message) {
    ++checks;
    if (!value) { ++failures; std::cerr << "FAIL: " << message << '\n'; }
}
Intent intent(std::uint64_t seed) { Intent result; result.seed = seed; return result; }
Composition composition(const Intent& input, Tier requestedTier) {
    Composition result;
    result.plan.intent = input;
    result.plan.policy.budget.tier = requestedTier;
    return result;
}

// Explicit input mutations also exercise completion admission, not just Apply
// coalescing. Expectations do not call the production request comparator.
constexpr std::array<void (*)(Intent&), 15> intentEdits{
    [](Intent& i) { ++i.seed; }, [](Intent& i) { i.preset = mgfx::procedural2B::worlds::WorldPreset::Forest; },
    [](Intent& i) { i.density += 0.1f; }, [](Intent& i) { i.botany += 0.1f; },
    [](Intent& i) { i.circuitry += 0.1f; }, [](Intent& i) { i.floorY = -0.0f; },
    [](Intent& i) { i.centerZ += 1; }, [](Intent& i) { i.starfield = !i.starfield; },
    [](Intent& i) { i.openPortal = !i.openPortal; }, [](Intent& i) { i.warmth += 0.1f; },
    [](Intent& i) { i.organicCurvature += 0.1f; }, [](Intent& i) { i.symmetry += 0.1f; },
    [](Intent& i) { i.patina += 0.1f; }, [](Intent& i) { i.emissiveActivity += 0.1f; },
    [](Intent& i) { ++i.morphologyComplexity; }};

void requireNotice(ModernRebuilder& owner, FailureKind kind, std::uint64_t requestId) {
    const auto notice = owner.takeFailure();
    require(notice && notice->kind == kind && notice->requestId == requestId,
            "failure identifies the expected kind and submitted request");
    require(!owner.takeFailure(), "failure feedback is consumable exactly once");
}

// Real std::future values, with explicit completion order and no sleeps/GPU work.
struct Launcher {
    struct Job { Intent input; Tier tier; std::promise<Composition> result; };
    std::vector<std::unique_ptr<Job>> jobs;
    bool failNext = false, invalidNext = false, unknownNext = false;
    std::future<Composition> operator()(const Intent& input, Tier requestedTier) {
        if (std::exchange(failNext, false)) throw std::runtime_error("fixture launch failure");
        if (std::exchange(unknownNext, false)) throw 7;
        if (std::exchange(invalidNext, false)) return {};
        auto job = std::make_unique<Job>();
        job->input = input; job->tier = requestedTier;
        auto future = job->result.get_future();
        jobs.push_back(std::move(job));
        return future;
    }
    void complete(std::size_t index, Composition result) { jobs.at(index)->result.set_value(std::move(result)); }
    void complete(std::size_t index) {
        const auto& job = *jobs.at(index);
        complete(index, composition(job.input, job.tier));
    }
};

void equalityAndCoalescing() {
    Launcher launch;
    const auto a = intent(42), b = intent(43), c = intent(44), d = intent(45);
    ModernRebuilder owner(std::ref(launch), a, tier);
    require(!owner.requiresBuild(a, tier), "published selection needs no reservation");
    owner.request(a, tier);
    require(launch.jobs.empty(), "published Apply does not launch");
    require(owner.requiresBuild(a, Tier::High), "tier is part of request identity");
    for (auto edit : intentEdits) {
        auto changed = a; edit(changed);
        require(owner.requiresBuild(changed, tier), "every explicit intent field participates in request identity");
    }
    owner.request(b, tier);
    require(!owner.takeReady() && launch.jobs.size() == 1, "uncompleted future remains owned without blocking");
    owner.request(b, tier); owner.request(c, tier); owner.request(c, tier);
    require(launch.jobs.size() == 1 && !owner.requiresBuild(c, tier), "active/pending duplicates do not launch");
    owner.request(d, tier);
    require(owner.requiresBuild(c, tier), "latest pending selection replaces the previous one");
    owner.request(b, tier);
    require(owner.requiresBuild(d, tier), "returning to active work clears pending work");
    launch.complete(0);
    auto result = owner.takeReady();
    require(result && result->plan.intent.seed == b.seed && launch.jobs.size() == 1,
            "reselected active result is useful without launching displaced pending work");
    require(owner.requiresBuild(b, tier), "CPU success is not native publication; failed adoption remains retryable");
    owner.published(b, tier);
    require(!owner.requiresBuild(b, tier), "only host publication updates the accepted selection");
    owner.request(b, tier);
    require(launch.jobs.size() == 1, "published duplicate stays coalesced");
}

void latestWinsAndPublishedReturn() {
    Launcher launch;
    const auto a = intent(42), b = intent(43), c = intent(44), d = intent(45);
    ModernRebuilder owner(std::ref(launch), a, tier);
    owner.request(b, tier); owner.request(c, tier); owner.request(d, tier);
    launch.complete(0);
    require(!owner.takeReady(), "superseded CPU result cannot reach native adoption");
    require(launch.jobs.size() == 2 && launch.jobs[1]->input.seed == d.seed,
            "only the latest pending request launches after active completion");
    launch.complete(1);
    auto result = owner.takeReady();
    require(result && result->plan.intent.seed == d.seed, "latest desired result is returned");
    owner.published(d, tier);
    owner.request(b, tier); owner.request(c, tier); owner.request(d, tier);
    launch.complete(2);
    require(!owner.takeReady() && launch.jobs.size() == 3,
            "returning to published content discards active result and drops pending work");
    require(!owner.requiresBuild(d, tier) && owner.requiresBuild(c, tier),
            "published identity survives obsolete completion");
}

void failureAndRetry() {
    Launcher launch;
    const auto a = intent(42), b = intent(43), c = intent(44);
    ModernRebuilder owner(std::ref(launch), a, tier);
    for (bool invalid : {false, true}) {
        launch.invalidNext = invalid; launch.failNext = !invalid;
        bool rejected = false;
        try { owner.request(b, tier); }
        catch (const std::exception&) { rejected = true; }
        require(rejected && launch.jobs.empty() && owner.requiresBuild(b, tier) &&
                    !owner.requiresBuild(a, tier), "launch failure/invalid future cannot publish active intent");
    }
    owner.request(b, tier); owner.request(c, tier);
    launch.jobs[0]->result.set_exception(std::make_exception_ptr(std::runtime_error("fixture compiler failure")));
    require(!owner.takeReady() && launch.jobs.size() == 2, "failed active compilation still starts pending work");
    launch.jobs[1]->result.set_exception(std::make_exception_ptr(7));
    require(!owner.takeReady() && owner.requiresBuild(c, tier), "unknown compiler failure is contained and retryable");
    owner.request(b, tier); owner.request(c, tier);
    launch.failNext = true;
    launch.complete(2);
    require(!owner.takeReady() && owner.requiresBuild(c, tier), "pending launch failure discards stale result and remains retryable");
    owner.request(c, tier);
    launch.complete(3);
    auto result = owner.takeReady();
    require(result && result->plan.intent.seed == c.seed, "new request succeeds after compilation and launch failures");
    require(!owner.requiresBuild(a, tier), "all failed/unpublished candidates preserve accepted intent");
    bool rejected = false;
    try { ModernRebuilder empty({}, a, tier); }
    catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "an empty launcher is rejected before any work");
}

void drainContract() {
    Launcher launch;
    ModernRebuilder owner(std::ref(launch), intent(42), tier);
    owner.request(intent(43), tier); owner.request(intent(44), tier);
    launch.complete(0);
    owner.drain(); owner.drain();
    require(!owner.takeReady() && launch.jobs.size() == 1, "drain consumes active result and never starts pending work");

    std::promise<void> release, entered, finished;
    auto gate = release.get_future().share();
    auto started = entered.get_future();
    auto done = finished.get_future();
    {
        ModernRebuilder asynchronous([&](const Intent& input, Tier requestedTier) {
            return std::async(std::launch::async, [&, input, requestedTier, gate] {
                entered.set_value();
                gate.wait();
                finished.set_value();
                return composition(input, requestedTier);
            });
        }, intent(42), tier);
        asynchronous.request(intent(43), tier);
        started.wait();
        release.set_value();
    } // Destruction drains while the launch callback's borrowed resources live.
    require(done.wait_for(std::chrono::seconds(0)) == std::future_status::ready,
            "destructor retires real async work before borrowed resources leave scope");
}

void deferredLaunchContract() {
    bool executed = false;
    const auto a = intent(42), b = intent(43);
    ModernRebuilder owner([&](const Intent& input, Tier requestedTier) {
        return std::async(std::launch::deferred, [&, input, requestedTier] {
            executed = true;
            return composition(input, requestedTier);
        });
    }, a, tier);
    bool rejected = false;
    try { owner.request(b, tier); }
    catch (const std::logic_error&) { rejected = true; }
    require(rejected && !executed, "deferred work must reject instead of becoming a permanently unready job");
    require(owner.requiresBuild(b, tier) && !owner.takeReady(), "deferred launch cannot publish active intent");
    owner.drain();
    require(!executed, "rejected deferred work must not execute inline during shutdown");
}

void transactionalAdmission() {
    Launcher launch;
    const auto a = intent(42), b = intent(43), c = intent(44), d = intent(45);
    ModernRebuilder owner(std::ref(launch), a, tier);
    unsigned admissions = 0;
    const auto admit = [&] { ++admissions; };
    const auto refuse = [&] { ++admissions; throw std::runtime_error("fixture resource refusal"); };
    owner.request(a, tier, refuse);
    require(admissions == 0 && launch.jobs.empty(), "published content bypasses resource admission");
    owner.request(b, tier, admit);
    owner.request(b, tier, refuse);
    require(admissions == 1 && launch.jobs.size() == 1, "new active work admits once; reuse bypasses admission");
    owner.request(c, tier, admit);
    owner.request(c, tier, refuse);
    require(admissions == 2 && launch.jobs.size() == 1, "new pending work admits once; repeats bypass admission");
    bool refused = false;
    try { owner.request(d, tier, refuse); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && admissions == 3 && launch.jobs.size() == 1 &&
                !owner.requiresBuild(c, tier) && owner.requiresBuild(d, tier),
            "failed admission preserves the older pending request and active job");
    requireNotice(owner, FailureKind::Admission, 0);
    require(owner.workState() == WorkState::Queued && !owner.requiresBuild(c, tier),
            "consuming admission feedback preserves pending selection");
    launch.complete(0);
    require(!owner.takeReady() && launch.jobs.size() == 2 && launch.jobs[1]->input.seed == c.seed,
            "preserved pending work starts when the superseded active job finishes");
    launch.complete(1);
    auto result = owner.takeReady();
    require(result && result->plan.intent.seed == c.seed, "refusal cannot replace the previous desired selection");
    owner.published(c, tier);
    refused = false;
    try { owner.request(d, tier, refuse); }
    catch (const std::runtime_error&) { refused = true; }
    require(refused && admissions == 4 && launch.jobs.size() == 2 &&
                !owner.requiresBuild(c, tier) && !owner.takeReady(),
            "idle admission failure cannot launch or alter the accepted generation");
    requireNotice(owner, FailureKind::Admission, 0);
    owner.request(d, tier, admit);
    require(admissions == 5 && launch.jobs.size() == 3, "refused work can be admitted later exactly once");
    launch.complete(2);
    result = owner.takeReady();
    require(result && result->plan.intent.seed == d.seed, "retry after resource refusal reaches CPU completion");
}

void completionBinding() {
    const auto a = intent(42), b = intent(43);
    for (auto requestedTier : {Tier::Med, Tier::High}) {
        Launcher launch;
        ModernRebuilder owner(std::ref(launch), a, tier);
        owner.request(b, requestedTier);
        launch.complete(0);
        auto result = owner.takeReady();
        require(result && result->plan.intent.seed == b.seed &&
                    result->plan.policy.budget.tier == requestedTier && !owner.takeFailure(),
                "matching intent and explicit Med/High tier reach the host without a failure");
        require(owner.requiresBuild(b, requestedTier) && !owner.requiresBuild(a, tier),
                "matching CPU output alone cannot replace the native accepted selection");
        owner.published(b, requestedTier);
        require(!owner.requiresBuild(b, requestedTier), "host publication admits the explicit returned tier");
    }
    // Each independent wrong-result case gets a fresh request ID sequence.
    // The final case changes only tier; the others change exactly one intent field.
    for (std::size_t edit = 0; edit <= intentEdits.size(); ++edit) {
        Launcher launch;
        ModernRebuilder owner(std::ref(launch), a, tier);
        owner.request(b, Tier::High);
        auto wrong = composition(b, Tier::High);
        if (edit < intentEdits.size()) intentEdits[edit](wrong.plan.intent);
        else wrong.plan.policy.budget.tier = Tier::Med;
        launch.complete(0, std::move(wrong));
        require(!owner.takeReady(), "wrong returned field/tier cannot reach native adoption");
        requireNotice(owner, FailureKind::ResultMismatch, 1);
        require(owner.workState() == WorkState::Idle && owner.requiresBuild(b, Tier::High) &&
                    !owner.requiresBuild(a, tier), "mismatch preserves accepted identity and permits retry");
        owner.request(b, Tier::High);
        launch.complete(1);
        auto result = owner.takeReady();
        require(result && result->plan.intent.seed == b.seed && !owner.takeFailure(),
                "matching retry succeeds after a rejected completion");
    }
}

void selectedFailureFeedback() {
    const auto a = intent(42), b = intent(43);
    for (bool unknown : {false, true}) {
        Launcher launch;
        ModernRebuilder owner(std::ref(launch), a, tier);
        owner.request(b, tier);
        launch.jobs[0]->result.set_exception(unknown ? std::make_exception_ptr(7) :
            std::make_exception_ptr(std::runtime_error("selected compiler failure")));
        require(!owner.takeReady(), "selected standard/unknown compiler failure returns no candidate");
        requireNotice(owner, FailureKind::Compilation, 1);
        require(owner.workState() == WorkState::Idle && !owner.requiresBuild(a, tier) &&
                    owner.requiresBuild(b, tier), "failure observation preserves acceptance and retry");
        owner.request(b, tier);
        launch.complete(1);
        require(owner.takeReady().has_value(), "selected compiler failure does not prevent later completion");
    }
    for (unsigned failure = 0; failure < 3; ++failure) {
        Launcher launch;
        ModernRebuilder owner(std::ref(launch), a, tier);
        launch.failNext = failure == 0;
        launch.unknownNext = failure == 1;
        launch.invalidNext = failure == 2;
        bool rejected = false;
        try { owner.request(b, tier); } catch (...) { rejected = true; }
        require(rejected && owner.workState() == WorkState::Idle && !owner.requiresBuild(a, tier),
                "standard/unknown/invalid launch failure preserves accepted idle state");
        requireNotice(owner, FailureKind::Launch, 1);
        owner.request(b, tier);
        launch.complete(0);
        require(owner.takeReady().has_value(), "launch feedback does not prevent retry");
    }
}

void obsoleteFailureFeedback() {
    const auto a = intent(42), b = intent(43), c = intent(44);
    for (unsigned failure = 0; failure < 3; ++failure) {
        // Old compilation failures and wrong results must not relabel published A.
        Launcher launch;
        ModernRebuilder owner(std::ref(launch), a, tier);
        owner.request(b, tier);
        owner.request(a, tier);
        require(owner.workState() == WorkState::Draining, "return to published drains obsolete work");
        if (failure == 2) launch.complete(0, composition(c, tier));
        else launch.jobs[0]->result.set_exception(failure == 0 ?
            std::make_exception_ptr(std::runtime_error("obsolete compiler failure")) : std::make_exception_ptr(7));
        require(!owner.takeReady() && !owner.takeFailure() && owner.workState() == WorkState::Idle &&
                    !owner.requiresBuild(a, tier), "obsolete failure/mismatch leaves published content idle and unlabelled");
    }
    for (unsigned failure = 0; failure < 3; ++failure) {
        for (bool unknownLaunch : {false, true}) {
            Launcher launch;
            ModernRebuilder owner(std::ref(launch), a, tier);
            owner.request(b, tier);
            owner.request(c, tier);
            if (failure == 2) launch.complete(0, composition(a, tier));
            else launch.jobs[0]->result.set_exception(failure == 0 ?
                std::make_exception_ptr(std::runtime_error("obsolete compiler failure")) : std::make_exception_ptr(7));
            launch.failNext = !unknownLaunch;
            launch.unknownNext = unknownLaunch;
            require(!owner.takeReady(), "obsolete failure cannot return a candidate when pending launch fails");
            requireNotice(owner, FailureKind::Launch, 2);
            require(owner.workState() == WorkState::Idle && !owner.requiresBuild(a, tier) &&
                        owner.requiresBuild(c, tier), "failed pending launch preserves accepted state and permits retry");
            owner.request(c, tier);
            launch.complete(1);
            require(owner.takeReady().has_value(), "pending launch can recover after an obsolete failure");
        }
    }
}

void selectionAndWorkState() {
    const auto a = intent(42), b = intent(43), c = intent(44), d = intent(45);
    const auto refuse = [] { throw std::runtime_error("fixture admission refusal"); };
    // A new selection and each reuse path must clear unread obsolete feedback.
    for (unsigned selection = 0; selection < 4; ++selection) {
        Launcher launch;
        ModernRebuilder owner(std::ref(launch), a, tier);
        require(owner.workState() == WorkState::Idle && !owner.takeFailure(), "published start is idle without feedback");
        owner.request(b, tier);
        require(owner.workState() == WorkState::Running && !owner.takeReady(), "unready active work remains running");
        owner.request(c, tier);
        require(owner.workState() == WorkState::Queued, "one pending edit projects queued work");
        bool rejected = false;
        try { owner.request(d, tier, refuse); } catch (const std::runtime_error&) { rejected = true; }
        require(rejected && owner.workState() == WorkState::Queued && !owner.requiresBuild(c, tier),
                "refused admission keeps preceding queued selection and leaves an unread notice");
        // Do not consume the notice before the successful selection being tested.
        const auto selected = selection == 0 ? a : selection == 1 ? b : selection == 2 ? c : d;
        owner.request(selected, tier);
        const auto expected = selection == 0 ? WorkState::Draining :
            selection == 1 ? WorkState::Running : WorkState::Queued;
        require(owner.workState() == expected && !owner.takeFailure(),
                "published/active/pending/new selection clears obsolete feedback and projects ownership");
        launch.complete(0);
        auto result = owner.takeReady();
        if (selection >= 2) {
            require(!result && launch.jobs.size() == 2 && launch.jobs[1]->input.seed == selected.seed &&
                        owner.workState() == WorkState::Running, "selected pending work starts after obsolete work retires");
            launch.complete(1);
            result = owner.takeReady();
        }
        require((selection == 0 ? !result : result && result->plan.intent.seed == selected.seed) &&
                    owner.workState() == WorkState::Idle, "retirement returns only selected work and projects idle ownership");
        require(!owner.requiresBuild(a, tier), "work/status transitions alone do not publish native content");
    }
    Launcher launch;
    ModernRebuilder owner(std::ref(launch), a, tier);
    try { owner.request(b, tier, refuse); } catch (const std::runtime_error&) {}
    launch.failNext = true;
    try { owner.request(b, tier); } catch (const std::runtime_error&) {}
    requireNotice(owner, FailureKind::Admission, 0); // Later failure cannot replace first unread feedback.
    try { owner.request(b, tier, refuse); } catch (const std::runtime_error&) {}
    owner.published(a, tier);
    require(!owner.takeFailure() && owner.workState() == WorkState::Idle && !owner.requiresBuild(a, tier),
            "native acknowledgement clears unread feedback without starting work");
}
} // namespace

int main() {
    try {
        equalityAndCoalescing(); latestWinsAndPublishedReturn(); failureAndRetry();
        drainContract(); deferredLaunchContract(); transactionalAdmission();
        completionBinding(); selectedFailureFeedback(); obsoleteFailureFeedback(); selectionAndWorkState();
    }
    catch (const std::exception& error) { require(false, error.what()); }
    std::cout << "Modern rebuild coordinator: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

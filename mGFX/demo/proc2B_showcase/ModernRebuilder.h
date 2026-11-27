#pragma once

// Showcase-local cold-job owner, independent of the native renderer. The launch
// callback owns no publication authority: only published() records host acceptance.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <future>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include "ModernBuildRequest.h"

namespace mgfx::proc2b_showcase {

// Host-owned coordinator: the orchestration thread never occupies a leaf
// worker while waiting on that same pool. Futures and their borrowed pool are
// drained before the pool can be destroyed, including exceptional shutdown.
class ModernRebuilder {
public:
    using Intent = mgfx::procedural2B::worlds::WorldIntent;
    using Tier = mgfx::procedural2B::PerformanceTier;
    using Composition = mgfx::procedural2B::worlds::CompiledComposition;

    using Launch = std::function<std::future<Composition>(const Intent&, Tier)>;

    enum class WorkState { Idle, Running, Queued, Draining };
    enum class FailureKind { Admission, Launch, Compilation, ResultMismatch };
    struct FailureNotice {
        FailureKind kind;
        std::uint64_t requestId; // Zero means refusal before an ID was allocated.
    };

    // Project existing ownership rather than maintaining another state machine.
    [[nodiscard]] WorkState workState() const noexcept {
        if (m_pending) return WorkState::Queued;
        if (!m_active) return WorkState::Idle;
        return m_desired ? WorkState::Running : WorkState::Draining;
    }
    // One bounded first-unread notice for the selected work. A successful new
    // selection/publication supersedes it; obsolete jobs remain in the logs.
    // Consuming feedback cannot affect scheduling or native publication.
    [[nodiscard]] std::optional<FailureNotice> takeFailure() noexcept {
        return std::exchange(m_failure, std::nullopt);
    }

    // The host supplies compilation and keeps borrowed resources alive through drain.
    ModernRebuilder(Launch launch, const Intent& publishedIntent, Tier publishedTier)
        : m_launch(std::move(launch)), m_publishedIntent(publishedIntent), m_publishedTier(publishedTier) {
        if (!m_launch) throw std::invalid_argument("showcase generation launcher is empty");
    }
    ModernRebuilder(const ModernRebuilder&) = delete;
    ModernRebuilder& operator=(const ModernRebuilder&) = delete;
    ~ModernRebuilder() noexcept { drain(); }

    // Reservation is needed only for genuinely new work. Returning to published
    // or running content must not reject on a budget for a redundant candidate.
    [[nodiscard]] bool requiresBuild(const Intent& intent, Tier tier) const noexcept {
        return classify(intent, tier) == Selection::New;
    }

    // Called only after the native scene/environment owner has committed. CPU
    // completion or a rejected adoption cannot redefine what is published.
    void published(const Intent& intent, Tier tier) noexcept {
        static_assert(std::is_nothrow_copy_assignable_v<Intent>);
        m_publishedIntent = intent;
        m_publishedTier = tier;
        m_failure.reset();
    }

    // Admission is synchronous host-owned policy, not a second budget model.
    // New work is admitted before queue/desired state changes; a thrown refusal
    // therefore preserves the previous useful request, including pending work.
    void request(const Intent& intent, Tier tier, const std::function<void()>& admitNew = {}) {
        switch (classify(intent, tier)) {
        case Selection::Published:
            m_pending.reset();
            m_desired.reset(); // Running work drains, but cannot replace this selection.
            m_failure.reset();
            return;
        case Selection::Active:
            m_pending.reset();
            m_desired = m_active->request.id; // Reuse this job, even after a pending edit.
            m_failure.reset();
            return;
        case Selection::Pending:
            m_failure.reset();
            return;
        case Selection::New:
            break;
        }
        if (m_serial == std::numeric_limits<std::uint64_t>::max()) {
            noteFailure(FailureKind::Admission, 0);
            throw std::overflow_error("showcase generation request counter exhausted");
        }
        try { if (admitNew) admitNew(); }
        catch (...) { noteFailure(FailureKind::Admission, 0); throw; }
        const Request next{m_serial + 1, intent, tier};
        if (m_active) {
            m_pending = next; // One latest request; older pending edits are replaced.
            std::printf("[proc2B_showcase] queued request %llu (latest pending)\n",
                static_cast<unsigned long long>(next.id));
        } else {
            try { start(next); }
            catch (...) { noteFailure(FailureKind::Launch, next.id); throw; }
        }
        m_serial = next.id;
        m_desired = next.id;
        m_failure.reset();
    }

    // Called only by the render/host thread, after processing new input.
    // A stale completion is always observed and destroyed, never adopted.
    [[nodiscard]] std::optional<Composition> takeReady() {
        if (!m_active || m_active->future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return std::nullopt;
        // Retain the submitted values as well as the scheduling ID. A future
        // identifies a job, but does not prove that its output describes the
        // recipe/tier admitted for that job. Request copies are nonthrowing.
        const Request finished = m_active->request;
        // The host cannot change selection while it consumes this completion.
        // A superseded job still drains/logs, but cannot fail the current edit.
        const bool selected = m_desired && finished.id == *m_desired;
        std::optional<Composition> result;
        try {
            result.emplace(m_active->future.get());
        } catch (const std::exception& error) {
            if (selected) noteFailure(FailureKind::Compilation, finished.id);
            std::fprintf(stderr, "[proc2B_showcase] request %llu CPU generation failed: %s\n",
                static_cast<unsigned long long>(finished.id), error.what());
        } catch (...) {
            if (selected) noteFailure(FailureKind::Compilation, finished.id);
            std::fprintf(stderr, "[proc2B_showcase] request %llu CPU generation failed\n",
                static_cast<unsigned long long>(finished.id));
        }
        m_active.reset();
        if (result && !sameModernBuildRequest(
                result->plan.intent, result->plan.policy.budget.tier,
                finished.intent, finished.tier)) {
            // Fail before the host reads cache costs or uploads anything. This
            // is metadata agreement, not proof of geometry/content integrity.
            result.reset();
            if (selected) noteFailure(FailureKind::ResultMismatch, finished.id);
            std::fprintf(stderr,
                "[proc2B_showcase] request %llu discarded CPU output with mismatched recipe or tier\n",
                static_cast<unsigned long long>(finished.id));
        }
        if (!selected) {
            result.reset();
            std::printf("[proc2B_showcase] discarded superseded request %llu\n",
                static_cast<unsigned long long>(finished.id));
        }
        if (m_pending) {
            const auto next = *m_pending;
            m_pending.reset();
            try { start(next); }
            catch (const std::exception& error) {
                m_desired.reset();
                noteFailure(FailureKind::Launch, next.id);
                std::fprintf(stderr, "[proc2B_showcase] request %llu could not start: %s\n",
                    static_cast<unsigned long long>(next.id), error.what());
            } catch (...) {
                m_desired.reset();
                noteFailure(FailureKind::Launch, next.id);
                std::fprintf(stderr, "[proc2B_showcase] request %llu could not start\n",
                    static_cast<unsigned long long>(next.id));
            }
        }
        return result;
    }

    void drain() noexcept {
        m_pending.reset();
        m_desired.reset();
        if (m_active) {
            try { (void)m_active->future.get(); }
            catch (const std::exception& error) {
                std::fprintf(stderr, "[proc2B_showcase] shutdown generation failed: %s\n", error.what());
            } catch (...) {
                std::fprintf(stderr, "[proc2B_showcase] shutdown generation failed\n");
            }
        }
        m_active.reset();
    }

private:
    void noteFailure(FailureKind kind, std::uint64_t requestId) noexcept {
        if (!m_failure) m_failure = FailureNotice{kind, requestId};
    }
    enum class Selection { Published, Active, Pending, New };
    struct Request { std::uint64_t id; Intent intent; Tier tier; };
    static_assert(std::is_nothrow_copy_constructible_v<Request>);
    static_assert(std::is_nothrow_copy_assignable_v<Request>);
    struct ActiveJob {
        Request request;
        std::future<Composition> future;
        ActiveJob(const Request& input, std::future<Composition>&& task) noexcept
            : request(input), future(std::move(task)) {}
    };
    [[nodiscard]] static bool matches(const Request& request, const Intent& intent, Tier tier) noexcept {
        return sameModernBuildRequest(request.intent, request.tier, intent, tier);
    }
    [[nodiscard]] Selection classify(const Intent& intent, Tier tier) const noexcept {
        if (sameModernBuildRequest(intent, tier, m_publishedIntent, m_publishedTier)) return Selection::Published;
        if (m_active && matches(m_active->request, intent, tier)) return Selection::Active;
        if (m_pending && matches(*m_pending, intent, tier)) return Selection::Pending;
        return Selection::New;
    }
    void start(const Request& request) {
        if (m_active) throw std::logic_error("showcase already has an active generation job");
        auto future = m_launch(request.intent, request.tier);
        if (!future.valid()) throw std::logic_error("showcase generation launcher returned an invalid future");
        // A deferred future never progresses under wait_for(0). Reject it rather
        // than freeze polling or run world generation inline in the host/drain.
        if (future.wait_for(std::chrono::seconds(0)) == std::future_status::deferred)
            throw std::logic_error("showcase generation launcher returned deferred work");
        // No throwing copy after launch: request and its future publish as one
        // owner, so callers cannot observe an unpaired or half-started job.
        m_active.emplace(request, std::move(future));
        std::printf("[proc2B_showcase] started request %llu\n", static_cast<unsigned long long>(request.id));
    }

    Launch m_launch;
    Intent m_publishedIntent;
    Tier m_publishedTier;
    std::optional<ActiveJob> m_active;
    std::optional<Request> m_pending;
    std::optional<FailureNotice> m_failure;
    // Serial allocation never rewinds. Desired may select an older still-running
    // job, or be empty when the already-published generation was selected again.
    std::uint64_t m_serial = 0;
    std::optional<std::uint64_t> m_desired;
};

} // namespace mgfx::proc2b_showcase

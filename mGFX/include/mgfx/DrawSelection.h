#pragma once

#include <memory>
#include <utility>

namespace mgfx {

class DrawSelectionScope;

// Recording selection only; submission/completion are separate qualifications.
// Empty means no enclosing draw transaction can subsequently roll this back.
class DrawSelection {
public:
    [[nodiscard]] bool selected() const noexcept {
        for (const auto* state=state_.get();state;state=state->parent.get())
            if (!state->retained) return false;
        return true;
    }
private:
    friend class DrawSelectionScope;
    struct State {
        bool retained=true;
        std::shared_ptr<const State> parent;
    };
    std::shared_ptr<const State> state_;
};

// Owner-thread, synchronous recording scope. Capture is lazy: ordinary draw
// groups allocate nothing. Deferred observers retain values, never this stack.
class DrawSelectionScope {
public:
    explicit DrawSelectionScope(DrawSelectionScope*& current) noexcept
        : current_(current),parent_(current) { current_=this; }
    ~DrawSelectionScope() { close(false); }
    DrawSelectionScope(const DrawSelectionScope&)=delete;
    DrawSelectionScope& operator=(const DrawSelectionScope&)=delete;

    [[nodiscard]] DrawSelection capture() {
        if (!state_) {
            auto parent=parent_ ? parent_->capture() : DrawSelection{};
            state_=std::make_shared<DrawSelection::State>();
            state_->parent=std::move(parent.state_);
        }
        DrawSelection result;
        result.state_=state_;
        return result;
    }
    // Closing a successful fallback restores the parent before its sibling
    // candidate is recorded; the retained state can still be rejected later.
    void close(bool accepted) noexcept {
        if (closed_) return;
        if (!accepted) reject();
        current_=parent_;
        closed_=true;
    }
    void reject() noexcept { if (state_) state_->retained=false; }
private:
    DrawSelectionScope*& current_;
    DrawSelectionScope* parent_;
    std::shared_ptr<DrawSelection::State> state_;
    bool closed_=false;
};

} // namespace mgfx

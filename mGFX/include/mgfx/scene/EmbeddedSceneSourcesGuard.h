#pragma once

#include "mgfx/scene/Scene.h"
#include "mgfx/scene/TextureDecode.h"

namespace mgfx::scene {

// One cleanup owner for encoded inputs during CPU import/preparation or GPU adoption.
// Different texture roles may borrow the same URI: release only after ALL
// readers finish, including workers whose futures contain exceptions. Encoded
// inputs need not survive GPU retirement; uploads own their staging bytes.
//
// The Scene must outlive this guard. Moving its textures transfers cleanup to
// the receiver; this guard releases only entries still present in the Scene.
// Establish the guard before fallible validation or candidate allocation so
// rejection cannot bypass cleanup of inputs that have not yet been read.
// For parallel adoption, declare the worker/transfer drain guard AFTER this
// guard so reverse destruction order drains readers before releasing inputs.
// Captured ImageInput values also protect queued readers. URI-based readers
// still need registration until acquisition; keep cleanup ordered after drain.
// This is scoped cleanup, not cross-scene ownership or synchronization: unrelated
// scenes must not concurrently borrow or release these same store entries.
class EmbeddedSceneSourcesGuard {
public:
    explicit EmbeddedSceneSourcesGuard(const Scene& source) noexcept
        : m_source(&source) {}
    EmbeddedSceneSourcesGuard(Scene&&) = delete;
    EmbeddedSceneSourcesGuard(const Scene&&) = delete;

    ~EmbeddedSceneSourcesGuard() noexcept { release(); }

    EmbeddedSceneSourcesGuard(const EmbeddedSceneSourcesGuard&) = delete;
    EmbeddedSceneSourcesGuard& operator=(const EmbeddedSceneSourcesGuard&) = delete;

    void release() noexcept {
        if (!m_source) return;
        for (const auto& texture : m_source->textures) {
            releaseEmbeddedSourceIfAny(texture.uri);
        }
        m_source = nullptr;
    }

    // Transfer the cleanup obligation to a returned Scene owner without
    // releasing its bytes. Use only once that return/publication can succeed.
    void dismiss() noexcept { m_source = nullptr; }

private:
    const Scene* m_source;
};

} // namespace mgfx::scene

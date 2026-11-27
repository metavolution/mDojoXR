// Actual selected-level and acceptance methods with controlled draw/submit sinks.
// Transaction query and submit capacity are controlled endpoints; this qualifies
// helper reactions, not Drawable scope wiring, native allocation or GPU completion.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace mgfx {
namespace math {
struct mat4 { std::array<float, 16> values{}; bool operator==(const mat4&) const = default; };
struct vec4 { std::array<float, 4> values{}; bool operator==(const vec4&) const = default; };
}
namespace vk {
struct Mesh { int id; };
struct FrameLoop {
    std::function<void(bool)> callback;
    bool capacity = true;
    unsigned rejectedCallbacks = 0;
    template<class F> bool enqueueSubmitCommit(F fn) {
        if (!capacity) {
            ++rejectedCallbacks;
            fn(false); // FrameLoop's templated adapter settles capacity refusal synchronously.
            return false;
        }
        callback = std::move(fn);
        return true;
    }
    void settle(bool accepted) { auto fn = std::move(callback); fn(accepted); }
};
}
using MaterialHandle = std::uint32_t;
struct MeshLodLevel { std::shared_ptr<const vk::Mesh> mesh; };
struct MeshLodGroup {
    std::vector<MeshLodLevel> data;
    [[nodiscard]] std::size_t levelCount() const noexcept { return data.size(); }
    [[nodiscard]] std::span<const MeshLodLevel> levels() const noexcept { return data; }
};
class MeshLodAcceptance {
public:
    explicit MeshLodAcceptance(std::size_t placements);
    [[nodiscard]] std::optional<std::size_t> accepted(std::size_t placement) const noexcept;
    void propose(std::size_t placement, std::size_t level) noexcept;
    [[nodiscard]] bool commitOnSubmit(vk::FrameLoop& loop);
private:
    static constexpr std::uint8_t kNone = 0xFF;
    struct State { std::vector<std::uint8_t> accepted, proposed; };
    std::shared_ptr<State> m_state;
};
struct Drawable {
    bool allow = true;
    bool transactionActive = false;
    unsigned calls = 0;
    std::shared_ptr<const vk::Mesh> retained;
    MaterialHandle material = 0;
    math::mat4 model{};
    math::vec4 tint{};
    [[nodiscard]] bool drawTransactionActive() const noexcept { return transactionActive; }
    bool tryDrawMesh(std::shared_ptr<const vk::Mesh> mesh, MaterialHandle handle,
                     const math::mat4& transform, const math::vec4& color) {
        ++calls;
        if (!allow) return false;
        retained = std::move(mesh); material = handle; model = transform; tint = color;
        return true;
    }
};
#include "mesh_lod_submission_methods.inc"
}

namespace {
using namespace mgfx;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void arm(MeshLodAcceptance& state, vk::FrameLoop& loop) {
    check(state.commitOnSubmit(loop), "submit callback not admitted");
}
void run() {
    MeshLodAcceptance state(1);
    Drawable draw;
    math::mat4 model{}; model.values[5] = 7.0f;
    math::vec4 tint{{0.1f, 0.2f, 0.3f, 0.4f}};
    constexpr MaterialHandle material = 42;
    MeshLodGroup empty;
    std::weak_ptr<const vk::Mesh> selectedOwner;
    {
        MeshLodGroup group{{{std::make_shared<vk::Mesh>(vk::Mesh{0})},
                            {std::make_shared<vk::Mesh>(vk::Mesh{1})}}};
        selectedOwner = group.data[1].mesh;
        {
            vk::FrameLoop loop; arm(state, loop);
            check(!drawMeshLodLevel(draw, empty, state, 0, 0, material, model, tint) && draw.calls == 0,
                  "empty level was admitted");
            check(!drawMeshLodLevel(draw, group, state, 0, group.levelCount(), material, model, tint) &&
                  !drawMeshLodLevel(draw, group, state, 0, std::numeric_limits<std::size_t>::max(),
                                    material, model, tint) && draw.calls == 0,
                  "invalid level was admitted");
            const auto chosen = drawMeshLodLevel(draw, group, state, 0, 1, material, model, tint);
            check(chosen == 1 && draw.calls == 1 && draw.retained == group.data[1].mesh &&
                  draw.material == material && draw.model == model && draw.tint == tint,
                  "selected draw did not preserve level and arguments");
            check(!state.accepted(0), "draw published level before submit");
            loop.settle(true);
            check(state.accepted(0) == 1, "accepted draw did not propose selected level");
        }
        {
            vk::FrameLoop loop; arm(state, loop);
            draw.retained.reset();
            draw.calls = 0;
            draw.transactionActive = true;
            check(!drawMeshLodLevel(draw, group, state, 0, 0, material, model, tint) &&
                  draw.calls == 0 && !draw.retained,
                  "transaction admitted or retained geometry");
            draw.transactionActive = false;
            loop.settle(true);
            check(state.accepted(0) == 1, "transaction refusal changed proposal");
        }
        {
            vk::FrameLoop loop; arm(state, loop);
            draw.allow = false;
            check(!drawMeshLodLevel(draw, group, state, 0, 0, material, model, tint),
                  "rejected draw was admitted");
            loop.settle(true);
            check(state.accepted(0) == 1, "rejected draw changed proposal");
        }
        {
            vk::FrameLoop loop; arm(state, loop);
            draw.allow = true;
            check(drawMeshLodLevel(draw, group, state, 0, 0, material, model, tint) == 0,
                  "partial recording draw failed");
            draw.allow = false;
            check(!drawMeshLodLevel(draw, group, state, 0, 1, material, model, tint),
                  "partial recording refusal was admitted");
            loop.settle(false);
            check(state.accepted(0) == 1, "rejected submission changed accepted level");
        }
        {
            // An empty accepted frame reveals whether false settlement restored proposals.
            vk::FrameLoop loop; arm(state, loop);
            loop.settle(true);
            check(state.accepted(0) == 1, "rejected submission left stale proposal");
        }
        {
            vk::FrameLoop loop; arm(state, loop);
            draw.allow = true;
            check(drawMeshLodLevel(draw, group, state, 0, 0, material, model, tint) == 0,
                  "accepted partial recording draw failed");
            draw.allow = false;
            check(!drawMeshLodLevel(draw, group, state, 0, 1, material, model, tint),
                  "accepted partial recording refusal was admitted");
            loop.settle(true);
            check(state.accepted(0) == 0, "accepted partial recording did not publish draw");
        }
        {
            vk::FrameLoop loop; arm(state, loop);
            draw.allow = true;
            check(drawMeshLodLevel(draw, group, state, 0, 1, material, model, tint) == 1,
                  "baseline restoration draw failed");
            loop.settle(true);
            check(state.accepted(0) == 1, "baseline restoration failed");
        }
        {
            // Make the false callback observable even though registration normally precedes draws.
            state.propose(0, 0);
            vk::FrameLoop full; full.capacity = false;
            check(!state.commitOnSubmit(full) && full.rejectedCallbacks == 1 && !full.callback,
                  "capacity refusal did not synchronously settle false");
            vk::FrameLoop next; arm(state, next); next.settle(true);
            check(state.accepted(0) == 1, "capacity refusal did not roll back proposal");
        }
        {
            vk::FrameLoop loop; arm(state, loop);
            check(drawMeshLodLevel(draw, group, state, 12, 1, material, model, tint) == 1,
                  "untracked placement failed to draw");
            loop.settle(true);
            check(state.accepted(0) == 1 && !state.accepted(12),
                  "untracked placement changed acceptance state");
        }
    }
    check(!selectedOwner.expired() && draw.retained == selectedOwner.lock(),
          "draw sink did not retain selected mesh owner");
    draw.retained.reset();
    check(selectedOwner.expired(), "selected mesh owner did not release");
}
}

int main() {
    try { run(); std::cout << "mesh LOD submission passed\n"; }
    catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}

#include <array>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <initializer_list>
#include <memory>
#include <new>
#include <stdexcept>
#include <vector>

#include "render/OptionalScenePublication.h"

namespace {
void require(bool condition, const char* message) {
    // Assertion failure must not be swallowed by the content fallback policy.
    if (!condition) { std::fprintf(stderr, "%s\n", message); std::abort(); }
}

struct Handle {
    explicit Handle(unsigned value) : id(value) { ++live; ++created[id]; }
    ~Handle() { --live; ++destroyed[id]; }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    unsigned id;
    static inline unsigned live = 0;
    static inline std::array<unsigned, 4> created{};
    static inline std::array<unsigned, 4> destroyed{};
};

enum class Failure { None, Content, Allocation, Vulkan };
enum class Stage : unsigned { Primary = 1, BuildDetail = 2, Detail = 3 };

void verify(Failure failure, Stage failAt, std::initializer_list<Stage> expectedCalls,
            bool emptyDetail = false, bool deferred = true) {
    using namespace mdojo;
    require(Handle::live == 0, "previous case retained a resource owner");
    Handle::created = {};
    Handle::destroyed = {};
    mgfx::scene::Scene primary;
    primary.objects.emplace_back().name = "primary";
    std::vector<Stage> calls;
    const Handle* primaryIdentity = nullptr;
    std::exception_ptr injectedFailure;
    bool allocationEscaped = false;
    bool vulkanEscaped = false;
    const auto injectFailure = [&](Stage stage) {
        if (stage != failAt || failure == Failure::None) return;
        try {
            if (failure == Failure::Content) throw std::runtime_error("injected content rejection");
            if (failure == Failure::Allocation) throw std::bad_alloc();
            throw mgfx::vk::VulkanError("injected device loss", VK_ERROR_DEVICE_LOST);
        } catch (...) {
            injectedFailure = std::current_exception();
            throw;
        }
    };
    const auto makeDetail = [&] {
        mgfx::scene::Scene detail;
        if (!emptyDetail) detail.objects.emplace_back().name = "detail";
        return detail;
    };
    const auto buildDetail = [&] {
        calls.push_back(Stage::BuildDetail);
        require(primaryIdentity && Handle::live == 1,
                "detail generation must borrow an already accepted primary lifetime");
        injectFailure(Stage::BuildDetail);
        return makeDetail();
    };
    const auto adopt = [&](mgfx::scene::Scene scene) {
        require(scene.objects.size() == 1, "empty detail must not reach adoption");
        const Stage stage = scene.objects.front().name == "primary" ? Stage::Primary : Stage::Detail;
        calls.push_back(stage);
        injectFailure(stage);
        auto owner = std::make_unique<Handle>(static_cast<unsigned>(stage));
        if (stage == Stage::Primary) primaryIdentity = owner.get();
        return owner;
    };
    try {
        auto result = deferred
            ? prepareOptionalScenePublication(std::move(primary), buildDetail,
                "test primary", "test detail", adopt)
            : prepareOptionalScenePublication(std::move(primary), makeDetail(),
                "test primary", "test detail", adopt);
        require(failure != Failure::Allocation && failure != Failure::Vulkan,
                "allocation/native failures must escape the publication transaction");
        const bool acceptedPrimary = !(failure == Failure::Content && failAt == Stage::Primary);
        const bool acceptedDetail = acceptedPrimary && !emptyDetail &&
            !(failure == Failure::Content &&
              (failAt == Stage::BuildDetail || failAt == Stage::Detail));
        require(result.primary.has_value() == acceptedPrimary, "wrong primary publication");
        require(result.detail.has_value() == acceptedDetail, "wrong dependent detail publication");
        if (acceptedPrimary) require(result.primary->get() == primaryIdentity, "primary identity changed");
        if (acceptedDetail) require((*result.detail)->id == static_cast<unsigned>(Stage::Detail),
                                    "detail identity changed");
        require(Handle::live == unsigned(acceptedPrimary) + unsigned(acceptedDetail),
                "returned publication lost its move-only resource owner");
    } catch (const std::bad_alloc&) {
        require(std::current_exception() == injectedFailure, "allocation exception was replaced");
        allocationEscaped = true;
    } catch (const mgfx::vk::VulkanError& error) {
        require(std::current_exception() == injectedFailure, "native exception was replaced");
        vulkanEscaped = error.result() == VK_ERROR_DEVICE_LOST;
    }
    require(allocationEscaped == (failure == Failure::Allocation), "allocation failure classification changed");
    require(vulkanEscaped == (failure == Failure::Vulkan), "native failure identity changed");
    require(Handle::live == 0, "failed or retired publication leaked a resource owner");
    require(Handle::created == Handle::destroyed, "each accepted owner must retire exactly once");
    require(Handle::created[1] <= 1 && Handle::created[3] <= 1,
            "publication created duplicate resource owners");
    require(calls == std::vector<Stage>(expectedCalls),
            "primary adoption, detail generation and detail adoption order/count changed");
}
} // namespace

int main() {
    using enum Stage;
    for (bool deferred : {false, true}) {
        const auto full = deferred ? std::initializer_list<Stage>{Primary, BuildDetail, Detail}
                                   : std::initializer_list<Stage>{Primary, Detail};
        const auto empty = deferred ? std::initializer_list<Stage>{Primary, BuildDetail}
                                    : std::initializer_list<Stage>{Primary};
        verify(Failure::None, Primary, full, false, deferred);
        verify(Failure::None, Primary, empty, true, deferred);
        for (Failure failure : {Failure::Content, Failure::Allocation, Failure::Vulkan}) {
            verify(failure, Primary, {Primary}, false, deferred);
            verify(failure, Detail, full, false, deferred);
            if (deferred) verify(failure, BuildDetail, {Primary, BuildDetail});
        }
    }
    std::puts("optional scene publication contract ok (19 cases)");
}

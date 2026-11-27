#pragma once

#include <optional>
#include <type_traits>
#include <utility>

#include "mgfx/scene/Scene.h"
#include "render/OptionalContent.h"

namespace mdojo {

template <typename Handle>
struct OptionalScenePublication {
    std::optional<Handle> primary;
    std::optional<Handle> detail;
};

// A detail layer is useful only with its parent. Keep both handles private until
// their bounded adoption sequence finishes; native failures still escape to the
// generation owner. The callback makes this ownership policy testable without GPU IO.
// buildDetail runs once after primary adoption succeeds, and never on rejection.
template <typename BuildDetail, typename Adopt>
    requires std::is_invocable_r_v<mgfx::scene::Scene, BuildDetail&>
auto prepareOptionalScenePublication(mgfx::scene::Scene primary,
                                     BuildDetail&& buildDetail,
                                     const char* primaryLabel, const char* detailLabel,
                                     Adopt&& adopt) {
    using Handle = std::invoke_result_t<Adopt&, mgfx::scene::Scene>;
    OptionalScenePublication<Handle> result;
    result.primary = buildOptionalContent(primaryLabel, "continuing with deck fallback", [&] {
        return adopt(std::move(primary));
    });
    if (result.primary) {
        // Defer CPU detail work as well as adoption. A recoverable generation
        // failure belongs to this layer and must not withdraw the primary.
        auto detail = buildOptionalContent(detailLabel, "continuing with primary scene only", [&] {
            return buildDetail();
        });
        if (detail && !detail->objects.empty()) {
            result.detail = buildOptionalContent(detailLabel, "continuing with primary scene only", [&] {
                return adopt(std::move(*detail));
            });
        }
    }
    return result;
}

// Already-generated layers retain the same ownership/publication policy.
template <typename Adopt>
auto prepareOptionalScenePublication(mgfx::scene::Scene primary,
                                     mgfx::scene::Scene detail,
                                     const char* primaryLabel, const char* detailLabel,
                                     Adopt&& adopt) {
    return prepareOptionalScenePublication(std::move(primary),
        [&] { return std::move(detail); }, primaryLabel, detailLabel,
        std::forward<Adopt>(adopt));
}

} // namespace mdojo

#pragma once

#include <cstdio>
#include <exception>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

#include "mgfx/vk/Common.h"

namespace mdojo {

// Optional content errors can fall back; native and allocation failures belong
// to the enclosing presentation generation, which owns recovery policy.
template <typename Build>
std::optional<std::invoke_result_t<Build>> buildOptionalContent(
    const char* label, const char* fallback, Build&& build) {
    try {
        return std::forward<Build>(build)();
    } catch (const std::bad_alloc&) {
        throw;
    } catch (const mgfx::vk::VulkanError&) {
        throw;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "[mdojoxr] %s preparation/adoption failed; %s: %s\n",
                     label, fallback, error.what());
    } catch (...) {
        std::fprintf(stderr, "[mdojoxr] %s preparation/adoption failed; %s\n", label, fallback);
    }
    return std::nullopt;
}

} // namespace mdojo

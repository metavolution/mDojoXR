#pragma once

#include <cstddef>

#include "mgfx/scene/TextureDecode.h"

namespace mgfx::scene_adopt {

class AdoptionJobWindow;

// Byte reservations belong to the job window and are released on retirement.
class TexturePreparationWindow {
    friend class AdoptionJobWindow;

    TexturePreparationWindow(std::size_t decodedLimit, std::size_t workspaceLimit) noexcept
        : m_decodedLimit(decodedLimit), m_workspaceLimit(workspaceLimit) {}

    void validate(std::size_t decoded, std::size_t workspace) const {
        if (decoded > m_decodedLimit || workspace > m_workspaceLimit)
            throw scene::TextureDecodeCapacityError("texture exceeds concurrent preparation budget");
    }

    bool canFit(std::size_t decoded, std::size_t workspace) const noexcept {
        return decoded <= m_decodedLimit - m_decoded &&
               workspace <= m_workspaceLimit - m_workspace;
    }

    void reserve(std::size_t decoded, std::size_t workspace) noexcept {
        m_decoded += decoded;
        m_workspace += workspace;
    }

    void release(std::size_t decoded, std::size_t workspace) noexcept {
        m_decoded -= decoded;
        m_workspace -= workspace;
    }

    std::size_t m_decodedLimit, m_workspaceLimit;
    std::size_t m_decoded = 0, m_workspace = 0;
};

} // namespace mgfx::scene_adopt

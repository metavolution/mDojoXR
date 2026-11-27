#pragma once
//
// mgfx/scene/JointMatrixArena.h — stable, reclaimable CPU joint-palette storage.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// The mesh shaders address one global per-frame joint SSBO by integer offset.
// An adopted scene therefore needs a stable contiguous range for as long as
// its SceneHandle is alive, but that range must become reusable when the scene
// generation is retired.
//
// JointMatrixArena is deliberately CPU-only:
//   * allocate() copies one scene's matrices into a stable range;
//   * JointPaletteLease owns that range and returns it on destruction;
//   * release coalesces adjacent holes and trims free tail space;
//   * Engine snapshots [0, highWater) into the current frame's SSBO.
//
// This keeps GPU offsets stable without making scene replacement consume a
// monotonically growing global vector.  The arena is owner-thread state, just
// like Engine's other scene-publication structures; it intentionally contains
// no Vulkan objects and may outlive Engine long enough for a late SceneHandle
// destructor to release its lease safely.
// ───────────────────────────────────────────────────────────────────────────

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "mgfx/math/Types.h"

namespace mgfx::scene {

class JointMatrixArena;

class JointPaletteLease {
public:
    JointPaletteLease() = default;
    ~JointPaletteLease() { reset(); }

    JointPaletteLease(const JointPaletteLease&) = delete;
    JointPaletteLease& operator=(const JointPaletteLease&) = delete;

    JointPaletteLease(JointPaletteLease&& other) noexcept
        : m_owner(std::move(other.m_owner)), m_offset(other.m_offset), m_count(other.m_count) {
        other.m_offset = 0;
        other.m_count = 0;
    }

    JointPaletteLease& operator=(JointPaletteLease&& other) noexcept {
        if (this != &other) {
            reset();
            m_owner = std::move(other.m_owner);
            m_offset = other.m_offset;
            m_count = other.m_count;
            other.m_offset = 0;
            other.m_count = 0;
        }
        return *this;
    }

    [[nodiscard]] std::uint32_t offset() const noexcept { return m_offset; }
    [[nodiscard]] std::uint32_t count() const noexcept { return m_count; }
    [[nodiscard]] explicit operator bool() const noexcept { return m_owner != nullptr; }

    void reset() noexcept;

private:
    friend class JointMatrixArena;
    JointPaletteLease(std::shared_ptr<JointMatrixArena> owner,
                      std::uint32_t offset,
                      std::uint32_t count) noexcept
        : m_owner(std::move(owner)), m_offset(offset), m_count(count) {}

    std::shared_ptr<JointMatrixArena> m_owner;
    std::uint32_t m_offset = 0;
    std::uint32_t m_count = 0;
};

class JointMatrixArena final : public std::enable_shared_from_this<JointMatrixArena> {
public:
    JointMatrixArena(std::uint32_t capacityMatrices, std::uint32_t maxLivePalettes)
        : m_capacity(capacityMatrices), m_maxLivePalettes(maxLivePalettes) {
        if (m_capacity == 0) {
            throw std::invalid_argument("JointMatrixArena capacity must be non-zero");
        }
        if (m_maxLivePalettes == 0) {
            throw std::invalid_argument("JointMatrixArena maxLivePalettes must be non-zero");
        }
        // release() is noexcept. Reserving the maximum number of possible hole
        // records up front guarantees that returning a live lease never needs
        // to allocate memory while a destructor is unwinding.
        m_free.reserve(m_maxLivePalettes);
    }

    // Non-empty input borrowed from this arena is rejected. Copy it to external
    // storage first if a palette needs to be cloned.
    [[nodiscard]] JointPaletteLease allocate(std::span<const math::mat4> matrices) {
        if (matrices.empty()) return {};
        // Compare exact element addresses: ordering unrelated pointers alone
        // cannot prove that an external input belongs to this storage.
        const auto source = std::lower_bound(
            m_matrices.begin(), m_matrices.end(), matrices.data(),
            [](const math::mat4& matrix, const math::mat4* address) {
                return std::less<const math::mat4*>{}(std::addressof(matrix), address);
            });
        if (source != m_matrices.end() && std::addressof(*source) == matrices.data()) {
            throw std::invalid_argument("JointMatrixArena allocation input aliases arena storage");
        }
        if (matrices.size() > std::numeric_limits<std::uint32_t>::max()) {
            throw std::overflow_error("JointMatrixArena palette exceeds 32-bit range");
        }
        if (m_livePalettes >= m_maxLivePalettes) {
            throw std::runtime_error("JointMatrixArena live-palette capacity exceeded");
        }

        const auto count = static_cast<std::uint32_t>(matrices.size());
        if (count > m_capacity) {
            throw std::runtime_error("JointMatrixArena palette exceeds matrix capacity");
        }

        validateMatrices(matrices);
        // Acquire the lease owner before changing arena state: an arena without
        // shared ownership must fail without consuming a range.
        auto owner = shared_from_this();

        // First-fit is intentionally simple. The expected allocation count is
        // tiny (scene generations, not individual meshes), and deterministic
        // reuse is easier to inspect than a more elaborate allocator.
        for (std::size_t i = 0; i < m_free.size(); ++i) {
            auto& hole = m_free[i];
            if (hole.count < count) continue;

            const std::uint32_t offset = hole.offset;
            std::copy(matrices.begin(), matrices.end(), m_matrices.begin() + offset);
            if (hole.count == count) {
                m_free.erase(m_free.begin() + static_cast<std::ptrdiff_t>(i));
            } else {
                hole.offset += count;
                hole.count -= count;
            }
            ++m_livePalettes;
            ++m_revision;
            return JointPaletteLease(std::move(owner), offset, count);
        }

        if (m_matrices.size() > static_cast<std::size_t>(m_capacity - count)) {
            throw std::runtime_error("JointMatrixArena matrix capacity exceeded");
        }

        const std::uint32_t offset = static_cast<std::uint32_t>(m_matrices.size());
        m_matrices.insert(m_matrices.end(), matrices.begin(), matrices.end());
        ++m_livePalettes;
        ++m_revision;
        return JointPaletteLease(std::move(owner), offset, count);
    }

    // Valid source views may overlap the destination, including arena views.
    void update(const JointPaletteLease& palette, std::span<const math::mat4> matrices) {
        // Numeric offsets alone do not prove ownership: different arenas or
        // reused ranges can share them. A live lease authorizes this reservation.
        if (palette.m_owner.get() != this) {
            throw std::invalid_argument("joint update requires a lease from this arena");
        }
        update(palette.m_offset, palette.m_count, matrices);
    }

    // Low-level path for a caller-validated reservation; use the lease overload
    // for scene updates.
    void update(std::uint32_t offset, std::uint32_t reservedCount,
                std::span<const math::mat4> matrices) {
        if (matrices.size() > reservedCount) {
            throw std::invalid_argument("joint update exceeds SceneHandle palette reservation");
        }
        const std::size_t begin = offset;
        if (begin > m_matrices.size() || matrices.size() > m_matrices.size() - begin) {
            throw std::out_of_range("joint update targets a retired or invalid palette range");
        }
        if (matrices.empty()) return;
        const std::size_t byteCount = matrices.size_bytes();
        if (std::memcmp(&m_matrices[begin], matrices.data(), byteCount) != 0) {
            // Validate the whole prefix before copying any of it so a bad
            // element leaves both the palette and its revision unchanged.
            validateMatrices(matrices);
            auto destination = m_matrices.begin() + begin;
            // Copy from the far end when shifting a view towards higher indices;
            // the unread source survives without a temporary matrix buffer.
            if (std::less<const math::mat4*>{}(matrices.data(), &*destination)) {
                std::copy_backward(matrices.begin(), matrices.end(), destination + matrices.size());
            } else {
                std::copy(matrices.begin(), matrices.end(), destination);
            }
            ++m_revision;
        }
    }

    // Borrowed view: size-changing allocation or release, and destruction,
    // can invalidate it. Updates and hole reuse can change its contents.
    // Callers must only use views that remain valid.
    [[nodiscard]] std::span<const math::mat4> matrices() const noexcept {
        return m_matrices;
    }
    [[nodiscard]] std::uint32_t capacity() const noexcept { return m_capacity; }
    [[nodiscard]] std::uint32_t livePalettes() const noexcept { return m_livePalettes; }
    [[nodiscard]] std::uint64_t revision() const noexcept { return m_revision; }

private:
    friend class JointPaletteLease;

    static void validateMatrices(std::span<const math::mat4> matrices) {
        for (const auto& matrix : matrices) {
            for (int column = 0; column < 4; ++column) {
                for (int row = 0; row < 4; ++row) {
                    if (!std::isfinite(matrix[column][row])) {
                        throw std::invalid_argument("joint matrices must contain only finite values");
                    }
                }
            }
        }
    }

    struct Range {
        std::uint32_t offset = 0;
        std::uint32_t count = 0;
        [[nodiscard]] std::uint32_t end() const noexcept { return offset + count; }
    };

    void release(std::uint32_t offset, std::uint32_t count) noexcept {
        if (count == 0 || m_livePalettes == 0) return;
        --m_livePalettes;

        const std::uint32_t highWater = static_cast<std::uint32_t>(m_matrices.size());
        if (offset <= highWater && count <= highWater - offset && offset + count == highWater) {
            m_matrices.resize(offset);
            ++m_revision;

            // Repeatedly absorb a free block that now touches the tail. This
            // lets generation A/B replacement converge back to the true live
            // high-water mark instead of retaining a historical peak forever.
            bool collapsed = true;
            while (collapsed) {
                collapsed = false;
                const auto tail = static_cast<std::uint32_t>(m_matrices.size());
                for (std::size_t i = 0; i < m_free.size(); ++i) {
                    if (m_free[i].end() != tail) continue;
                    m_matrices.resize(m_free[i].offset);
                    m_free.erase(m_free.begin() + static_cast<std::ptrdiff_t>(i));
                    collapsed = true;
                    break;
                }
            }
            return;
        }

        auto pos = std::lower_bound(
            m_free.begin(), m_free.end(), offset,
            [](const Range& range, std::uint32_t value) { return range.offset < value; });

        // Merge with predecessor and/or successor where possible. Because the
        // vector was reserved to maxLivePalettes in the constructor, the lone
        // insertion case below cannot allocate while releasing a valid lease.
        if (pos != m_free.begin()) {
            auto prev = pos - 1;
            if (prev->end() == offset) {
                prev->count += count;
                if (pos != m_free.end() && prev->end() == pos->offset) {
                    prev->count += pos->count;
                    m_free.erase(pos);
                }
                return;
            }
        }
        if (pos != m_free.end() && offset + count == pos->offset) {
            pos->offset = offset;
            pos->count += count;
            return;
        }

        m_free.insert(pos, Range{offset, count});
    }

    std::uint32_t m_capacity = 0;
    std::uint32_t m_maxLivePalettes = 0;
    std::uint32_t m_livePalettes = 0;
    std::uint64_t m_revision = 1;
    std::vector<math::mat4> m_matrices;
    std::vector<Range> m_free;
};

inline void JointPaletteLease::reset() noexcept {
    if (m_owner) {
        m_owner->release(m_offset, m_count);
        m_owner.reset();
    }
    m_offset = 0;
    m_count = 0;
}

} // namespace mgfx::scene

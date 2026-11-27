#pragma once
#include "mgfx/core/Sha256.h"
#include "mgfx/procedural2A/Types.h"
#include <bit>
#include <cmath>

namespace mgfx::proc2a {
// Canonical v1: length-prefixed UTF-8, little-endian fixed-width integers,
// IEEE binary32/64, negative zero normalized. No native struct/padding bytes.
class Canonical {
    core::Sha256 hash;
public:
    explicit Canonical(std::string_view domain) { text(domain); u32(1); }
    void u8(std::uint8_t n) { hash.update(&n,1); }
    void u32(std::uint32_t n) { for(unsigned i=0;i<4;++i)u8(n>>(i*8)); }
    void u64(std::uint64_t n) { for(unsigned i=0;i<8;++i)u8(n>>(i*8)); }
    void text(std::string_view s) { u64(s.size()); hash.update(reinterpret_cast<const std::uint8_t*>(s.data()),s.size()); }
    void number(float n) { if(!std::isfinite(n))fail(ErrorCode::Geometry,"nonfinite canonical float");u32(std::bit_cast<std::uint32_t>(n==0?0.f:n)); }
    void number(double n) { if(!std::isfinite(n))fail(ErrorCode::Geometry,"nonfinite canonical double");u64(std::bit_cast<std::uint64_t>(n==0?0.0:n)); }
    template<glm::length_t N,class T,glm::qualifier Q> void vector(const glm::vec<N,T,Q>&v) { for(glm::length_t i=0;i<N;++i)number(v[i]); }
    void matrix(const mat4&m) { for(unsigned c=0;c<4;++c)vector(m[c]); }
    void box(const Box&b) { vector(b.min);vector(b.max); }
    std::string finish() {
        constexpr char hex[]="0123456789abcdef";auto digest=hash.finish();std::string result;result.reserve(64);
        for(auto v:digest){result.push_back(hex[v>>4]);result.push_back(hex[v&15]);}return result;
    }
};
} // namespace mgfx::proc2a

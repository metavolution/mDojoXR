#pragma once

#include "mgfx/procedural2A/Geometry.h"

namespace mgfx::proc2a::detail {

// Staged meshes are finalized by finish() or a final scaled append before their
// bounds are consumed. Transform each piece with the public operation, but
// avoid rescanning all previously staged indices for every piece.
// Only use with distinct, internally generated valid mesh sources. Target bounds
// are intentionally unavailable until the caller finishes the complete mesh.
class MeshStaging {
public:
    void appendPiece(Mesh& target, const Mesh& source, const mat4& transform=mat4(1)) {
        if(target.vertices.size()+source.vertices.size()>1'000'000 ||
           target.indices.size()+source.indices.size()>3'000'000)
            fail(ErrorCode::Budget,"mesh capacity");

        scratch_.vertices.clear();
        scratch_.indices.clear();
        append(scratch_,source,transform);

        const auto base=static_cast<std::uint32_t>(target.vertices.size());
        target.vertices.insert(target.vertices.end(),scratch_.vertices.begin(),scratch_.vertices.end());
        for(const auto index:scratch_.indices)target.indices.push_back(base+index);
    }

private:
    Mesh scratch_;
};

} // namespace mgfx::proc2a::detail

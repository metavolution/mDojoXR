#include <cmath>
#include <iostream>

#include "render/DojoHexFloor.h"

// The isolated CPU contract does not link the encoded-image decoder. Generated
// coverage uses its ordinary owning byte-buffer ABI, whose deleter is delete[].
void mgfx::scene::DecodedImage::Deleter::operator()(std::uint8_t* p) const noexcept {
    delete[] p;
}

int main() {
    using namespace mdojo;
    const auto fail = [](const char* message) { std::cerr << message << '\n'; return 1; };
    const HexFloorParams params;
    const detail::HexGlowCoverage coverage(params.glowRadiusFrac, params.glowWidth / params.hexRadius);
    if (coverage.covered(0, 0)) return fail("tile centre must remain clear");
    // Midpoint of the upper horizontal edge of the origin-centred ring.
    if (!coverage.covered(0, params.glowRadiusFrac * 0.5f))
        return fail("original ring edge must remain covered");
    for (int y = -24; y <= 24; ++y) {
        for (int x = -24; x <= 24; ++x) {
            const float u = x * 0.0317f, v = y * 0.0271f;
            if (coverage.covered(u, v) != coverage.covered(u + 2, v - 3))
                return fail("mask must repeat without lattice seams");
        }
    }
    const auto scene = buildDojoHexGlowScene(params);
    if (scene.meshes.size() != 1 || scene.meshes[0].vertices.size() != 4 ||
        scene.meshes[0].indices.size() != 6 || scene.textures.size() != 1)
        return fail("glow must use one textured two-triangle plane");
    const auto floor = buildDojoHexFloorScene(params);
    for (unsigned i = 0; i < 4; ++i) {
        const auto& vertex = scene.meshes[0].vertices[i];
        if (vertex.uv != floor.meshes[0].vertices[i].uv || vertex.position.y != params.glowLift)
            return fail("glow must preserve physical deck UVs and lift");
    }
    const auto& material = scene.materials[0];
    if (!material.unlit || material.alphaMode != mgfx::scene::AlphaMode::Blend ||
        material.baseColor != 0 || material.baseColorFactor != params.glowColor)
        return fail("glow must blend fractional coverage with original HDR tint");
    const auto& texture = scene.textures[0];
    const auto& payload = *texture.preparedPayload;
    if (!mgfx::scene::validateTexturePayload(payload).ok || payload.mipLevels() != 11 ||
        texture.wrapU != mgfx::scene::TextureSource::Wrap::Repeat ||
        texture.wrapV != mgfx::scene::TextureSource::Wrap::Repeat ||
        texture.min != mgfx::scene::TextureSource::Filter::Linear)
        return fail("full repeatable filtered mip payload required");
    double referenceMean = 0;
    for (const auto& mip : payload.mips()) {
        double alphaSum = 0;
        unsigned fractional = 0;
        for (std::size_t i = mip.offset; i < mip.offset + mip.size; i += 4) {
            const auto bytes = payload.bytes();
            if (bytes[i] != 255 || bytes[i+1] != 255 || bytes[i+2] != 255)
                return fail("white RGB must survive mips to prevent dark fringes");
            alphaSum += bytes[i+3];
            fractional += bytes[i+3] > 0 && bytes[i+3] < 255;
        }
        const double mean = alphaSum / (255.0 * mip.width * mip.height);
        if (mip.level == 0) {
            referenceMean = mean;
            if (fractional < 100 || mean < 0.05 || mean > 0.3)
                return fail("base mask must contain antialiased, bounded ring coverage");
        } else if (std::abs(mean - referenceMean) > 0.008) {
            return fail("mip chain must conserve average line coverage");
        }
    }
    if (payload.mips().back().width != 1 || payload.mips().back().height != 1)
        return fail("distant pattern must converge to a 1x1 coverage average");
    std::cout << "Hex glow mipmap contract passed; mean coverage=" << referenceMean << '\n';
}

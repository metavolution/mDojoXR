#include <cmath>
#include <cstdio>
#include <limits>

#include <glm/gtc/matrix_transform.hpp>

#include "render/DojoSceneLayout.h"

namespace {

bool near(float a, float b, float eps = 1.0e-4f) {
    return std::fabs(a - b) <= eps;
}

bool nearVec3(const glm::vec3& a, const glm::vec3& b, float eps = 1.0e-4f) {
    return near(a.x, b.x, eps) && near(a.y, b.y, eps) && near(a.z, b.z, eps);
}

bool fail(const char* msg) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    return false;
}

glm::vec3 translationOf(const glm::mat4& m) {
    return glm::vec3(m[3]);
}

float columnLength(const glm::mat4& m, int column) {
    return glm::length(glm::vec3(m[column]));
}

bool checkRoomPlacement() {
    const glm::mat4 room = mdojo::dojoRoomPlacement();

    // Room lifts to the documented floor height and applies no other
    // translation (X/Z stay at the origin).
    if (!nearVec3(translationOf(room), glm::vec3(0.0f, 2.24f, 0.0f))) {
        return fail("room placement translation mismatch");
    }
    // A pure translate+rotate carries unit-length basis columns; catches an
    // accidental scale creeping into the placement transform.
    if (!near(columnLength(room, 0), 1.0f) ||
        !near(columnLength(room, 1), 1.0f) ||
        !near(columnLength(room, 2), 1.0f)) {
        return fail("room placement should not scale");
    }
    // pi-radians about Y: X and Z basis axes both flip sign, Y axis is
    // untouched.
    if (!nearVec3(glm::vec3(room[0]), glm::vec3(-1.0f, 0.0f, 0.0f))) {
        return fail("room placement X axis not rotated 180 degrees about Y");
    }
    if (!nearVec3(glm::vec3(room[1]), glm::vec3(0.0f, 1.0f, 0.0f))) {
        return fail("room placement Y axis should be unrotated");
    }
    if (!nearVec3(glm::vec3(room[2]), glm::vec3(0.0f, 0.0f, -1.0f))) {
        return fail("room placement Z axis not rotated 180 degrees about Y");
    }
    return true;
}

bool checkRoomEnvelopeSelection() {
    const mdojo::DojoRoomEnvelope defaultRoom =
        mdojo::dojoRoomEnvelope(mdojo::kDojoRoom01AssetPath);
    if (!near(defaultRoom.halfX, 7.5f) || !near(defaultRoom.halfZ, 11.0f) ||
        !near(defaultRoom.ceilingY, mdojo::kDojoDeckY + 4.2f)) {
        return fail("declared room01 asset must keep its measured envelope");
    }
    const auto copiedRoom = mdojo::dojoRoomEnvelope(mdojo::kDojoRoom01sAssetPath);
    if (!near(copiedRoom.halfX, defaultRoom.halfX) ||
        !near(copiedRoom.halfZ, defaultRoom.halfZ) ||
        !near(copiedRoom.floorY, defaultRoom.floorY) ||
        !near(copiedRoom.ceilingY, defaultRoom.ceilingY) ||
        !near(copiedRoom.forwardZ, defaultRoom.forwardZ) ||
        mdojo::dojoRoomIsDefaultRoom01(mdojo::kDojoRoom01sAssetPath)) {
        return fail("Room 01s must share initial layout while retaining distinct identity");
    }
    for (const auto path : {"assets/gltf/room01s-complete.glb",
                            "/private/runtime/assets/gltf/room01s-complete.glb"}) {
        if (mdojo::dojoBuiltinRoomIdentity(path) != "room01s")
            return fail("Room 01s product/private path classification mismatch");
    }
    for (const auto path : {"room01s-complete.glb", "other/room01s-complete.glb",
                            "notassets/gltf/room01s-complete.glb",
                            "assets/gltf/room01s-complete-copy.glb"}) {
        if (!mdojo::dojoBuiltinRoomIdentity(path).empty())
            return fail("lookalike path cannot claim built-in room identity");
    }

    // A name containing "room01" is not room01 identity. It must use the
    // generic envelope rather than borrowing placement facts for another GLB.
    const mdojo::DojoRoomEnvelope lookalike =
        mdojo::dojoRoomEnvelope("assets/gltf/room01-complete-copy.glb");
    if (!near(lookalike.halfX, 7.0f) || !near(lookalike.halfZ, 10.0f) ||
        !near(lookalike.ceilingY, mdojo::kDojoDeckY + 4.0f)) {
        return fail("lookalike room path must use the generic envelope");
    }

    const mdojo::DojoRoomEnvelope procedural = mdojo::dojoRoomEnvelope("");
    if (!near(procedural.halfX, 6.0f) || !near(procedural.halfZ, 9.0f) ||
        !near(procedural.ceilingY, mdojo::kDojoDeckY + 4.6f)) {
        return fail("procedural room must keep its dedicated envelope");
    }
    return true;
}

bool checkSaberBladeAxis() {
    const glm::vec3 axis = mdojo::dojoSaberModelBladeAxis();
    if (!near(glm::length(axis), 1.0f)) {
        return fail("saber blade axis is not unit length");
    }
    // Guards the measured constant itself against an un-renormalized edit:
    // the raw (0.429, 0.741, -0.513) source value is already near-unit
    // length, so a silent normalization drop would still read close to 1.0
    // in the check above but drift here.
    const glm::vec3 raw(0.429f, 0.741f, -0.513f);
    if (!nearVec3(axis, glm::normalize(raw), 1.0e-3f)) {
        return fail("saber blade axis does not match the documented measured value");
    }
    return true;
}

bool checkSaberHandleFitFallback() {
    mdojo::LoadedAsset invalid;
    invalid.valid = false;
    invalid.summary.hasBounds = true;
    const glm::mat4 fitInvalid = mdojo::dojoSaberHandleFit(invalid);
    if (fitInvalid != glm::mat4(1.0f)) {
        return fail("invalid asset should fall back to identity handle fit");
    }

    mdojo::LoadedAsset noBounds;
    noBounds.valid = true;
    noBounds.summary.hasBounds = false;
    const glm::mat4 fitNoBounds = mdojo::dojoSaberHandleFit(noBounds);
    if (fitNoBounds != glm::mat4(1.0f)) {
        return fail("bounds-less asset should fall back to identity handle fit");
    }
    return true;
}

bool checkSaberHandleFitWithBounds() {
    mdojo::LoadedAsset asset;
    asset.valid = true;
    asset.summary.hasBounds = true;
    asset.summary.aabbMin = mgfx::math::vec3(-0.5f, -0.5f, -0.5f);
    asset.summary.aabbMax = mgfx::math::vec3(0.5f, 0.5f, 0.5f);

    const glm::mat4 fit = mdojo::dojoSaberHandleFit(asset);
    if (fit == glm::mat4(1.0f)) {
        return fail("bounded asset should not fall back to identity handle fit");
    }
    return true;
}

bool checkDeckAnchor() {
    // The hex-floor deck height is derived from the shared room-floor lift, so a
    // change to placement moves the deck with it. Guard the derived relationship
    // and that the overlay sits at that height.
    if (!near(mdojo::kDojoDeckY, mdojo::kDojoRoomFloorLift - 1.64f)) {
        return fail("deck height must derive from the shared room-floor lift");
    }
    const glm::mat4 m = mdojo::dojoHexFloorPlacement();
    if (!near(m[3].y, mdojo::kDojoDeckY)) {
        return fail("hex-floor placement Y must equal the shared deck height");
    }
    return true;
}

bool checkStarfieldSpin() {
    // Static field: spin 0 (or disabled) → identity transform, at any time.
    mdojo::DojoStarfieldConfig stat;
    stat.spinRadPerSec = 0.0f;
    if (mdojo::dojoStarfieldTransform(9.0f, stat) != glm::mat4(1.0f)) {
        return fail("zero-spin starfield must be a static (identity) transform");
    }
    mdojo::DojoStarfieldConfig off;
    off.enabled = false;
    off.spinRadPerSec = 0.02f;
    if (mdojo::dojoStarfieldTransform(9.0f, off) != glm::mat4(1.0f)) {
        return fail("disabled starfield must not spin");
    }
    // Moving field: deterministic in time — t=0 is identity, t>0 rotates, and the
    // same time reproduces the same transform (goldens depend on this).
    mdojo::DojoStarfieldConfig mov;  // defaults: enabled, spin > 0
    if (mdojo::dojoStarfieldTransform(0.0f, mov) != glm::mat4(1.0f)) {
        return fail("moving starfield at t=0 must be identity");
    }
    const glm::mat4 a = mdojo::dojoStarfieldTransform(5.0f, mov);
    if (a == glm::mat4(1.0f)) {
        return fail("moving starfield at t>0 must rotate");
    }
    if (a != mdojo::dojoStarfieldTransform(5.0f, mov)) {
        return fail("starfield transform must be deterministic for a given time");
    }
    const auto expected = glm::rotate(glm::mat4(1.0f), 5.0f * mov.spinRadPerSec,
                                      glm::normalize(mov.spinAxis));
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row)
            if (!near(a[col][row], expected[col][row], 1e-6f))
                return fail("valid starfield spin changed its expected rotation");
    const auto identity = glm::mat4(1.0f);
    for (float bad : {std::numeric_limits<float>::quiet_NaN(),
                      std::numeric_limits<float>::infinity(),
                      -std::numeric_limits<float>::infinity()}) {
        if (mdojo::dojoStarfieldTransform(bad, mov) != identity)
            return fail("non-finite time must produce a static starfield");
        auto invalid = mov;
        invalid.spinRadPerSec = bad;
        if (mdojo::dojoStarfieldTransform(5.0f, invalid) != identity)
            return fail("non-finite spin must produce a static starfield");
        invalid = mov;
        invalid.spinAxis.x = bad;
        if (mdojo::dojoStarfieldTransform(5.0f, invalid) != identity)
            return fail("non-finite axis must produce a static starfield");
    }
    auto invalid = mov;
    invalid.spinAxis = glm::vec3(0.0f);
    if (mdojo::dojoStarfieldTransform(5.0f, invalid) != identity)
        return fail("zero axis must produce a static starfield");
    invalid = mov;
    invalid.spinRadPerSec = std::numeric_limits<float>::max();
    if (mdojo::dojoStarfieldTransform(2.0f, invalid) != identity)
        return fail("overflowing angle must produce a static starfield");
    for (float magnitude : {std::numeric_limits<float>::min(),
                            std::numeric_limits<float>::max()}) {
        auto extreme = mov;
        extreme.spinAxis = glm::vec3(magnitude, magnitude, 0.0f);
        const auto matrix = mdojo::dojoStarfieldTransform(5.0f, extreme);
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row)
                if (!std::isfinite(matrix[col][row]))
                    return fail("finite extreme axis must yield a finite transform");
        if (matrix == identity) return fail("finite extreme axis must still rotate");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkRoomPlacement()) return 1;
    if (!checkRoomEnvelopeSelection()) return 1;
    if (!checkSaberBladeAxis()) return 1;
    if (!checkSaberHandleFitFallback()) return 1;
    if (!checkSaberHandleFitWithBounds()) return 1;
    if (!checkDeckAnchor()) return 1;
    if (!checkStarfieldSpin()) return 1;
    std::printf("scene layout contract ok\n");
    return 0;
}

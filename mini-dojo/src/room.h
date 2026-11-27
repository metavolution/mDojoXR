#pragma once

#include <array>
#include <glm/gtc/matrix_transform.hpp>
#include "mgfx/math/Types.h"

namespace mini_dojo {

// Reduced from src/render/DojoRoomShell.cpp and the procedural envelope in
// DojoSceneLayout.h: 12 x 18 metres, 4.6 metres high, centre z=-2. Floor y=0
// is local to this standalone viewer. This is an isolated basic derivative.
struct Box {
    mgfx::math::vec3 centre;
    mgfx::math::vec3 size;
    unsigned material;
};

inline const std::array<Box, 16> room{{
    {{0,-0.1f,-2}, {12,0.2f,18}, 0},       // floor, top exactly y=0
    {{-6.1f,2.3f,-2}, {0.2f,4.6f,18}, 1}, // left/right/back walls
    {{6.1f,2.3f,-2}, {0.2f,4.6f,18}, 1},
    {{0,2.3f,-11.1f}, {12.4f,4.6f,0.2f}, 1},
    {{0,4.7f,-2}, {12.4f,0.2f,18.4f}, 2}, // ceiling, bottom y=4.6
    {{-5.8f,0.015f,-2}, {0.06f,0.03f,18}, 3},
    {{5.8f,0.015f,-2}, {0.06f,0.03f,18}, 3},
    {{0,0.015f,-10.8f}, {11.6f,0.03f,0.06f}, 3},
    {{-4.8f,4.55f,-2}, {0.08f,0.08f,18}, 3},
    {{4.8f,4.55f,-2}, {0.08f,0.08f,18}, 3},
    {{-3.8f,2.3f,-10.94f}, {0.18f,4.6f,0.12f}, 2},
    {{3.8f,2.3f,-10.94f}, {0.18f,4.6f,0.12f}, 2},
    {{0,3.9f,-10.94f}, {7.6f,0.18f,0.12f}, 2},
    {{-2,2.6f,-10.85f}, {0.08f,1.2f,0.08f}, 4},
    {{0,2.6f,-10.85f}, {0.08f,1.2f,0.08f}, 4},
    {{2,2.6f,-10.85f}, {0.08f,1.2f,0.08f}, 4},
}};

inline mgfx::math::mat4 transform(const Box& box) {
    // Mesh::makeCube spans [-1,+1], hence half of the desired full size.
    return glm::scale(glm::translate(mgfx::math::mat4(1), box.centre), box.size * 0.5f);
}

} // namespace mini_dojo

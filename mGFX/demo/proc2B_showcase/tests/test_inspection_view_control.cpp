#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>

#include "../InspectionViewControl.h"

namespace {
using mgfx::Camera;
using mgfx::proc2b_showcase::InspectionViewControl;
using View = InspectionViewControl::View;
int checks = 0;
int failures = 0;
constexpr std::array<View, 5> views{
    View::Orbit, View::Front, View::Garden, View::Ceiling, View::Floor};

void require(bool value, const char* message) {
    ++checks;
    if (!value) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
}

bool near(const mgfx::math::vec3& a, const mgfx::math::vec3& b) {
    return glm::length(a - b) < 1.0e-4f;
}

bool finite(const mgfx::math::vec3& value) {
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

void requireUsableCamera(const Camera& camera) {
    const auto direction = camera.target - camera.eye;
    require(finite(camera.eye) && finite(camera.target) && finite(camera.up),
            "camera endpoints and up vector must be finite");
    require(glm::length(direction) > 0.1f &&
                glm::length(glm::cross(direction, camera.up)) > 0.1f,
            "look-at must have a direction and a nonparallel up vector");
    require(camera.znear > 0 && camera.zfar > camera.znear &&
                camera.fovYRad > 0 && camera.fovYRad < 3.14f,
            "camera must retain valid clip planes and field of view");
}

void selectionContract() {
    for (const auto& [name, expected] : {
            std::pair{"orbit", View::Orbit}, std::pair{"front", View::Front},
            std::pair{"garden", View::Garden}, std::pair{"ceiling", View::Ceiling},
            std::pair{"floor", View::Floor}}) {
        const auto arg = std::string("--view=") + name;
        const auto parsed = InspectionViewControl::parseOption(arg);
        require(InspectionViewControl::isOption(arg) && parsed && *parsed == expected,
                "full CLI option must select each named view");
        InspectionViewControl control(expected);
        require(control.view() == expected && std::string_view(control.label()) == name,
                "initial selection and status label must agree");
        require(!control.updateNext(false) && control.view() == expected,
                "released key must preserve initial selection");
    }
    for (std::string_view arg : {"--view", "--view=", "--view=Front", "--view=front ",
                                 "--view=unknown", "--view=front&seed=42"}) {
        require(InspectionViewControl::isOption(arg) && !InspectionViewControl::parseOption(arg),
                "bare, empty and malformed view options must reject");
    }
    for (std::string_view other : {"--viewer=front", "--viewpoint=front", "--pulsepath=loop"})
        require(!InspectionViewControl::isOption(other) &&
                    !InspectionViewControl::parseOption(other),
                "view parsing must not consume other options");

    InspectionViewControl control;
    require(control.view() == View::Orbit, "default must retain orbit presentation");
    for (unsigned step = 1; step <= 10; ++step) {
        const auto expected = views[step % views.size()];
        require(control.updateNext(true) && control.view() == expected,
                "V must cycle through all views and wrap");
        for (unsigned held = 0; held < 5; ++held)
            require(!control.updateNext(true) && control.view() == expected,
                    "held V must not advance at frame rate or key-repeat rate");
        require(!control.updateNext(false) && control.view() == expected,
                "key release must not cycle the view");
    }
    InspectionViewControl invalid(static_cast<View>(255));
    require(invalid.view() == View::Orbit, "invalid construction must fall back to orbit");
}

void cameraContract() {
    for (const auto view : views) {
        const InspectionViewControl control(view);
        const auto reference = control.camera(0);
        requireUsableCamera(reference);
        for (const double time : {0.0, 2.5, 200.0, 1.0e10,
                                  std::numeric_limits<double>::infinity(),
                                  std::numeric_limits<double>::quiet_NaN()}) {
            const auto camera = control.camera(time);
            requireUsableCamera(camera);
            if (view != View::Orbit)
                require(near(camera.eye, reference.eye) && near(camera.target, reference.target),
                        "inspection views must remain fixed at any presentation time");
        }
        for (const auto& [floorY, centerZ] : {
                std::pair{-2.5f, -20.0f}, std::pair{3.0f, 12.0f}}) {
            const auto relocated = control.camera(2.5, floorY, centerZ);
            const auto original = control.camera(2.5);
            const mgfx::math::vec3 offset(0, floorY, centerZ + 2);
            requireUsableCamera(relocated);
            require(near(relocated.eye, original.eye + offset) &&
                        near(relocated.target, original.target + offset),
                    "authored floor and center must translate both endpoints exactly once");
            require(near(relocated.target - relocated.eye, original.target - original.eye) &&
                        relocated.fovYRad == original.fovYRad &&
                        relocated.znear == original.znear && relocated.zfar == original.zfar,
                    "authored frame must preserve direction, scale and clipping");
        }
    }

    const InspectionViewControl orbit;
    for (const float t : {0.0f, 1.0f, 3.25f, 200.0f}) {
        const float angle = 0.16f * std::sin(t * 0.25f);
        const auto camera = orbit.camera(t);
        require(near(camera.eye, {std::sin(angle) * 3.2f,
                                  1.75f + 0.15f * std::sin(t * 0.4f), 3.6f}) &&
                    near(camera.target, {0, 1.35f, -4.5f}),
                "default orbit must retain the previous modern showcase formula");
    }
    requireUsableCamera(orbit.camera(std::numeric_limits<double>::max()));
    const auto ceiling = InspectionViewControl(View::Ceiling).camera(0);
    const auto floor = InspectionViewControl(View::Floor).camera(0);
    const auto garden = InspectionViewControl(View::Garden).camera(0);
    require(ceiling.target.y > ceiling.eye.y, "ceiling preset must look upward");
    require(floor.target.y < floor.eye.y, "floor preset must look downward");
    require(garden.target.x < garden.eye.x, "garden preset must face the left peripheral bay");
}
} // namespace

int main() {
    selectionContract();
    cameraContract();
    std::cout << "Showcase inspection views: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

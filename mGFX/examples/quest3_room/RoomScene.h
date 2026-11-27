#pragma once

#include <memory>

namespace mgfx { class Engine; class Drawable; }

namespace quest3_room {

// Static, application-owned room in meters. Setup uploads the screen and
// generates its complete mip chain once; draw performs no texture uploads.
// Engine must outlive this object, and the host must retire all submitted GPU
// work before destroying it.
class RoomScene {
public:
    explicit RoomScene(mgfx::Engine& engine);
    ~RoomScene();
    RoomScene(const RoomScene&) = delete;
    RoomScene& operator=(const RoomScene&) = delete;

    // Disabling the image leaves the dark bezel and room in place.
    void draw(mgfx::Drawable& drawable, bool screenEnabled = true) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace quest3_room

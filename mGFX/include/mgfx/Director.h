// include/mgfx/Director.h
#pragma once

#include "mgfx/pbr/SkySchedule.h"
#include "mgfx/pbr/LightRigTimeline.h"
#include "mgfx/pbr/CameraSchedule.h"
#include "mgfx/pbr/CinematicShot.h"
#include "mgfx/pbr/TimelineDriver.h"

namespace mgfx {

class Engine;

// Renderer-facing adapter borrowing Engine; definitions belong to vk, not the
// CPU scene layer. The Engine must outlive its Director.
class Director {
public:
    explicit Director(Engine& engine) : m_engine(engine) {}

    void setSkySchedule(const pbr::SkySchedule& sched, float cycleSeconds = 86400.0f);
    void clearSkySchedule() noexcept;
    void advanceSkyTime(float dtSeconds) noexcept;

    void setLightRigTimeline(const pbr::LightRigTimeline& timeline, float cycleSeconds = 86400.0f);
    void clearLightRigTimeline() noexcept;
    void advanceLightRigTime(float dtSeconds);

    void setCameraSchedule(const pbr::CameraSchedule& schedule, float cycleSeconds = 86400.0f);
    void clearCameraSchedule() noexcept;
    void advanceCameraTime(float dtSeconds) noexcept;
    bool hasCameraSchedule() const noexcept { return static_cast<bool>(m_cameraDriver); }
    const pbr::CameraPose& sampledCamera() const noexcept { return m_sampledCameraPose; }

    void setCinematicShot(const pbr::CinematicShot& shot, float cycleSeconds = 86400.0f);
    void clearCinematicShot() noexcept;
    void advanceCinematicTime(float dtSeconds);
    bool hasCinematicShot() const noexcept { return hasCameraSchedule(); }

private:
    Engine& m_engine;
    pbr::TimelineDriver<pbr::SkySchedule>      m_skyDriver{};
    pbr::TimelineDriver<pbr::LightRigTimeline> m_lightRigDriver{};
    pbr::TimelineDriver<pbr::CameraSchedule>   m_cameraDriver{};
    pbr::CameraPose m_sampledCameraPose{};
};

} // namespace mgfx

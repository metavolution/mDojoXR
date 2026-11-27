// src/Director.cpp
#include "mgfx/Director.h"
#include "mgfx/Engine.h"

namespace mgfx {

void Director::setSkySchedule(const pbr::SkySchedule& sched, float cycleSeconds) {
    m_skyDriver.install(sched, cycleSeconds,
        [&](const pbr::Atmosphere& a) { m_engine.setAtmosphere(a); });
}

void Director::clearSkySchedule() noexcept { m_skyDriver.clear(); }

void Director::advanceSkyTime(float dtSeconds) noexcept {
    m_skyDriver.advance(dtSeconds,
        [&](const pbr::Atmosphere& a) noexcept { m_engine.setAtmosphere(a); });
}

void Director::setLightRigTimeline(const pbr::LightRigTimeline& timeline, float cycleSeconds) {
    m_lightRigDriver.install(timeline, cycleSeconds,
        [&](const pbr::LightSourceRegistry& r) { m_engine.setLights(r); });
}

void Director::clearLightRigTimeline() noexcept { m_lightRigDriver.clear(); }

void Director::advanceLightRigTime(float dtSeconds) {
    m_lightRigDriver.advance(dtSeconds,
        [&](const pbr::LightSourceRegistry& r) { m_engine.setLights(r); });
}

void Director::setCameraSchedule(const pbr::CameraSchedule& schedule, float cycleSeconds) {
    m_cameraDriver.install(schedule, cycleSeconds,
        [&](const pbr::CameraPose& p) noexcept { m_sampledCameraPose = p; });
}

void Director::clearCameraSchedule() noexcept { m_cameraDriver.clear(); }

void Director::advanceCameraTime(float dtSeconds) noexcept {
    m_cameraDriver.advance(dtSeconds,
        [&](const pbr::CameraPose& p) noexcept { m_sampledCameraPose = p; });
}

void Director::setCinematicShot(const pbr::CinematicShot& shot, float cycleSeconds) {
    setCameraSchedule(shot.camera, cycleSeconds);
    if (shot.sky)      setSkySchedule(*shot.sky, cycleSeconds);
    if (shot.lightRig) setLightRigTimeline(*shot.lightRig, cycleSeconds);
}

void Director::clearCinematicShot() noexcept {
    clearCameraSchedule();
    clearSkySchedule();
    clearLightRigTimeline();
}

void Director::advanceCinematicTime(float dtSeconds) {
    advanceCameraTime(dtSeconds);
    advanceSkyTime(dtSeconds);
    advanceLightRigTime(dtSeconds);
}

} // namespace mgfx

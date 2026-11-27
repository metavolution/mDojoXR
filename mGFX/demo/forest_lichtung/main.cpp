// Desktop observation of the deterministic forest ecosystem. The host owns
// input/camera; the forest library owns authored fields and botanical geometry;
// mGFX owns rendering, frame completion and capture. No second science clock.
#include "ProceduralForestLichtungRenderBridge.h"
#include "epi/third_party/stb_image_write.h"
#include <mgfx/RenderTelemetry.h>
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Clock = std::chrono::steady_clock;
using namespace mgfx;
using namespace epi_sculpt::forest;
double milliseconds(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
struct Options {
    int width = 1280, height = 720, frames = 0, warmup = 120;
    bool uncapped = false, scripted = false, validation = false;
    bool rebuildEveryFrame = false, autoExposure = false;
    std::filesystem::path report, capture;
};
Options parse(int argc, char** argv) {
    Options o;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto value = [&]() -> std::string {
            if (++i >= argc) throw std::runtime_error("Missing value for " + a);
            return argv[i];
        };
        if (a == "--width") o.width = std::stoi(value());
        else if (a == "--height") o.height = std::stoi(value());
        else if (a == "--frames") o.frames = std::stoi(value());
        else if (a == "--warmup") o.warmup = std::stoi(value());
        else if (a == "--report") o.report = value();
        else if (a == "--capture") o.capture = value();
        else if (a == "--uncapped") o.uncapped = true;
        else if (a == "--scripted") o.scripted = true;
        else if (a == "--validation") o.validation = true;
        else if (a == "--rebuild-every-frame") o.rebuildEveryFrame = true;
        else if (a == "--auto-exposure") o.autoExposure = true;
        else if (a == "--help") {
            std::cout << "Forest Lichtung: WASD walk, right-drag look, Shift run, R reset, Space capture, Esc exit.\n"
                         "--frames N --warmup N --width W --height H --uncapped --scripted\n"
                         "--report FILE --capture PNG --rebuild-every-frame --auto-exposure --validation\n";
            std::exit(0);
        } else throw std::runtime_error("Unknown option: " + a);
    }
    if (o.width < 320 || o.width > 7680 || o.height < 240 || o.height > 4320
        || o.frames < 0 || o.warmup < 0) throw std::runtime_error("Invalid extent/frame bound");
    return o;
}
void prepareParent(const std::filesystem::path& p) {
    if (!p.parent_path().empty()) std::filesystem::create_directories(p.parent_path());
}
double percentile(std::vector<double> values, double q) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    return values[static_cast<std::size_t>(q * static_cast<double>(values.size() - 1))];
}
struct Samples {
    std::vector<double> frame, rebuild, gpu, graphCpu;
    std::map<std::string, std::vector<double>> passes;
};
void appendSample(std::vector<double>& values, double value) {
    // Bounded rolling observations for an indefinitely playable desktop session.
    if (values.size() >= 4096) values.erase(values.begin(), values.begin() + 2048);
    values.push_back(value);
}
} // namespace

int main(int argc, char** argv) try {
    const Options options = parse(argc, argv);
    const auto startup = Clock::now();
    ForestFieldConfig fieldConfig;
    fieldConfig.gridWidth = fieldConfig.gridHeight = 96;
    fieldConfig.cellSize = 80.0f / 96.0f;
    auto field = generateWorldFieldGrid(fieldConfig);
    auto population = synthesizeCompleteForestEcology(field);
    ForestSeasonWeatherConfig season;
    std::cout << "Forest population: " << population.totalInstanceCount()
              << " (trees " << population.trees.size() << ", flowers " << population.flowers.size() << ")\n";

    std::filesystem::path shaders = MGFX_FOREST_SHADER_DIR;
    const auto executableShaders = std::filesystem::absolute(argv[0]).parent_path() / "shaders";
    if (std::filesystem::is_directory(executableShaders)) shaders = executableShaders;
    vk::Context ctx(vk::Context::CreateInfo{
        .width = options.width,
        .height = options.height,
        .title = "Forest Lichtung — WASD walk | right-drag look | Space capture",
        .enableValidation = options.validation,
        .desktopFullscreenWindowed = false,
        .preferX11CurrentMode = false,
        .shaderBinaryDirectory = shaders,
    });
    vk::Swapchain swap(ctx, vk::Swapchain::CreateInfo{.preferImmediate = options.uncapped});
    vk::FrameLoop loop(ctx, swap);
    Engine::Config config;
    config.quality = RenderQuality::basic();
    config.shaderSourceDir = MGFX_DEMO_SHADER_DIR;
    config.text.fontPath = MGFX_DEMO_FONT_PATH;
    config.gpuPassTimingEnabled = true;
    config.postProcess.exposure = 2.5f;
    Engine engine(ctx, swap, loop, config);
    engine.setAutoExposureEnabled(options.autoExposure);
    ProceduralForestLichtungRenderBridge bridge;

    pbr::Atmosphere atmosphere;
    atmosphere.horizonTint = {0.35f, 0.46f, 0.49f};
    atmosphere.zenithTint = {0.12f, 0.25f, 0.42f};
    atmosphere.groundTint = {0.16f, 0.24f, 0.10f};
    atmosphere.worldRadiance = 0.45f;
    engine.setAtmosphere(atmosphere);
    pbr::LightSourceRegistry lights;
    lights.slots[0].kind = pbr::LightKind::Directional;
    lights.slots[0].positionOrDirection = glm::normalize(math::vec3(-0.42f, -0.78f, -0.46f));
    lights.slots[0].color = {1.0f, 0.92f, 0.74f};
    lights.slots[0].radiance = 4.0f;
    lights.slots[1].kind = pbr::LightKind::Directional;
    lights.slots[1].positionOrDirection = glm::normalize(math::vec3(0.7f, -0.4f, 0.3f));
    lights.slots[1].color = {0.55f, 0.70f, 1.0f};
    lights.slots[1].radiance = 1.5f;
    engine.setLights(lights);

    math::vec3 position(0, 0, -18);
    float yaw = 0, pitch = -0.08f;
    auto* window = ctx.window().glfw();
    std::array<bool, GLFW_KEY_LAST + 1> previousKeys{};
    auto pressed = [&](int key) {
        const bool down = glfwGetKey(window, key) == GLFW_PRESS;
        const bool edge = down && !previousKeys[key];
        previousKeys[key] = down;
        return edge;
    };
    double mouseX = 0, mouseY = 0;
    glfwGetCursorPos(window, &mouseX, &mouseY);
    Samples samples;
    struct CaptureSelection {
        std::uint64_t generation;
        math::vec3 eye, direction;
        bool presentationConfirmed;
    };
    std::map<std::uint64_t, CaptureSelection> captureSelections;
    bool capturePending = false;
    std::uint64_t generation = 0, submitted = 0, presented = 0, lastGpuSerial = 0, measuredFrames = 0;
    math::vec3 observedPosition(0), observedDirection(0);
    bool captured = false, autoCaptureRequested = false;
    std::uint32_t captureCount = 0;
    int attempts = 0;
    auto previousTime = Clock::now();
    double elapsed = 0, measuredSeconds = 0;
    std::cout << "Controls: WASD walk, Shift run, right mouse drag look, R reset, Space capture, Esc quit.\n";
    while (!ctx.shouldClose() && (options.frames == 0 || attempts < options.frames)) {
        const auto start = Clock::now();
        const float dt = std::clamp(std::chrono::duration<float>(start - previousTime).count(), 0.0f, 0.1f);
        previousTime = start;
        elapsed += dt;
        ctx.pollEvents();
        if (pressed(GLFW_KEY_ESCAPE)) glfwSetWindowShouldClose(window, GLFW_TRUE);
        if (pressed(GLFW_KEY_R)) { position = {0, 0, -18}; yaw = 0; pitch = -0.08f; }
        double x, y;
        glfwGetCursorPos(window, &x, &y);
        if (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS) {
            yaw -= static_cast<float>(x - mouseX) * 0.003f;
            pitch = std::clamp(pitch - static_cast<float>(y - mouseY) * 0.003f, -1.2f, 1.2f);
        }
        mouseX = x; mouseY = y;
        const math::vec3 forward(std::sin(yaw), 0, std::cos(yaw));
        const math::vec3 right(-forward.z, 0, forward.x);
        const float speed = glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ? 10.0f : 3.5f;
        math::vec3 movement(0);
        if (glfwGetKey(window, GLFW_KEY_W) == GLFW_PRESS) movement += forward;
        if (glfwGetKey(window, GLFW_KEY_S) == GLFW_PRESS) movement -= forward;
        if (glfwGetKey(window, GLFW_KEY_D) == GLFW_PRESS) movement += right;
        if (glfwGetKey(window, GLFW_KEY_A) == GLFW_PRESS) movement -= right;
        if (glm::length(movement) > 0) position += glm::normalize(movement) * speed * dt;
        if (options.scripted) { position.z = -18.0f + 3.0f * std::sin(float(elapsed) * 0.3f); yaw = 0.1f * std::sin(float(elapsed) * 0.4f); }
        position.x = std::clamp(position.x, -36.0f, 36.0f);
        position.z = std::clamp(position.z, -36.0f, 36.0f);
        position.y = evaluateTerrainHeight(position.x, position.z, fieldConfig) + 2.2f;
        const math::vec3 direction(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch));
        Camera camera{.eye = position, .target = position + direction, .fovYRad = math::radians(65.0f), .zfar = 150.0f};
        ForestCameraFrustum frustum;
        frustum.position = {position.x, position.y, position.z};
        frustum.forward = {direction.x, direction.y, direction.z};
        const auto rebuildStart = Clock::now();
        // Wind is renderer-local. A stationary camera does not change this
        // authored ecosystem's observation, so its instance generation is reused.
        // The conservative view cone leaves room for small camera movements.
        if (generation == 0 || options.rebuildEveryFrame
            || glm::distance(position, observedPosition) > 0.10f
            || glm::distance(direction, observedDirection) > 0.01f) {
            bridge.rebuild(++generation, field, population, frustum, season, {}, 0.0f);
            observedPosition = position; observedDirection = direction;
        }
        const double rebuildMs = milliseconds(rebuildStart);

        const bool autoCapture = !options.capture.empty() && !autoCaptureRequested && attempts >= options.warmup + 30;
        if (pressed(GLFW_KEY_SPACE) || autoCapture) {
            const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto output = autoCapture ? options.capture
                : std::filesystem::path("snapshots/forest-lichtung/frame-" + std::to_string(stamp)
                    + "-" + std::to_string(++captureCount) + ".png");
            prepareParent(output);
            const auto admission = loop.requestCaptureOutcome([&, output](const vk::CaptureOutcome& result) {
                capturePending = false;
                if (result.status != vk::CaptureStatus::Completed) { captureSelections.clear(); return; }
                const auto selected = captureSelections.find(result.submissionSerial);
                if (selected == captureSelections.end()) throw std::runtime_error("Capture has no matching submitted forest observation");
                const auto& image = result.image;
                std::vector<std::uint8_t> rgba(image.pixels, image.pixels + std::size_t(image.width) * image.height * 4);
                if (image.format == VK_FORMAT_B8G8R8A8_SRGB || image.format == VK_FORMAT_B8G8R8A8_UNORM)
                    for (std::size_t i = 0; i < rgba.size(); i += 4) std::swap(rgba[i], rgba[i + 2]);
                if (!stbi_write_png(output.c_str(), int(image.width), int(image.height), 4, rgba.data(), int(image.width * 4)))
                    throw std::runtime_error("Failed writing capture");
                std::ofstream metadata(output.string() + ".json");
                metadata << "{\"schema_version\":1,\"submission_serial\":" << result.submissionSerial
                         << ",\"observation_generation\":" << selected->second.generation
                         << ",\"presentation_confirmed\":" << (selected->second.presentationConfirmed ? "true" : "false")
                         << ",\"eye\":[" << selected->second.eye.x << ',' << selected->second.eye.y << ',' << selected->second.eye.z << ']'
                         << ",\"direction\":[" << selected->second.direction.x << ',' << selected->second.direction.y << ',' << selected->second.direction.z << ']'
                         << ",\"fov_degrees\":65,\"field_seed\":" << fieldConfig.seed
                         << ",\"scene_seed\":" << ForestEcologyScatterConfig{}.sceneSeed
                         << ",\"grid_width\":" << fieldConfig.gridWidth << ",\"grid_height\":" << fieldConfig.gridHeight
                         << ",\"cell_size\":" << fieldConfig.cellSize << ",\"season_phase\":" << season.seasonPhase
                         << ",\"quality\":\"basic\",\"fixed_exposure\":2.5,\"auto_exposure\":" << (options.autoExposure ? "true" : "false")
                         << ",\"width\":" << image.width << ",\"height\":" << image.height << "}\n";
                captureSelections.clear();
                captured = true;
                std::cout << "Captured " << output << " submission " << result.submissionSerial << '\n';
            });
            if (admission == vk::CaptureAdmission::Accepted) capturePending = true;
            if (autoCapture && admission == vk::CaptureAdmission::Accepted) autoCaptureRequested = true;
        }
        const auto outcome = engine.runFrame(camera, [&](Drawable& draw) {
            if (!bridge.draw(engine, draw)) throw std::runtime_error("Forest draw admission failed");
            char text[256];
            std::snprintf(text, sizeof(text), "FOREST LICHTUNG  |  %u instances  |  WASD walk / Shift run / Right-drag look / Space capture / Esc exit", bridge.metrics().acceptedInstanceCount);
            draw.drawText(text, {18, 22}, 17.0f);
        });
        ++attempts;
        if (vk::frameOutcomeSubmitted(outcome)) ++submitted;
        if (capturePending && vk::frameOutcomeSubmitted(outcome))
            captureSelections.emplace(loop.lastSubmittedSerial(), CaptureSelection{
                generation, position, direction, vk::frameOutcomePresentationConfirmed(outcome)});
        if (vk::frameOutcomePresentationConfirmed(outcome)) ++presented;
        if (vk::frameOutcomeRequiresHostRecovery(outcome)) throw std::runtime_error("Native presentation requires recovery; restart demo");
        const double frameMs = milliseconds(start);
        const auto& timing = engine.lastRenderGpuTelemetry();
        if (attempts > options.warmup && vk::frameOutcomeSubmitted(outcome)) {
            ++measuredFrames;
            appendSample(samples.frame, frameMs); appendSample(samples.rebuild, rebuildMs);
            measuredSeconds += frameMs / 1000.0;
            if (timing.sampled && timing.submissionSerial > lastGpuSerial) {
                lastGpuSerial = timing.submissionSerial;
                if (timing.submissionSerial > std::uint64_t(options.warmup)) {
                    appendSample(samples.gpu, timing.graphMilliseconds);
                    if (timing.cpuTiming.sampled)
                        appendSample(samples.graphCpu, timing.cpuTiming.graphRecordMilliseconds);
                    for (const auto& pass : timing.passes) appendSample(samples.passes[pass.name], pass.milliseconds);
                }
            }
        }
        if (attempts % 120 == 0) {
            std::cout << "frame " << attempts << ": CPU " << frameMs << " ms, rebuild " << rebuildMs << " ms, GPU " << timing.graphMilliseconds << " ms\n";
            glfwSetWindowTitle(window, ("Forest Lichtung | GPU " + std::to_string(timing.graphMilliseconds).substr(0, 4) + " ms | WASD / Right-drag / Space").c_str());
        }
    }
    engine.waitIdle();
    if (loop.finishCaptures() != VK_SUCCESS) throw std::runtime_error("Capture retirement failed");
    if (!options.report.empty()) {
        prepareParent(options.report);
        std::ofstream report(options.report);
        if (!report) throw std::runtime_error("Cannot open report");
        report << std::setprecision(8) << "{\n\"schema_version\":1,\"attempts\":" << attempts
               << ",\"submitted\":" << submitted << ",\"presented\":" << presented
               << ",\"width\":" << swap.extent().width << ",\"height\":" << swap.extent().height
               << ",\"present_mode\":" << int(swap.presentMode()) << ",\"quality\":\"basic\",\"warmup\":" << options.warmup
               << ",\"cpu_samples\":" << samples.frame.size() << ",\"gpu_samples\":" << samples.gpu.size()
               << ",\"fps\":" << (measuredSeconds > 0 ? double(measuredFrames) / measuredSeconds : 0)
               << ",\"instance_rebuilds\":" << generation
               << ",\"auto_exposure\":" << (options.autoExposure ? "true" : "false")
               << ",\"captured\":" << (captured ? "true" : "false") << ",\"instances\":" << bridge.metrics().acceptedInstanceCount
               << ",\"archetype_bytes\":" << bridge.metrics().archetypeGeometryBytes
               << ",\"startup_and_run_ms\":" << milliseconds(startup) << ",\"metrics\":{";
        bool comma = false;
        auto metric = [&](const std::string& name, const std::vector<double>& v) {
            if (comma) report << ',';
            comma = true;
            report << '\n' << '"' << name << "\":{\"p50_ms\":" << percentile(v, 0.5) << ",\"p95_ms\":" << percentile(v, 0.95) << '}';
        };
        metric("cpu_frame", samples.frame); metric("cpu_forest_rebuild", samples.rebuild);
        metric("gpu_graph", samples.gpu); metric("cpu_graph_record", samples.graphCpu);
        report << "},\"passes\":{"; comma = false;
        for (const auto& [name, values] : samples.passes) metric(name, values);
        report << "}}\n";
    }
    std::cout << "Presented " << presented << '/' << attempts << "; frame p50 " << percentile(samples.frame, 0.5)
              << " ms, GPU p50 " << percentile(samples.gpu, 0.5) << " ms\n";
    if (!options.capture.empty() && !captured) throw std::runtime_error("Requested capture did not complete");
    return 0;
} catch (const std::exception& e) {
    std::cerr << "[forest] " << e.what() << '\n';
    return 1;
}

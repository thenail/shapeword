#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::render {

// Where the samples are taken: the processor, the graphics card (Vulkan compute, any card with a
// Vulkan driver, built-in graphics included), or the card when it can take the scene.
enum class RenderDevice { Cpu, Gpu, Auto };

struct RenderSettings {
    int width = 1024;
    int height = 768;
    int samples = 64;            // per pixel at most; more is smoother and slower
    int max_bounces = 6;         // light bounces after the first hit
    // Brightest light one sample may add after a rough bounce (Cycles' clamp indirect, also 10):
    // tames rare fireflies; 0 for no limit.
    float clamp = 10.0f;
    double max_seconds = 60.0;   // stops early (after at least one sample) when this time is used up
    float time = 0.0f;           // the moment of the animation to show
    unsigned threads = 0;        // 0: all cores
    std::optional<ObjectId> camera;  // default: the scene's active camera
    bool denoise = true;         // smooth away the remaining grain, keeping edges
    // Stop sampling parts of the picture that are already smooth (flat walls, sky), so the time
    // goes where the noise is (shadows, glass, lit corners). Every pixel gets at least an eighth
    // of the samples.
    bool adaptive = true;
    // Motion blur: how long the shutter stays open, as a share of one frame at `fps` (Blender's
    // default is 0.5), centered on `time`; 0 for none. Things that move, turn, bend or change shape
    // in that time are smeared along their motion, and so is everything when the camera moves.
    float shutter = 0.0f;
    float fps = 24.0f;
    int motion_steps = 0;  // moments the shutter time is cut into; 0: one per sample, at most 16
    // Gpu and Auto render on the graphics card when it can take the scene, with the same light
    // paths as the processor (the same picture, give or take the grain), and otherwise on the
    // processor; RenderResult says which and why.
    RenderDevice device = RenderDevice::Cpu;
    bool keep_linear = false;  // also hand back the light itself, before exposure and film tones
};

struct RenderResult {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;  // 8-bit sRGB rows, top row first
    std::vector<glm::vec3> linear;  // with keep_linear: the same picture as light, without bloom
    int samples = 0;                // samples per pixel actually taken, in the busiest parts
    double average_samples = 0.0;   // over the whole picture (lower with adaptive sampling)
    bool out_of_time = false;       // stopped before the samples asked for to stay within max_seconds
    double seconds = 0.0;
    bool denoised = false;
    std::string denoiser;           // what removed the grain: "built-in", "built-in, simple" (without the network) or "Open Image Denoise 2.5.1"; empty without
    std::string denoiser_note;      // Open Image Denoise was asked for but could not be used: why
    std::size_t triangles = 0;
    float focus_distance = 0.0f;    // meters along the view kept sharp; 0 without depth of field
    int motion_steps = 0;           // with motion blur: the moments rendered; 0 without
    std::size_t moving_objects = 0; // with motion blur: the shown objects that move while the shutter is open
    bool camera_moves = false;      // with motion blur: the camera moves while the shutter is open
    std::string device = "cpu";     // "cpu", or the graphics card's name
    std::string gpu_note;           // asked for the card but rendered on the processor: why
};

// The graphics cards Vulkan can use on this machine, by name (none without a Vulkan driver).
std::vector<std::string> gpu_devices();

// Renders the scene through a camera by path tracing: soft shadows from the sun and every lamp,
// light bouncing between surfaces, reflections of other objects, glowing surfaces that light the
// scene, and glass that bends light, with the viewer's materials,
// patterns, images and surroundings (studio, daylight sky or panorama), and the camera's depth of field. Runs on the CPU, or on the graphics card (settings.device).
// Modifier results must be up to date. Throws std::invalid_argument when there is no camera.
RenderResult render(const Scene& scene, const RenderSettings& settings);

}  // namespace shapeword::render

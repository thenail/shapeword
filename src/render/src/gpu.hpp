#pragma once

// The path tracer on the GPU, through Vulkan compute (shaders/trace.comp). Vulkan is loaded at run
// time, so the program starts on machines without it; there the CPU renders.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace shapeword::render::detail {

// What the shader reads, laid out as it reads it (see trace.comp: Params and the five buffers).
struct GpuParams {
    glm::vec4 eye_tan{0.0f};
    glm::vec4 basis_x{0.0f}, basis_y{0.0f}, basis_z{0.0f};
    glm::vec4 clip{0.0f};
    glm::vec4 sun_dir{0.0f};
    glm::vec4 sun_irr{0.0f};
    glm::vec4 background{0.0f};
    glm::vec4 totals{0.0f};
    glm::uvec4 size{0u};
    glm::uvec4 counts{0u};
    glm::uvec4 sky_info{0u};
    glm::uvec4 sky_info2{0u};
    glm::uvec4 offsets0{0u};
    glm::uvec4 offsets1{0u};
    glm::uvec4 offsets2{0u};
};

constexpr std::uint32_t kEveryMoment = 0xffffffffu;

// A triangle as the CPU tracer sees it: world corners and world (unnormalized) corner normals.
struct GpuTriangle {
    glm::vec3 corner[3];
    glm::vec3 normal[3]{glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(0.0f)};
    std::uint32_t object = 0;
    std::uint32_t number = 0;   // its place in the object's mesh
    bool glass = false;         // glass or see-through (blend): dims shadows rather than stopping light
    std::int32_t emitter = -1;  // its place among the glowing triangles
    std::uint32_t moment = kEveryMoment;  // something that moves: the moment this is its place at
    std::uint32_t corners = 0;  // node materials and pictures: the record in GpuScene::data with its corners as the mesh has them
};

// One moment of the shutter time with motion blur (without it there is just one).
struct GpuMoment {
    glm::vec4 eye{0.0f}, axis_x{0.0f}, axis_y{0.0f}, axis_z{0.0f};  // the camera then
    std::uint32_t first_cdf = 0, emitters = 0;  // GpuScene::data: the glowing triangles there are then
    float emitter_total = 0.0f;
};

struct GpuScene {
    std::vector<GpuMoment> moments{1};
    GpuParams params;
    std::vector<GpuTriangle> triangles;
    // Everything else, in 16-byte records; params.offsets* say where each part starts. Emitter
    // records name their triangle by its number in `triangles` (re-numbered when uploaded).
    std::vector<glm::uvec4> data;
    std::vector<std::uint32_t> emitter_triangle_slots;  // the records' slots holding a triangle number
    std::vector<std::uint32_t> texels;  // the pictures' pixels, RGBA bytes, one picture after another
    bool pictures = false;              // an object has pictures or maps laid on
    std::uint32_t graph_registers = 0;  // the most registers a node material uses; 0 without any
    std::uint32_t cutouts = 0;          // 1: some surfaces are see-through or cut out, 2: also by a node material's alpha
    bool subsurface = false;            // an object has subsurface scattering
    // Fog and volumes: 1 fog, 2 volumes, 4 some of them noisy; the volumes' surfaces, their triangles
    // facing out and `object` the volume; and how often a ray may cross them.
    std::uint32_t media = 0;
    std::vector<GpuTriangle> volume_triangles;
    std::uint32_t crossings = 0;
};

constexpr std::size_t kSums = 5;  // records per pixel in GpuTracer::sums

class GpuTracer {
public:
    virtual ~GpuTracer() = default;
    // Adds one sample (sample number `sample`, taken at `moment`) to every pixel of an active block. `active` has one
    // flag per 8x8 block. Sums are per pixel: color +
    // luminance squared, albedo + depth, normal; then, of the samples that glass did not reflect first,
    // albedo + depth and normal + how many (see Feature::reflected).
    virtual void run(std::uint32_t sample, std::size_t moment, const std::vector<std::uint8_t>& active) = 0;
    virtual const glm::vec4* sums() = 0;  // kSums per pixel, read back from the card
    virtual std::string device() const = 0;     // the card's name
};

// A tracer on the best GPU there is, with the scene uploaded, or null with the reason in `why`
// (no Vulkan driver, no device, too little memory).
std::unique_ptr<GpuTracer> make_gpu_tracer(GpuScene scene, int width, int height, std::string& why);

// The Vulkan devices this machine has, by name ("" when there is no Vulkan driver).
std::vector<std::string> gpu_devices();

}  // namespace shapeword::render::detail

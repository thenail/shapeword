#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

namespace shapeword {

// A node material compiled to a short program of steps over registers of three numbers each (a
// number is kept in all three). ops::compile_material_graph makes it from the JSON the AI writes;
// ops::run_material_graph runs it on the CPU (path tracer, texture baking), and the viewer runs
// the very same steps in its shader, so both show the same thing. Immutable and shared once made.
struct MaterialGraph {
    // What the graph's own coordinates (register kCoordinates) are.
    enum class Coordinates : std::uint8_t {
        Box,     // the box projection patterns use: (u, v, 0) in repeats of `scale` meters on each side
        Object,  // the object's own (sized) frame, in meters: moves and grows with it
        World,   // the scene's frame, in meters
        UV,      // the mesh's texture coordinates (u, v, 0)
    };

    // Registers holding the point being shaded, before any step runs.
    enum Input : std::uint16_t { kCoordinates = 0, kObject = 1, kWorld = 2, kNormal = 3, kUV = 4, kFirstFree = 5 };

    // One step: `op` writes register `out` (and the next ones for a node with several outputs) from
    // registers `in`, its modes `mode` and numbers `value`.
    struct Step {
        std::uint16_t op = 0;
        std::uint16_t out = 0;
        std::uint16_t in[6] = {0, 0, 0, 0, 0, 0};
        std::int32_t mode[2] = {0, 0};
        float value[6] = {0, 0, 0, 0, 0, 0};
    };

    std::string source;  // the graph as JSON (compact), as given: what get_material hands back and files keep
    Coordinates coordinates = Coordinates::Box;
    float scale = 0.5f;          // Box: meters covered by one repeat
    bool grain = false;          // Box: a wood pattern in it turns with the object's longer side
    std::vector<Step> steps;
    std::vector<glm::vec4> data;  // color ramp stops (position, r, g, b)
    std::uint16_t registers = kFirstFree;
    std::uint32_t inputs_used = 0;  // bit per Input the steps read

    // Outputs given as plain numbers or colors: the material's own fields they set when the graph is
    // applied (roughness, transmission, bump_depth, ...).
    struct Setting {
        std::string name;
        glm::vec3 value{0.0f};
    };
    std::vector<Setting> settings;

    // The register each output reads, or -1 where the graph leaves it to the material's own number.
    int base_color = -1, roughness = -1, metallic = -1, height = -1, emission = -1, alpha = -1;
    bool drives_color() const { return base_color >= 0; }
};

}  // namespace shapeword

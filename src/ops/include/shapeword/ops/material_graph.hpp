#pragma once

#include <memory>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/material_graph.hpp"
#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

// Node materials. A graph is JSON the AI writes:
//
//   {"coordinates": "box", "scale": 0.5,
//    "nodes": {"n": {"type": "noise", "scale": 4, "detail": 3},
//              "r": {"type": "color_ramp", "fac": "n", "stops": [[0.3, "#2a2a2a"], [0.7, "#d0c8b8"]]}},
//    "output": {"base_color": "r", "roughness": 0.6, "bump": "n.fac", "bump_depth": 0.002}}
//
// An input is a number, a color ("#rrggbb" or [r, g, b] linear), or the name of a node ("n") or of
// one of its outputs ("n.color"). material_graph_reference() describes every node.

// Compiles `json_text`; throws std::invalid_argument naming the node and input at fault.
std::shared_ptr<const MaterialGraph> compile_material_graph(const std::string& json_text);

// Replaces the material's whole look with the graph's (flat shading, smooth angle and the pictures
// stay, but an image only where the graph leaves the base color alone): the graph is compiled and
// its constant outputs (roughness 0.6, transmission 1, ...) become the material's own numbers. Throws std::invalid_argument as compile_material_graph.
void apply_material_graph(Material& material, const std::string& json_text);

// The graph a material without one would be: its pattern as a pattern node, its numbers as
// constants. Applying it gives the same look (pictures and maps are not part of graphs).
std::string material_to_graph(const Material& material);

// The node types, their inputs and outputs, as text for the AI (tool documentation).
const std::string& material_graph_reference();

// The point being shaded, in the frames a graph can read.
struct GraphPoint {
    glm::vec3 sized{0.0f};         // position in the object's sized frame (local times scale)
    glm::vec3 sized_normal{0.0f};  // smooth normal in the sized frame (the box projection's blend)
    glm::vec3 world{0.0f};
    glm::vec3 normal{0.0f, 0.0f, 1.0f};  // world shading normal
    glm::vec2 uv{0.0f};
    glm::mat3 sized_to_world{1.0f};  // the object's linear part over its scale: world dir = M * sized dir
    // The mesh's uv layout on this triangle: world meters per unit of u and of v (zero without uvs).
    glm::vec3 along_u{0.0f}, along_v{0.0f};
    bool swap_xy = false;  // box: the wood grain turned (ops::graph_swap_xy)
};

// What the graph gives a surface; channels the graph does not drive keep the material's own.
struct GraphShading {
    glm::vec3 base_color{0.5f};
    float roughness = 0.5f;
    float metallic = 0.0f;
    glm::vec3 emission{0.0f};  // multiplies the material's emission * emission_strength
    float alpha = 1.0f;        // multiplies the material's opacity
    float height = 1.0f;
    // The slope of the relief (height times Material::bump, per world meter), for tilting the normal
    // as bump mapping does: n' = normalize(n - (slope - n * dot(n, slope))). Zero without relief.
    glm::vec3 slope{0.0f};
};

GraphShading shade_material_graph(const MaterialGraph& graph, const Material& material, const GraphPoint& point, bool want_slope);

// How far to either side the relief of an object or world graph is read, in meters: half a millimeter, or for
// a `scale` below 0.5 a thousandth of it, so that finer relief (a 3D print's layers) is not stepped over.
float graph_relief_step(const MaterialGraph& graph);

// Relief so fine that a picture of the surface could not hold it (steps below 0.1 mm): exports leave it out.
bool graph_relief_too_fine(const MaterialGraph& graph);

// Box graphs with a wood pattern lay the grain along the object's longer horizontal side.
bool graph_swap_xy(const MaterialGraph& graph, const glm::vec3& sized_extent);

// Runs the steps on registers already holding the inputs (MaterialGraph::Input). `registers` has
// room for graph.registers.
void run_material_graph(const MaterialGraph& graph, glm::vec3* registers);

// The step codes, shared with the viewer's shader.
enum class GraphOp : std::uint16_t {
    Constant = 0, Convert, Noise, Voronoi, Wave, Gradient, Checker, Pattern, Ramp, Mix, Math, MapRange,
    Separate, Combine, Hsv, Invert, Mapping,
};

// Whether a box graph reads only its own coordinates, so one repeating tile holds all of it.
bool graph_tiles(const MaterialGraph& graph);

// A graph baked to pictures for export (glTF's metallic-roughness material), `size` x `size`, rows
// top first as v = 0 is: base color (sRGB, alpha from the graph's alpha), roughness in green and
// metallic in blue (linear), emission (sRGB) and a tangent-space normal map of the relief (+Y up).
// A picture is left empty where the graph does not drive it.
struct GraphBake {
    int size = 0;
    std::vector<std::uint8_t> color, metal_rough, emission, normal;
};

// One repeat of a graph that tiles (graph_tiles): laid on with the box projection's uvs in repeats
// (pattern_uv with the graph's scale), as patterns are exported.
GraphBake bake_graph_tile(const MaterialGraph& graph, const Material& material, int size);

// Any graph over a mesh's second set of uvs (an atlas without overlaps, such as project_uvs Smart
// writes): every triangle is filled from the graph at its points, read as the object at
// `world` (with its own `scale`) shows it, and the edges are grown outward a few texels.
GraphBake bake_graph_atlas(const MaterialGraph& graph, const Material& material, const Mesh& mesh, const glm::vec3& scale,
                           const glm::mat4& world, int size);

}  // namespace shapeword::ops

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/core/scene.hpp"

// Ready-made things built from simple shapes: trees, rocks, furniture and a photo-studio backdrop.
// Every result stands on the ground: its origin is the middle of its footprint at z = 0, so a
// location on the floor puts it on the floor. All parts share that origin. Generation is fully
// determined by the options, so the same seed always gives the same tree or rock. Invalid options
// throw std::invalid_argument.
namespace shapeword::ops {

// One piece with its own material; the first part is the root, the others hang from it.
struct GeneratedPart {
    std::string suffix;  // appended to the object's name ("" for the root), e.g. " crown"
    std::string kind;
    Mesh mesh;
    Material material;
};

// A lamp's light, relative to the root's origin.
struct GeneratedLight {
    std::string suffix;
    glm::vec3 position{0.0f};
    float power = 40.0f;
    glm::vec3 color{1.0f};
};

struct Generated {
    std::vector<GeneratedPart> parts;
    std::vector<GeneratedLight> lights;
};

enum class TreeStyle { Round, Pine, LowPoly, Bush, Houseplant };

struct TreeOptions {
    TreeStyle style = TreeStyle::Round;
    float height = 4.0f;  // meters, ground to top
    std::uint32_t seed = 1;
    std::optional<glm::vec3> trunk_color;  // linear RGB
    std::optional<glm::vec3> leaf_color;
    std::optional<glm::vec3> pot_color;  // houseplant only
    std::optional<float> bare_trunk;     // pine only: the share of its height without branches; more on a tall tree when unset
};
Generated make_tree(const TreeOptions& options);

struct RockOptions {
    float size = 1.0f;  // meters across its longest side
    bool faceted = false;
    std::uint32_t seed = 1;
    std::optional<glm::vec3> color;
};
Generated make_rock(const RockOptions& options);

enum class FurnitureKind {
    Table, Chair, Stool, Bench, Bookcase, Sofa, Armchair, TableLamp, FloorLamp, Crate,
    LoungeChair, Counter, Curtains, Cushion, Picture, Books
};

// Of tables, chairs, sofas and armchairs. Simple is straight blocks, as all furniture was before 2.0.
enum class FurnitureStyle { Modern, Simple, Classic };

// Default dimensions (x, y, z in meters) of each kind.
glm::vec3 default_dimensions(FurnitureKind kind);

struct FurnitureOptions {
    FurnitureKind kind = FurnitureKind::Table;
    std::optional<glm::vec3> dimensions;  // overall size; default_dimensions() when unset
    FurnitureStyle style = FurnitureStyle::Modern;
    std::optional<glm::vec3> color;         // the main material: wood, fabric or a lamp's base
    std::optional<glm::vec3> accent_color;  // cushions, lamp shades, tiles, a curtain rod
    bool light = true;                      // lamps: add a light under the shade
    std::uint32_t seed = 1;                 // books, pictures, throw cushions
    float filled = 0.0f;                    // bookcase: the share of its shelves with things on them
    int throw_cushions = 0;                 // sofa, armchair
    float splashback = 0.0f;                // counter: tiles this high above it, on a low wall of their own
    float drawn = 0.0f;                     // curtains: 0 open, 1 closed
};
Generated make_furniture(const FurnitureOptions& options);

struct BackdropOptions {
    float width = 4.0f;   // along X
    float depth = 3.0f;   // footprint along Y, floor plus curve
    float height = 2.5f;  // of the wall at the back (+Y)
    float radius = 0.8f;  // of the curve joining floor and wall
    std::optional<glm::vec3> color;
};
Generated make_backdrop(const BackdropOptions& options);

}  // namespace shapeword::ops

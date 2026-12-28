#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/core/scene.hpp"

// Bodies from a stick figure: joints with a size, each hanging from another, become one closed skin. Soft joints
// flow into each other, hard ones are pieces of their own (a robot's shin); colors and fur run from joint to joint
// and are painted over in soft-edged areas; mouths, nostrils and ears are carved; eyes sit in lids. The figure is
// written at rest, and each joint can be turned with all that hangs from it. The same options give the same body.
namespace shapeword::ops {

struct BodyJoint {
    std::string name;
    int from = -1;               // the joint it hangs from; the first one from none. Parents come before their children
    glm::vec3 at{0.0f};          // at rest, in the body's space
    glm::vec3 size{0.1f};        // across, along x, y and z
    float round = 1.0f;          // 1 an ellipsoid, 0 a box with soft edges
    std::optional<float> limb;   // thickness of the part between `from` and here; soft joints without: from size to size
    bool hard = false;           // a piece of its own
    float blend = 1.0f;          // how widely it flows into what it hangs from
    glm::vec3 turn{0.0f};        // degrees, XYZ; turns all that hangs from it too
    glm::vec3 color{0.5f};       // linear RGB
    glm::vec3 limb_color{0.5f};
    float fade = 0.6f;           // the share of the way from `from` over which its color takes over: 0 a sharp edge
    float fur = 0.0f;            // meters
    float roughness = 0.6f;
    float metallic = 0.0f;
    glm::vec3 glow{0.0f};
};

// An ellipsoid or a path of them, fixed to a joint: `at` as the figure is written, at rest.
struct BodyArea {
    int on = 0;
    std::vector<glm::vec3> at;
    glm::vec3 size{0.02f};
    glm::vec3 turn{0.0f};
    float soft = 0.3f;                 // 0 a sharp edge, 1 fades from the middle on
    std::optional<glm::vec3> color;    // marks: linear RGB
    std::optional<float> fur;          // marks: meters
};

struct BodyEye {
    int on = 0;
    glm::vec3 at{0.0f};
    float size = 0.02f;           // across the eyeball
    glm::vec3 look{0, -1, 0};
    glm::vec3 color{0.2f, 0.1f, 0.03f};
    float iris = 0.8f;            // the iris's share of what shows
    float open = 0.7f;            // the height of the opening as a share of its width; 0 no lids: a bare ball
    float tilt = 0.0f;            // degrees: the outer corner up
    bool slit = false;            // an upright pupil
};

// A thin skin stretched between joints, a fan from the first: wings, fins, webbed feet.
struct BodyWeb {
    std::vector<int> joints;
    float thick = 0.02f;
    std::optional<glm::vec3> color;  // linear RGB; without: the joints' own
};

struct BodyFur {
    std::size_t strands = 120'000;
    float lift = 0.35f;     // 0 lies flat, 1 stands
    float clump = 0.35f;
    float droop = 0.15f;
    float tips = 0.35f;     // how much lighter the tips are than the roots; below 0 darker
    float random = 0.5f;
    std::optional<int> flow_from;  // the joint the fur lies away from; without: the first one
};

struct BodyOptions {
    std::vector<BodyJoint> joints;
    std::vector<BodyArea> marks, carve;
    std::vector<BodyEye> eyes;
    std::vector<BodyWeb> webs;
    BodyFur fur;
    float detail = 0.0f;   // meters between points of the skin; 0 finds one
    int triangles = 0;     // at most so many in the skin; 0 as many as it takes
    float mottle = 0.0f;   // uneven color, 0 to 1
    bool weights = false;  // make skin weights for bones
    bool draft = false;    // coarser and faster: for small pictures
    std::uint32_t seed = 1;
};

struct BodyBone {
    std::string name;  // the joint it starts at
    int parent = -1;   // into the list
    glm::vec3 head{0.0f}, tail{0.0f};
};

struct Body {
    Mesh skin;
    Material material;
    std::optional<Mesh> eyes;
    Material eye_material;
    std::optional<Mesh> fur;
    Material fur_material;
    std::size_t strands = 0;
    std::vector<BodyBone> bones;
    // With `weights`, one per vertex: into `bones`.
    std::vector<std::array<std::uint16_t, 4>> skin_joints, eye_joints, fur_joints;
    std::vector<glm::vec4> skin_weights, eye_weights, fur_weights;
    std::size_t pieces = 0;
    std::vector<std::string> warnings;
};

constexpr std::size_t kMaxBodyJoints = 400;

// Throws std::invalid_argument for options that make no body.
Body make_body(const BodyOptions& options);

}  // namespace shapeword::ops

#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

namespace shapeword {

using ObjectId = std::uint64_t;

enum class ModifierType { Array, Mirror, Bevel, Boolean, Subdivision, Bend, Twist, Taper, Displace, Solidify, UvProject, Conform, Weld, Decimate, Remesh };
enum class BooleanMode { Union, Difference, Intersect };

// One step of an object's non-destructive modifier stack. The object's own mesh is never
// changed; the stack is re-evaluated from it whenever an input changes.
//
// Modifiers work in the object's "sized" frame: its own axes (they follow its rotation) with its
// scale already applied, so every distance is in meters no matter how the object is scaled.
// Only the fields of the modifier's type are used.
struct Modifier {
    std::string name;
    ModifierType type = ModifierType::Array;
    bool enabled = true;

    // Array: `count` copies, each `offset` meters further along the object's axes.
    int count = 2;
    glm::vec3 offset{0.0f};

    // Radial array: each copy also turned a further step about the world `radial_axis` through
    // `center`; `radial_angle` is the whole sweep in degrees (360: a closed ring). 0: straight.
    float radial_angle = 0.0f;
    int radial_axis = 2;
    bool array_merge = false;  // join the copies where they touch

    // Mirror: adds the mirror image across world planes through `center`, one per enabled axis.
    std::array<bool, 3> axes{true, false, false};
    glm::vec3 center{0.0f};
    bool mirror_merge = true;  // join the halves along the plane, so the seam shades smoothly
    bool bisect = false;       // first cut away what lies across the plane

    // Bevel: rounds edges sharper than `angle` degrees with radius `width` meters
    // (`segments` 1 gives a flat chamfer).
    float width = 0.02f;
    int segments = 3;
    float angle = 30.0f;
    float profile = 0.5f;  // 0.5 round, 0.25 chamfer, toward 1 square, toward 0 hollowed in
    int bevel_along = -1;  // only edges running along this axis of the object (0 x, 1 y, 2 z; -1 any)
    bool bevel_within = false;  // only edges inside the box from within_low to within_high (object's own space, in meters)
    glm::vec3 within_low{0.0f}, within_high{0.0f};

    // Subdivision: Catmull-Clark smoothing, each level splitting every face into four.
    int levels = 2;
    bool simple = false;         // only split faces, keeping the shape
    float crease = 0.0f;         // 0..1: edges sharper than crease_angle stay sharp (1: for ever)
    float crease_angle = 30.0f;

    // Boolean: combines with another object as it currently is in the scene.
    BooleanMode operation = BooleanMode::Difference;
    ObjectId tool = 0;  // also conform's target

    // Conform: lays the shape onto the `tool` object along the world `direction`, `gap` meters short.
    glm::vec3 direction{0.0f, 0.0f, -1.0f};
    float gap = 0.0f;

    // Bend, twist and taper work along `deform_axis` (0 x, 1 y, 2 z) from the low end of the shape,
    // which stays put, to the high end. Bend curves it by `deform_angle` degrees toward `bend_toward`;
    // twist turns its slices by up to `deform_angle` degrees; taper scales them to `taper` at the top.
    int deform_axis = 2;
    float deform_angle = 90.0f;
    int bend_toward = 0;
    float taper = 0.5f;

    // Displace: moves the surface along its normals by up to `strength` meters with noise whose
    // bumps are `noise_size` meters across; `seed` picks the pattern.
    float strength = 0.1f;
    float noise_size = 0.5f;
    int seed = 0;
    int displace_axis = -1;  // -1: along the normals; 0..2: along that axis of the object
    float midlevel = 0.5f;   // the noise value that stays put: 0 only pushes out, 1 only in

    // Solidify: gives the surface `thickness` meters, growing against its normals.
    float thickness = 0.02f;

    // Weld: merges vertices closer than `merge_distance` meters.
    float merge_distance = 0.0001f;
    // Decimate: keeps `ratio` of the triangles.
    float ratio = 0.5f;
    // Remesh: rebuilds the surface from cells `voxel_size` meters across.
    float voxel_size = 0.05f;

    // UV project: texture coordinates by `uv_projection` (0 box, 1 plane, 2 cylinder, 3 sphere,
    // 4 smart, 5 unwrap) around or along `deform_axis`; box and plane repeat every `uv_tile` meters when
    // it is > 0. Unwrap cuts seams along edges sharper than `uv_seam_angle` degrees and along
    // `uv_seams`, paths of points in the object's own coordinates (before its scale).
    int uv_projection = 4;
    float uv_tile = 0.0f;
    int uv_set = 1;  // the set written: 1 the first (Mesh::uvs), 2 the second (Mesh::uvs2), the other kept
    float uv_seam_angle = 60.0f;
    std::vector<std::vector<glm::vec3>> uv_seams;

    // Evaluation feedback, not input: why the modifier was skipped, and the bevel width
    // actually used when `width` had to be reduced to fit the geometry.
    std::string error;
    float used_width = 0.0f;
    bool operator==(const Modifier&) const = default;
};

const char* to_string(ModifierType type);
const char* to_string(BooleanMode mode);

}  // namespace shapeword

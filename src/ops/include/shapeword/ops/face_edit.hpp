#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {

// A surface split into flat faces: triangles that lie in one plane and share edges form one face,
// the way a box has six faces and a cylinder a top, a bottom and one face per side strip.
struct FaceMesh {
    SharedVertexMesh geometry;
    std::vector<std::uint32_t> face_of;  // per triangle, the face it belongs to
    std::vector<glm::vec3> normal;       // per face, unit length
    std::vector<glm::vec3> center;       // per face, area-weighted
    std::vector<float> area;             // per face
    // Per triangle corner k, the triangle across its edge from corner k to corner k + 1, or none
    // (an open edge, or one where more than two triangles meet).
    std::vector<std::uint32_t> neighbour;
    bool closed = false;    // every edge has exactly two triangles
    bool manifold = true;   // no edge has more than two

    std::size_t face_count() const { return normal.size(); }
};

// Groups the triangles of `geometry` into flat faces (neighbours within `angle_degrees` of the
// face's first triangle and in its plane).
FaceMesh flat_faces(SharedVertexMesh geometry, float angle_degrees = 1.0f);

// Which faces to pick. Every condition given must hold; none given picks every face.
struct FaceQuery {
    std::optional<glm::vec3> facing;  // faces whose normal is within `angle` degrees of this direction
    float angle = 20.0f;
    std::optional<Bounds> within;     // faces whose center lies in this box
    std::optional<glm::vec3> at;      // only the one face nearest to this point
    bool outermost = false;           // with `facing`: only the faces farthest along it
};

// One flag per face of `faces`.
std::vector<bool> select_faces(const FaceMesh& faces, const FaceQuery& query);

// What to do to the picked faces, in this order: grid, inset, extrude, scale, move.
struct FaceEdit {
    // Split each picked face (it must have four corners) into this many columns across its width
    // (its bottom edge on a wall, its x-most edge on a level face) and rows up its height; each cell
    // is then edited on its own, as with `individual`: a wall of windows, a chest of drawers.
    int columns = 1;
    int rows = 1;
    float inset = 0.0f;     // meters: a border this wide is cut around the faces, which shrink inside it
    float extrude = 0.0f;   // meters along the faces' normals; walls join the moved faces to the rest
    glm::vec3 scale{1.0f};  // about each group's center
    glm::vec3 move{0.0f};   // meters
    // Each flat face on its own (its own border, its own walls, its own center) instead of
    // touching faces moving together as one region.
    bool individual = false;
};

struct FaceEditResult {
    SharedVertexMesh geometry;
    // The picked faces where they ended up: the inner faces of an inset, the far end of an extrusion.
    std::size_t triangles = 0;
    float area = 0.0f;
    glm::vec3 center{0.0f};
    glm::vec3 normal{0.0f};  // average facing, unit length; zero when the faces face every way
    bool closed = false;  // the result is a closed surface
    std::vector<std::string> warnings;
};

// Edits the faces flagged in `selected`. Throws std::invalid_argument when the edit cannot be made,
// such as an inset wider than the faces (the message says how wide one can be).
FaceEditResult edit_faces(const FaceMesh& faces, const std::vector<bool>& selected, const FaceEdit& edit);

}  // namespace shapeword::ops

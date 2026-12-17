#include "shapeword/ops/boolean.hpp"

#include <stdexcept>
#include <string>

#include <manifold/manifold.h>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

manifold::Manifold to_manifold(const Mesh& mesh, const char* which) {
    const SharedVertexMesh geometry = weld(mesh);
    manifold::MeshGL gl;
    gl.numProp = 3;
    gl.vertProperties.reserve(geometry.positions.size() * 3);
    for (const glm::vec3& p : geometry.positions) {
        gl.vertProperties.insert(gl.vertProperties.end(), {p.x, p.y, p.z});
    }
    gl.triVerts = geometry.indices;

    manifold::Manifold solid(gl);
    switch (solid.Status()) {
        case manifold::Manifold::Error::NoError:
            return solid;
        case manifold::Manifold::Error::NotManifold:
            throw std::invalid_argument(std::string("the ") + which +
                                        " object is not a closed solid (it has holes or open edges, like a plane), "
                                        "so it cannot be used in a boolean");
        case manifold::Manifold::Error::NonFiniteVertex:
            throw std::invalid_argument(std::string("the ") + which + " object has invalid coordinates");
        default:
            throw std::invalid_argument(std::string("the ") + which + " object could not be used in a boolean (code " +
                                        std::to_string(static_cast<int>(solid.Status())) + ")");
    }
}

}  // namespace

Mesh boolean(const Mesh& first, const std::vector<Mesh>& tools, BooleanOp op, bool allow_empty, std::size_t* bad_tool) {
    if (first.indices.empty() && allow_empty) {
        if (op != BooleanOp::Union || tools.empty()) return Mesh{};
        if (tools.size() == 1) return tools.front();
        const std::vector<Mesh> rest(tools.begin() + 1, tools.end());
        return boolean(tools.front(), rest, op, allow_empty, bad_tool);
    }
    std::vector<manifold::Manifold> solids;
    solids.reserve(tools.size() + 1);
    if (bad_tool) *bad_tool = static_cast<std::size_t>(-1);
    solids.push_back(to_manifold(first, "first"));
    for (std::size_t i = 0; i < tools.size(); ++i) {
        if (bad_tool) *bad_tool = i;
        solids.push_back(to_manifold(tools[i], "second"));
    }
    const manifold::OpType type = op == BooleanOp::Union        ? manifold::OpType::Add
                                  : op == BooleanOp::Difference ? manifold::OpType::Subtract
                                                                : manifold::OpType::Intersect;
    // Difference with BatchBoolean subtracts every later solid from the first one.
    const manifold::MeshGL out =
        (solids.size() == 2 ? solids[0].Boolean(solids[1], type) : manifold::Manifold::BatchBoolean(solids, type)).GetMeshGL();
    if (out.NumTri() == 0) {
        if (allow_empty) return Mesh{};
        throw std::invalid_argument(op == BooleanOp::Intersection
                                        ? "the result is empty: the objects do not overlap"
                                        : "the result is empty: the cutting objects cover the whole target");
    }

    SharedVertexMesh result;
    const std::size_t stride = out.numProp;
    result.positions.reserve(out.NumVert());
    for (std::size_t v = 0; v < out.NumVert(); ++v) {
        result.positions.emplace_back(out.vertProperties[v * stride], out.vertProperties[v * stride + 1],
                                      out.vertProperties[v * stride + 2]);
    }
    result.indices = out.triVerts;
    return with_auto_smooth_normals(result);
}

Mesh boolean(const Mesh& first, const Mesh& second, BooleanOp op, bool allow_empty) {
    return boolean(first, std::vector<Mesh>{second}, op, allow_empty);
}

}  // namespace shapeword::ops

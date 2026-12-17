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

Mesh boolean(const Mesh& first, const Mesh& second, BooleanOp op, bool allow_empty) {
    if (first.indices.empty() && allow_empty) {
        return op == BooleanOp::Union ? second : Mesh{};
    }
    const manifold::Manifold a = to_manifold(first, "first");
    const manifold::Manifold b = to_manifold(second, "second");
    const manifold::OpType type = op == BooleanOp::Union        ? manifold::OpType::Add
                                  : op == BooleanOp::Difference ? manifold::OpType::Subtract
                                                                : manifold::OpType::Intersect;
    const manifold::MeshGL out = a.Boolean(b, type).GetMeshGL();
    if (out.NumTri() == 0) {
        if (allow_empty) return Mesh{};
        throw std::invalid_argument(op == BooleanOp::Intersection
                                        ? "the result is empty: the objects do not overlap"
                                        : "the result is empty: the cutting objects cover the whole target");
    }

    SharedVertexMesh result;
    const std::size_t stride = out.numProp;
    for (std::size_t v = 0; v < out.NumVert(); ++v) {
        result.positions.emplace_back(out.vertProperties[v * stride], out.vertProperties[v * stride + 1],
                                      out.vertProperties[v * stride + 2]);
    }
    result.indices = out.triVerts;
    return with_auto_smooth_normals(result);
}

}  // namespace shapeword::ops

#include "shapeword/ops/boolean.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <manifold/manifold.h>

#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

bool has_uvs(const Mesh& mesh) { return !mesh.uvs.empty() && mesh.uvs.size() == mesh.positions.size(); }
bool has_uvs2(const Mesh& mesh) { return !mesh.uvs2.empty() && mesh.uvs2.size() == mesh.positions.size(); }

// With `uvs`, every vertex carries texture coordinates too (0, 0 where the mesh has none), and a
// vertex where they differ between faces (a seam) is split, the halves joined through the merge
// lists; Manifold then carries them through the cut, interpolated on the new edges. With `uvs2`
// the second set goes along the same way.
manifold::Manifold to_manifold(const Mesh& mesh, const char* which, bool uvs, bool uvs2) {
    std::vector<std::uint32_t> kept;
    const SharedVertexMesh geometry = weld(mesh, &kept);
    manifold::MeshGL gl;
    const std::size_t stride = uvs2 ? 7 : uvs ? 5 : 3;
    gl.numProp = static_cast<std::uint32_t>(stride);
    if (!uvs) {
        gl.vertProperties.reserve(geometry.positions.size() * 3);
        for (const glm::vec3& p : geometry.positions) {
            gl.vertProperties.insert(gl.vertProperties.end(), {p.x, p.y, p.z});
        }
        gl.triVerts = geometry.indices;
    } else {
        const bool own = has_uvs(mesh), own2 = has_uvs2(mesh);
        std::vector<std::vector<std::pair<glm::vec4, std::uint32_t>>> copies(geometry.positions.size());
        gl.triVerts.reserve(geometry.indices.size());
        for (std::size_t c = 0; c < geometry.indices.size(); ++c) {
            const std::uint32_t v = geometry.indices[c];
            const std::uint32_t corner = mesh.indices[3 * kept[c / 3] + c % 3];
            const glm::vec2 uv = own ? mesh.uvs[corner] : glm::vec2(0.0f);
            const glm::vec2 uv2 = uvs2 && own2 ? mesh.uvs2[corner] : glm::vec2(0.0f);
            const glm::vec4 key(uv, uv2);
            std::uint32_t index = UINT32_MAX;
            for (const auto& [seen, i] : copies[v]) {
                if (seen == key) index = i;
            }
            if (index == UINT32_MAX) {
                index = static_cast<std::uint32_t>(gl.vertProperties.size() / stride);
                const glm::vec3& p = geometry.positions[v];
                gl.vertProperties.insert(gl.vertProperties.end(), {p.x, p.y, p.z, uv.x, uv.y});
                if (uvs2) gl.vertProperties.insert(gl.vertProperties.end(), {uv2.x, uv2.y});
                if (!copies[v].empty()) {
                    gl.mergeFromVert.push_back(index);
                    gl.mergeToVert.push_back(copies[v].front().second);
                }
                copies[v].push_back({key, index});
            }
            gl.triVerts.push_back(index);
        }
    }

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
    // Texture coordinates go through when the first object has them (a cut in a textured crate
    // keeps its texture; the cut faces get the tool's, or none).
    const bool uvs = has_uvs(first), uvs2 = uvs && has_uvs2(first);
    solids.push_back(to_manifold(first, "first", uvs, uvs2));
    for (std::size_t i = 0; i < tools.size(); ++i) {
        if (bad_tool) *bad_tool = i;
        solids.push_back(to_manifold(tools[i], "second", uvs, uvs2));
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

    const std::size_t stride = out.numProp;
    if (uvs && stride >= 5) {
        Mesh textured;
        textured.positions.reserve(out.NumVert());
        textured.uvs.reserve(out.NumVert());
        for (std::size_t v = 0; v < out.NumVert(); ++v) {
            const float* p = out.vertProperties.data() + v * stride;
            textured.positions.emplace_back(p[0], p[1], p[2]);
            textured.uvs.emplace_back(p[3], p[4]);
            if (uvs2 && stride >= 7) textured.uvs2.emplace_back(p[5], p[6]);
        }
        textured.indices = out.triVerts;
        return smooth_shaded(textured, 40.0f);  // normals across the texture seams
    }
    SharedVertexMesh result;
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

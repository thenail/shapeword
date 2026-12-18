#include "shapeword/ops/tangents.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <mikktspace.h>

namespace shapeword::ops {
namespace {

struct Context {
    const Mesh* mesh;
    std::vector<glm::vec4>* out;
};

const Mesh& mesh_of(const SMikkTSpaceContext* c) { return *static_cast<const Context*>(c->m_pUserData)->mesh; }

std::size_t corner(const SMikkTSpaceContext* c, int face, int vertex) {
    return mesh_of(c).indices[3 * static_cast<std::size_t>(face) + static_cast<std::size_t>(vertex)];
}

int faces(const SMikkTSpaceContext* c) { return static_cast<int>(mesh_of(c).indices.size() / 3); }
int vertices_of_face(const SMikkTSpaceContext*, int) { return 3; }

void position(const SMikkTSpaceContext* c, float out[], int face, int vertex) {
    const glm::vec3& p = mesh_of(c).positions[corner(c, face, vertex)];
    out[0] = p.x;
    out[1] = p.y;
    out[2] = p.z;
}

void normal(const SMikkTSpaceContext* c, float out[], int face, int vertex) {
    const glm::vec3& n = mesh_of(c).normals[corner(c, face, vertex)];
    out[0] = n.x;
    out[1] = n.y;
    out[2] = n.z;
}

void texcoord(const SMikkTSpaceContext* c, float out[], int face, int vertex) {
    // glTF's v runs down the image; MikkTSpace (like Blender) works with v up the image.
    const glm::vec2& uv = mesh_of(c).uvs[corner(c, face, vertex)];
    out[0] = uv.x;
    out[1] = 1.0f - uv.y;
}

void tangent(const SMikkTSpaceContext* c, const float t[], float sign, int face, int vertex) {
    (*static_cast<const Context*>(c->m_pUserData)->out)[3 * static_cast<std::size_t>(face) + static_cast<std::size_t>(vertex)] =
        glm::vec4(t[0], t[1], t[2], sign);
}

}  // namespace

std::vector<glm::vec4> mikk_tangents(const Mesh& mesh) {
    if (mesh.uvs.size() != mesh.positions.size() || mesh.normals.size() != mesh.positions.size() || mesh.indices.empty()) return {};
    std::vector<glm::vec4> out(mesh.indices.size(), glm::vec4(1.0f, 0.0f, 0.0f, 1.0f));
    Context context{&mesh, &out};
    SMikkTSpaceInterface interface{};
    interface.m_getNumFaces = faces;
    interface.m_getNumVerticesOfFace = vertices_of_face;
    interface.m_getPosition = position;
    interface.m_getNormal = normal;
    interface.m_getTexCoord = texcoord;
    interface.m_setTSpaceBasic = tangent;
    SMikkTSpaceContext mikk{&interface, &context};
    genTangSpaceDefault(&mikk);
    return out;
}

namespace {

// A 64-bit hash of everything MikkTSpace reads, 8 bytes at a time.
std::uint64_t content_hash(const Mesh& mesh) {
    std::uint64_t h = 0x9E3779B97F4A7C15ull;
    const auto mix = [&h](const void* data, std::size_t bytes) {
        const auto* p = static_cast<const unsigned char*>(data);
        std::size_t i = 0;
        for (; i + 8 <= bytes; i += 8) {
            std::uint64_t word;
            std::memcpy(&word, p + i, 8);
            h = (h ^ word) * 0xFF51AFD7ED558CCDull;
            h ^= h >> 32;
        }
        std::uint64_t tail = bytes;
        std::memcpy(&tail, p + i, bytes - i);
        h = (h ^ tail) * 0xC4CEB9FE1A85EC53ull;
        h ^= h >> 29;
    };
    mix(mesh.positions.data(), mesh.positions.size() * sizeof(glm::vec3));
    mix(mesh.normals.data(), mesh.normals.size() * sizeof(glm::vec3));
    mix(mesh.uvs.data(), mesh.uvs.size() * sizeof(glm::vec2));
    mix(mesh.indices.data(), mesh.indices.size() * sizeof(mesh.indices[0]));
    return h;
}

}  // namespace

std::shared_ptr<const std::vector<glm::vec4>> shared_mikk_tangents(const Mesh& mesh) {
    struct Entry {
        std::size_t vertices = 0, corners = 0;
        std::shared_ptr<const std::vector<glm::vec4>> frames;
        std::uint64_t used = 0;
    };
    static std::mutex lock;
    static std::unordered_map<std::uint64_t, Entry> cache;
    static std::uint64_t clock = 0;
    constexpr std::size_t kMaxCorners = 8'000'000;
    const std::uint64_t key = content_hash(mesh);
    {
        std::lock_guard guard(lock);
        auto it = cache.find(key);
        if (it != cache.end() && it->second.vertices == mesh.positions.size() && it->second.corners == mesh.indices.size()) {
            it->second.used = ++clock;
            return it->second.frames;
        }
    }
    auto frames = std::make_shared<const std::vector<glm::vec4>>(mikk_tangents(mesh));
    std::lock_guard guard(lock);
    cache.erase(key);
    std::size_t corners = frames->size();
    for (const auto& [k, entry] : cache) corners += entry.frames->size();
    while (corners > kMaxCorners && !cache.empty()) {
        auto oldest = cache.begin();
        for (auto it = cache.begin(); it != cache.end(); ++it) {
            if (it->second.used < oldest->second.used) oldest = it;
        }
        corners -= oldest->second.frames->size();
        cache.erase(oldest);
    }
    if (frames->size() <= kMaxCorners) cache[key] = Entry{mesh.positions.size(), mesh.indices.size(), frames, ++clock};
    return frames;
}

}  // namespace shapeword::ops

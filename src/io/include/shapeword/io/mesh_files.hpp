#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "shapeword/core/scene.hpp"
#include "shapeword/io/gltf.hpp"

namespace shapeword::io {

// What an STL or OBJ export wrote, in the file's units.
struct MeshExportStats {
    std::size_t objects = 0;
    std::size_t triangles = 0;
    Bounds bounds;                        // of everything written
    std::vector<std::string> open_parts;  // objects whose surface has holes (not watertight)
};

// The objects an STL or OBJ export of `objects` writes: those with a surface among them and their
// visible children (all visible mesh objects if `objects` is empty). Throws std::invalid_argument if
// there are none.
std::vector<ObjectId> exported_parts(const Scene& scene, const std::vector<ObjectId>& objects);

// Binary STL of the given objects (all visible mesh objects if empty), as shown (modifiers applied)
// and placed in the world, Z up, every coordinate multiplied by `scale` (1000 writes millimeters).
// Throws std::invalid_argument if there is nothing to export.
std::vector<std::uint8_t> export_stl(const Scene& scene, const std::vector<ObjectId>& objects, float scale,
                                     MeshExportStats* stats = nullptr);

struct ObjFiles {
    std::string obj;
    std::string mtl;
    std::vector<std::pair<std::string, std::vector<std::uint8_t>>> images;  // file name, bytes
};

// Wavefront OBJ with an MTL material library named `mtl_name` and the image files it refers to,
// named after `stem`. Y up like Blender's OBJ export; texture coordinates when the meshes have them.
// Each object is an 'o' with its own material (color, roughness, metallic, glow, glass).
ObjFiles export_obj(const Scene& scene, const std::vector<ObjectId>& objects, float scale, const std::string& stem,
                    MeshExportStats* stats = nullptr);

// Reads a file next to the one being imported (an MTL library, a texture); throws if it may not.
using SiblingLoader = std::function<std::vector<std::uint8_t>(const std::string& name)>;

// Reads a Wavefront OBJ (untrusted: every index and count is checked). Each 'o' (or 'g') becomes an
// object, split further where the material changes; polygons are fanned into triangles; Y up is
// turned into Z up; each object's origin is the middle of its bounds. Materials come from the
// 'mtllib' files and textures (map_Kd) through `load_sibling`. Throws std::invalid_argument.
ImportResult import_obj(const std::vector<std::uint8_t>& file, const SiblingLoader& load_sibling,
                        std::size_t max_vertices = 4'000'000);

// Reads a PLY (Stanford triangle format: ASCII or binary, either byte order; untrusted). One object,
// taken as Z up and in meters as Blender reads it, origin in the middle of its bounds. Polygons are
// fanned or ear-clipped, triangle strips (element tristrips) unrolled; the file's normals are kept
// when every vertex has a usable one. Texture coordinates (s t, u v) and the picture a "comment
// TextureFile" names (through `load_sibling`, which may be empty) are kept; vertex or face colors
// become a palette picture. Edges, points and other elements are skipped. Throws std::invalid_argument.
ImportResult import_ply(const std::vector<std::uint8_t>& file, const std::string& name, const SiblingLoader& load_sibling,
                        std::size_t max_vertices = 4'000'000);

// Reads a binary or ASCII STL (untrusted). One object, origin in the middle of its bounds, with
// smooth normals where faces meet at less than 40 degrees and crisp edges elsewhere.
ImportResult import_stl(const std::vector<std::uint8_t>& file, const std::string& name,
                        std::size_t max_triangles = 8'000'000);

}  // namespace shapeword::io

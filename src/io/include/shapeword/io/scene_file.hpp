#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "shapeword/core/scene.hpp"

namespace shapeword::io {

inline constexpr std::uint32_t kSceneFormatVersion = 1;
inline constexpr std::size_t kMaxSceneFileBytes = 1024ull * 1024 * 1024;  // 1 GB

// Writes everything needed to continue working on a scene: every object with its own mesh,
// modifiers, material (images embedded as their original files), light, camera and animation, plus
// the environment, the active camera and the current time. Modifier results are not stored; they are
// evaluated again after loading. Meshes and images shared by several objects are stored once.
//
// Layout: "SWSC", format version (u32), JSON length (u64), JSON, binary length (u64), binary.
// All numbers are little-endian; the JSON refers to byte ranges of the binary part.
std::vector<std::uint8_t> save_scene(const Scene& scene, const std::string& generator);

struct LoadedScene {
    Scene scene;
    std::vector<std::string> warnings;  // e.g. an image that could not be decoded
};

// Reads a file written by save_scene. The file is untrusted: sizes, ranges, indices and values are
// all checked, and meshes are validated. Throws std::invalid_argument describing the problem.
LoadedScene load_scene(const std::vector<std::uint8_t>& file);

// The same scene as a folder to keep in version control: `description` is the JSON as text, laid out one
// field a line, and each mesh, picture and other block of data is a file of its own under the name of its
// content, so a change to one object is a small change to the text.
struct SceneFolder {
    std::string description;                                  // scene.json
    std::map<std::string, std::vector<std::uint8_t>> assets;  // assets/<name>
};
SceneFolder save_scene_folder(const Scene& scene, const std::string& generator);

// Reads it back. `asset` gives the bytes of an asset by name (32 hexadecimal digits, checked before the
// call). Everything is as untrusted as a file, and goes through the same checks.
LoadedScene load_scene_folder(const std::string& description, const std::function<std::vector<std::uint8_t>(const std::string&)>& asset);

// Mirrors a scene to another process, such as the live viewer. Each update describes the scene as
// shown: modifier results take the place of the meshes and their modifiers. Meshes, images and the
// sky picture that the reader already has from the previous update are referred to by number instead
// of being sent again, so an update after a small change is small. Updates must be read in the order
// they were written, by one LiveSceneReader per writer.
class LiveSceneWriter {
public:
    LiveSceneWriter();
    ~LiveSceneWriter();
    LiveSceneWriter(const LiveSceneWriter&) = delete;
    LiveSceneWriter& operator=(const LiveSceneWriter&) = delete;

    std::vector<std::uint8_t> write(const Scene& scene);

    struct State;

private:
    std::unique_ptr<State> state_;
};

class LiveSceneReader {
public:
    LiveSceneReader();
    ~LiveSceneReader();
    LiveSceneReader(const LiveSceneReader&) = delete;
    LiveSceneReader& operator=(const LiveSceneReader&) = delete;

    // The update is untrusted and checked like a scene file. Throws std::invalid_argument; after
    // that the reader no longer matches its writer and both must start again.
    LoadedScene read(const std::vector<std::uint8_t>& update);

    struct State;

private:
    std::unique_ptr<State> state_;
};

}  // namespace shapeword::io

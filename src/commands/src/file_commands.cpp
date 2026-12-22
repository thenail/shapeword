#include <cctype>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"

namespace shapeword::detail {
namespace {

constexpr const char* kExtension = ".shapeword";

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// Resolves a scene file path: it must end in .shapeword; relative paths start in `directory`.
std::filesystem::path scene_path(const std::filesystem::path& directory, const std::string& text) {
    if (text.empty()) throw std::invalid_argument("'path' must not be empty");
    std::filesystem::path path(std::u8string(text.begin(), text.end()));
    std::string extension = utf8(path.extension());
    for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (extension != kExtension) throw std::invalid_argument("'path' must end in .shapeword, e.g. \"kitchen.shapeword\"");
    if (path.is_relative()) path = directory / path;
    return std::filesystem::absolute(path).lexically_normal();
}

bool same_file(const std::filesystem::path& a, const std::filesystem::path& b) {
    if (a.empty() || b.empty()) return false;
    std::error_code error;
    if (std::filesystem::equivalent(a, b, error)) return true;
    return a.lexically_normal() == b.lexically_normal();
}

std::vector<std::uint8_t> read_scene_file(const std::filesystem::path& path) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error)) throw std::invalid_argument("there is no file '" + utf8(path) + "'");
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) throw std::invalid_argument("cannot read '" + utf8(path) + "': " + error.message());
    if (size > io::kMaxSceneFileBytes) throw std::invalid_argument("'" + utf8(path) + "' is larger than 1 GB");
    std::ifstream in(path, std::ios::binary);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size));
    if (!in) throw std::invalid_argument("cannot read '" + utf8(path) + "'");
    return bytes;
}

// Writes next to the target first and then replaces it, so a failed save never leaves half a file.
void write_atomically(const std::filesystem::path& path, const std::vector<std::uint8_t>& bytes) {
    std::filesystem::path temporary = path;
    temporary += ".saving";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        out.close();
        if (!out) {
            std::error_code ignored;
            std::filesystem::remove(temporary, ignored);
            throw std::runtime_error("could not write '" + utf8(path) + "'");
        }
    }
    std::error_code error;
    std::filesystem::rename(temporary, path, error);
    if (error) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw std::runtime_error("could not replace '" + utf8(path) + "': " + error.message());
    }
}

constexpr const char* kDescription = "scene.json";
constexpr std::uintmax_t kMaxDescriptionBytes = 512ull * 1024 * 1024;

bool is_asset_name(const std::string& name) { return name.size() == 32 && name.find_first_not_of("0123456789abcdef") == std::string::npos; }

// A scene as a folder: scene.json and assets/. The assets come first and the text last, so a failed save
// leaves the scene that was there; then the assets nothing uses any more go. Returns the bytes in all.
std::size_t save_folder(const std::filesystem::path& path, const Scene& scene) {
    const io::SceneFolder folder = io::save_scene_folder(scene, "Shapeword");
    const std::filesystem::path assets = path / "assets";
    std::error_code error;
    std::filesystem::create_directories(assets, error);
    if (error) throw std::runtime_error("could not make the folder '" + utf8(assets) + "': " + error.message());
    std::size_t bytes = folder.description.size();
    for (const auto& [name, data] : folder.assets) {
        bytes += data.size();
        // Named by its content: one that is there already is the same.
        if (std::filesystem::is_regular_file(assets / name, error) && std::filesystem::file_size(assets / name, error) == data.size()) continue;
        write_atomically(assets / name, data);
    }
    write_atomically(path / kDescription, {folder.description.begin(), folder.description.end()});
    std::vector<std::filesystem::path> unused;
    for (std::filesystem::directory_iterator it(assets, error), end; !error && it != end; it.increment(error)) {
        const std::string name = utf8(it->path().filename());
        if (is_asset_name(name) && folder.assets.count(name) == 0) unused.push_back(it->path());
    }
    for (const std::filesystem::path& file : unused) std::filesystem::remove(file, error);
    return bytes;
}

io::LoadedScene open_folder(const std::filesystem::path& path) {
    std::error_code error;
    if (std::filesystem::file_size(path / kDescription, error) > kMaxDescriptionBytes && !error) throw std::invalid_argument("'scene.json' is too large");
    const std::vector<std::uint8_t> text = read_scene_file(path / kDescription);
    return io::load_scene_folder(std::string(text.begin(), text.end()), [&](const std::string& name) { return read_scene_file(path / "assets" / name); });
}

}  // namespace

void register_file_commands(CommandProcessor& processor) {
    {
        CommandSpec c;
        c.name = "save_scene";
        c.description =
            "Save the whole scene to a .shapeword file so work can be continued later with open_scene: every "
            "object with its shape, modifiers, material and images, lights, cameras, environment and animation. "
            "Without 'path' it saves to the file last saved or opened. Saving over another existing file needs "
            "overwrite: true. A relative path is saved in Shapeword's working directory. (For other programs, "
            "use export_gltf instead.) folder: true saves it as a folder instead, to keep in git: scene.json, text with "
            "each object apart, and the meshes and pictures as files that change only when they do.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "File path ending in .shapeword, e.g. \"kitchen.shapeword\". Default: the scene's current file."},
                "overwrite": {"type": "boolean", "description": "Replace an existing file other than the scene's own. Default false."},
                "folder": {"type": "boolean", "description": "Save as a folder of that name. Default: as the scene was last saved."}
            },
            "additionalProperties": false
        })");
        c.read_only = true;  // writes a file but does not change the scene
        c.run = [&processor](Scene& scene, const json& args) {
            std::filesystem::path path;
            if (args.contains("path")) {
                path = scene_path(processor.export_directory(), required_string(args, "path"));
            } else if (!processor.scene_file().empty()) {
                path = processor.scene_file();
            } else {
                throw std::invalid_argument("the scene has not been saved yet; give a 'path' such as \"scene.shapeword\"");
            }
            bool overwrite = false;
            if (args.contains("overwrite")) {
                if (!args.at("overwrite").is_boolean()) throw std::invalid_argument("'overwrite' must be true or false");
                overwrite = args.at("overwrite").get<bool>();
            }
            std::error_code error;
            if (std::filesystem::exists(path, error) && !overwrite && !same_file(path, processor.scene_file())) {
                throw std::invalid_argument("'" + utf8(path) + "' already exists; pass overwrite: true to replace it");
            }
            if (!std::filesystem::is_directory(path.parent_path(), error)) {
                throw std::invalid_argument("the folder '" + utf8(path.parent_path()) + "' does not exist");
            }
            const bool is_folder = std::filesystem::is_directory(path, error);
            const bool there = std::filesystem::exists(path, error);
            bool folder = is_folder;
            if (args.contains("folder")) {
                if (!args.at("folder").is_boolean()) throw std::invalid_argument("'folder' must be true or false");
                folder = args.at("folder").get<bool>();
            }
            if (there && folder != is_folder) {
                throw std::invalid_argument("'" + utf8(path) + "' is a " + (is_folder ? "folder" : "file") + ": give another path to save a " + (folder ? "folder" : "file"));
            }
            if (is_folder && !std::filesystem::exists(path / kDescription, error) && !std::filesystem::is_empty(path, error)) {
                throw std::invalid_argument("'" + utf8(path) + "' is a folder with other things in it; give another path");
            }
            std::size_t size = 0;
            if (folder) {
                size = save_folder(path, scene);
            } else {
                const std::vector<std::uint8_t> bytes = io::save_scene(scene, "Shapeword");
                write_atomically(path, bytes);
                size = bytes.size();
            }
            processor.mark_saved(path);
            json result = {{"path", utf8(path)}, {"bytes", size}, {"object_count", scene.objects().size()}};
            if (folder) result["folder"] = true;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
    {
        CommandSpec c;
        c.name = "open_scene";
        c.description =
            "Replace the current scene with one saved in a .shapeword file. The current scene is not saved "
            "first (save_scene it if it matters), but undo brings it back. A relative path is read from "
            "Shapeword's working directory. Call get_scene afterwards to see what is in it.";
        c.input_schema = json::parse(R"({
            "type": "object",
            "properties": {
                "path": {"type": "string", "description": "File path ending in .shapeword (or the folder, if it was saved as one)."}
            },
            "required": ["path"],
            "additionalProperties": false
        })");
        c.replaces_scene = true;
        c.destructive = true;
        c.run = [&processor](Scene& scene, const json& args) {
            const std::filesystem::path path = scene_path(processor.export_directory(), required_string(args, "path"));
            std::error_code error;
            io::LoadedScene loaded = std::filesystem::is_directory(path, error) ? open_folder(path) : io::load_scene(read_scene_file(path));
            scene = std::move(loaded.scene);
            processor.mark_saved(path);
            json names = json::array();
            for (const Object& o : scene.objects()) {
                if (names.size() == 200) break;
                names.push_back(o.name);
            }
            json result = {{"path", utf8(path)}, {"object_count", scene.objects().size()}, {"objects", names}};
            if (!loaded.warnings.empty()) result["warnings"] = loaded.warnings;
            return CommandResult::success(result);
        };
        processor.add(std::move(c));
    }
}

}  // namespace shapeword::detail

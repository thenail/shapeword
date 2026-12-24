#pragma once

// Helpers for reading command arguments and writing results.
// Readers throw std::invalid_argument with a message written for the AI caller.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::detail {

using nlohmann::json;

// Checks required arguments and rejects names that neither the schema nor `quiet` (property name ->
// schema, accepted but not listed) has. Returns an empty string when the arguments are acceptable.
std::string check_arguments(const json& schema, const json& args, const json& quiet = json::object());

std::optional<float> optional_number(const json& args, const char* key);
std::optional<int> optional_integer(const json& args, const char* key);
std::optional<std::string> optional_string(const json& args, const char* key);
std::string required_string(const json& args, const char* key);
std::optional<glm::vec3> optional_vec3(const json& args, const char* key);
// Accepts "#rrggbb" or [r, g, b] in 0..1, both sRGB. Returns linear RGB.
std::optional<glm::vec3> optional_color(const json& args, const char* key);

// Reads "names": a non-empty array of strings.
std::vector<std::string> required_names(const json& args, const char* key);
// Reads a list of [a, b] number pairs with at least `min_count` entries.
std::vector<glm::vec2> required_points(const json& args, const char* key, std::size_t min_count);
// Reads a list of [x, y, z] triples with at least `min_count` entries.
std::vector<glm::vec3> required_points3(const json& args, const char* key, std::size_t min_count);

// Applies the material arguments present in args (set_material's fields). 'material' is a preset
// name, or an object of those fields with the preset under 'preset'. Returns true if something was set.
bool apply_material_args(Material& material, const json& args);
// set_material's fields as property name -> schema, less those kCreationMaterialProperties lists: the
// create tools accept them quietly (CommandSpec::quiet_properties).
const json& material_quiet_properties();
// The names of the material presets as a JSON array, for tool schemas.
std::string material_preset_names_json();
// A preset's look (set_material's 'material'); fails for an unknown name.
Material preset_material(const std::string& name);
// The material as a node graph to change and give back (set_material 'graph'): its own graph with its
// numbers as they are now, or its pattern and numbers as one.
json material_graph_json(const Material& material);
// Folder that relative image paths are read from; the command processor sets it before each command.
void set_file_directory(const std::filesystem::path& directory);
// Applies any of location / rotation / scale present in args. Returns true if something was set.
bool apply_transform_args(Transform& transform, const json& args);

// Applies 'look_at' (a point or an object name) to a light or camera, after its location is set.
// Returns false if the argument is absent.
bool apply_look_at(const Scene& scene, Object& object, const json& args);
json environment_to_json(const Environment& environment);
extern const char* const kLookAtProperty;  // schema of 'look_at', no trailing comma

// JSON Schema property text, for splicing into command schemas (each starts with a property name).
extern const char* const kTransformProperties;
extern const char* const kMaterialProperties;
// The short form for tools that create objects: 'material' as a preset or an object of
// set_material's fields, plus color, roughness and metallic.
extern const char* const kCreationMaterialProperties;

float srgb_to_linear(float c);
float linear_to_srgb(float c);
std::string color_to_hex(const glm::vec3& linear);
// A pattern's name in the tools: "wood" is solid timber, "planks" floorboards (scene files keep to_string's).
const char* pattern_word(Pattern pattern);

json to_json(const glm::vec3& v);  // rounded to 4 decimals
// Describes an object; its evaluated mesh must be up to date (see describe()).
// `shown`: the scene posed at its time (posed(scene, scene.time())), for bones' head and tail
// where they are now; made here when not given.
json object_to_json(const Object& object, const Scene& scene, const Scene* shown = nullptr);

// A clip of the library: its length, what it moves, its plays, and with `measure` the ground speed
// and heading of a walk or run cycle. clips_to_json lists them all (without measuring).
json clip_to_json(const Scene& scene, const Clip& clip, bool measure);
json clips_to_json(const Scene& scene);
// Brings modifier results up to date, then describes the object.
json describe(Scene& scene, const Object& object);
json modifier_to_json(const Modifier& modifier, const Scene& scene);

// The objects a command acts on: those named in "names" plus every object in "collection" (either may
// be absent, but not both when `required`). Throws for unknown names and empty collections.
std::vector<ObjectId> target_objects(Scene& scene, const json& args, bool required = true);
extern const char* const kTargetProperties;  // schema of 'names' and 'collection', no trailing comma

// Finds an object by name, or throws listing the names that do exist.
Object& require_object(Scene& scene, const std::string& name);

// For a mesh bent by bones it does not carry (a skeleton that is not under it), moving it moves
// nothing that shows: the warning names what to move instead. Empty otherwise.
std::string skeleton_elsewhere(const Scene& scene, const Object& object);

// Reads a panorama (.hdr, PNG or JPEG) for the environment; relative paths are in the file directory.
std::shared_ptr<const SkyImage> load_sky_image(const std::string& path);

}  // namespace shapeword::detail

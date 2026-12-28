#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/ops/scene_check.hpp"

namespace shapeword {
class CommandProcessor;
}

namespace shapeword::detail {

// How many of the scene check's problems are looked for: enough that many copies with one do not hide the others.
constexpr std::size_t kCheckedIssues = 200;

// The scene check's problems with those that say the same about copies of the same things ("Leaf.001", "Leaf.002")
// together, in the order they were found.
std::vector<std::vector<const ops::SceneIssue*>> alike(const Scene& scene, const std::vector<const ops::SceneIssue*>& issues);
// The first one's message, with the others named or counted.
std::string message_of(const Scene& scene, const std::vector<const ops::SceneIssue*>& group);

// Registers get_scene, create_primitive, set_transform, set_material, rename_object,
// duplicate_object, delete_objects and clear_scene.
void register_scene_commands(CommandProcessor& processor);

// Registers create_extrusion, create_lathe, boolean, array_object, mirror_object, import_gltf and export_gltf.
void register_recipe_commands(CommandProcessor& processor);
void register_relation_commands(CommandProcessor& processor);
void register_document_commands(CommandProcessor& processor);
void register_help_command(CommandProcessor& processor);  // last: it tells of all others
void register_modeling_commands(CommandProcessor& processor);

// Registers add_modifier, set_modifier, remove_modifier, move_modifier, apply_modifiers and set_visibility.
void register_modifier_commands(CommandProcessor& processor);

// Registers create_light, set_light, create_camera, set_camera and set_environment.
void register_lighting_commands(CommandProcessor& processor);

// Registers set_keyframe, delete_keyframes and set_time.
void register_animation_commands(CommandProcessor& processor);

// Registers create_tree, create_rock, create_furniture and create_backdrop.
void register_generator_commands(CommandProcessor& processor);

// Registers create_body and try_values.
void register_body_commands(CommandProcessor& processor);

// Registers save_scene and open_scene.
void register_file_commands(CommandProcessor& processor);

// Registers render_image.
void register_render_commands(CommandProcessor& processor);

// Registers present_model.
void register_present_commands(CommandProcessor& processor);

// Registers place_on, align_objects, distribute_objects, scatter_objects, raycast and measure.
void register_layout_commands(CommandProcessor& processor);

// Bones: create_bones, bind_skin, pose_bones.
void register_rig_commands(CommandProcessor& processor);

// Animation clips: create_clip, play_clip.
void register_clip_commands(CommandProcessor& processor);
void register_click_commands(CommandProcessor& processor);
void register_shape_commands(CommandProcessor& processor);

// Cloth: simulate_cloth.
void register_cloth_commands(CommandProcessor& processor);

// apply_scene's arguments with a correction worked into them: what is given takes its place, null takes a thing out.
nlohmann::json corrected_document(nlohmann::json kept, nlohmann::json given);
// What an object is made by: the key in 'make' that names it, "copy" or "scatter"; "" if it does not say, or says two.
std::string made_by(const nlohmann::json& make);
// A few letters that differ when what was made of an object, or where it was put by itself, differs.
std::string signature(const Scene& scene, const Object& object);

}  // namespace shapeword::detail

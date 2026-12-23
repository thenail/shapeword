#pragma once

#include <nlohmann/json.hpp>

namespace shapeword {
class CommandProcessor;
}

namespace shapeword::detail {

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

// Registers save_scene and open_scene.
void register_file_commands(CommandProcessor& processor);

// Registers render_image.
void register_render_commands(CommandProcessor& processor);

// Registers place_on, align_objects, distribute_objects, scatter_objects, raycast and measure.
void register_layout_commands(CommandProcessor& processor);

// Bones: create_bones, bind_skin, pose_bones.
void register_rig_commands(CommandProcessor& processor);

// Animation clips: create_clip, play_clip.
void register_clip_commands(CommandProcessor& processor);
void register_shape_commands(CommandProcessor& processor);

// Cloth: simulate_cloth.
void register_cloth_commands(CommandProcessor& processor);

// apply_scene's arguments with a correction worked into them: what is given takes its place, null takes a thing out.
nlohmann::json corrected_document(nlohmann::json kept, nlohmann::json given);

}  // namespace shapeword::detail

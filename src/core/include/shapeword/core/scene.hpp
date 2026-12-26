#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/animation.hpp"
#include "shapeword/core/material_graph.hpp"
#include "shapeword/core/mesh.hpp"
#include "shapeword/core/modifier.hpp"
#include "shapeword/core/relation.hpp"
#include "shapeword/core/shape_keys.hpp"
#include "shapeword/core/skin.hpp"
#include "shapeword/core/transform.hpp"

namespace shapeword {

// Procedural surface patterns, mixing the base color with a second color. Wood is floorboards with dark
// joints; Timber is solid wood whose grain runs along each part of the object (a table's legs up, its top
// across), and shows as floorboards on something as broad as a floor or a wall.
enum class Pattern { None, Checker, Stripes, Bricks, Wood, Marble, Noise, Tiles, Timber, Grass };

const char* to_string(Pattern pattern);

// A decoded picture: 8-bit sRGB RGBA rows, top row first. Immutable and shared once made.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
    std::vector<std::uint8_t> encoded;  // the original PNG or JPEG file, embedded as-is on export
    std::string mime_type;              // "image/png" or "image/jpeg"
    std::string source;                 // where it came from, for display

    // Whether any pixel is see-through (JPEG files never are).
    bool has_transparency() const {
        for (std::size_t i = 3; i < rgba.size(); i += 4) {
            if (rgba[i] < 255) return true;
        }
        return false;
    }
};

// How the see-through parts of a surface work (glTF's alphaMode).
enum class AlphaMode {
    Opaque,  // the image's alpha and `opacity` are ignored
    Mask,    // cut out: where the alpha is below alpha_cutoff the surface is not there (leaves, fences, lace)
    Blend,   // the alpha is how much of the surface is there: the rest lets light through (sheer cloth, smoke cards)
};

// How an image is laid onto a surface.
enum class ImageMapping {
    Tile,  // repeats every `image_scale` meters across, projected along the object's own axes
    Fit,   // one copy stretched over each side of the object's bounding box
    UV,    // the mesh's own texture coordinates (imported models); Fit if it has none
};

// What a picture laid on with texture coordinates shows outside 0..1 (glTF's wrap modes).
enum class ImageWrap { Repeat, Clamp, Mirror };

const char* to_string(ImageMapping mapping);
const char* to_string(ImageWrap wrap);

// Physically based material, matching glTF's metallic-roughness model.
struct Material {
    glm::vec3 base_color{0.5f};  // linear RGB, 0..1
    float roughness = 0.5f;      // 0 = mirror-smooth, 1 = fully matte
    float metallic = 0.0f;       // 0 = dielectric (plastic, wood, paint), 1 = metal

    // Optional pattern, box-projected in the object's own (scaled) space so it moves with the object.
    Pattern pattern = Pattern::None;
    glm::vec3 pattern_color{0.1f};  // linear RGB
    float pattern_scale = 0.5f;     // meters covered by one repeat of the pattern

    // Optional picture replacing the base color (and any pattern) where it is set.
    std::shared_ptr<const Image> image;
    ImageMapping image_mapping = ImageMapping::Tile;
    ImageWrap image_wrap = ImageWrap::Repeat;  // UV mapping only: tile and fit lay pictures out themselves
    float image_scale = 1.0f;  // Tile: meters covered by the image's width
    glm::vec3 image_tint{1.0f};  // linear RGB multiplying the image (glTF's baseColorFactor with a texture)

    // Texture maps, laid onto the surface the same way as the image (image_mapping, image_scale), as
    // glTF's metallic-roughness maps. Maps are data, not colors: they are read without sRGB decoding,
    // except the emission map, which is a color.
    std::shared_ptr<const Image> normal_map;     // tangent-space normals (+Y up, glTF's and Blender's convention)
    float normal_strength = 1.0f;                // glTF normalTexture.scale: 0 flat, 1 as painted
    std::shared_ptr<const Image> roughness_map;  // green channel, times `roughness` (a grey picture works too)
    std::shared_ptr<const Image> metallic_map;   // blue channel, times `metallic` (one glTF picture holds both)
    std::shared_ptr<const Image> occlusion_map;  // red channel: crevices kept from the fill light, in the viewer
    float occlusion_strength = 1.0f;
    std::shared_ptr<const Image> emission_map;   // color, times `emission` and its strength
    // Which pictures, laid out by the mesh's uvs, read its second set (Mesh::uvs2) instead: bits of
    // MapBit (glTF's texCoord 1). Without a second set on the mesh they read the first.
    enum MapBit : std::uint8_t { kImageMap = 1, kNormalMap = 2, kRoughnessMap = 4, kMetallicMap = 8, kOcclusionMap = 16, kEmissionMap = 32 };
    std::uint8_t second_uv_maps = 0;

    // See-through parts: the image's alpha channel times `opacity`, used as alpha_mode says.
    AlphaMode alpha_mode = AlphaMode::Opaque;
    float alpha_cutoff = 0.5f;  // Mask: alpha below this is cut away
    float opacity = 1.0f;       // glTF's baseColorFactor alpha

    bool has_maps() const { return normal_map || roughness_map || metallic_map || occlusion_map || emission_map; }
    // The first picture laid on the surface: its shape sets the layout of the others (tile and fit).
    const Image* first_picture() const {
        for (const auto* p : {&image, &normal_map, &roughness_map, &metallic_map, &emission_map, &occlusion_map}) {
            if (*p) return p->get();
        }
        return nullptr;
    }

    // Light given off by the surface itself: radiance = emission * emission_strength, in the same
    // units as the viewer's colors (white at strength 1 looks white). Lights the scene in renders.
    glm::vec3 emission{0.0f};  // linear RGB
    float emission_strength = 1.0f;
    // Glass: the share of light that passes through (0 opaque, 1 clear glass) and the index of
    // refraction (1.45 glass, 1.33 water, 2.42 diamond). base_color tints what passes through.
    float transmission = 0.0f;
    float ior = 1.45f;
    // Each face lit as one flat plane (low-poly style) instead of smoothly blended across edges.
    bool flat_shading = false;
    // Above 0: normals made anew, smooth across edges whose faces meet at less than this many
    // degrees and crisp at sharper ones (Blender's auto smooth). 0 keeps the shape's own.
    float smooth_angle = 0.0f;
    // Relief of the pattern in meters (mortar, board joints, grooves): the pattern color lies this
    // much below the base color. Changes only how light falls (shading), not the shape. 0 = flat.
    float bump = 0.0f;
    // Light that enters the surface and spreads inside before coming out (wax, skin, marble, soap,
    // milk, fruit): 0 none, 1 fully. subsurface_radius is how far it travels, in meters.
    float subsurface = 0.0f;
    float subsurface_radius = 0.05f;
    // A volume: the object's inside scatters light (smoke, a cloud, murky water, fire) instead of it
    // having a surface; with transmission it is glass filled with it. volume_density is how much
    // per meter (0 none), base_color the share of the light it scatters (the rest it absorbs), and
    // emission (per meter) makes it glow.
    float volume_density = 0.0f;
    float volume_anisotropy = 0.0f;  // -0.95..0.95: scatters back, evenly (0) or forward, toward the light
    float volume_noise = 0.0f;       // 0..1: how much a 3D noise breaks it into puffs (clouds, smoke)
    float volume_noise_size = 1.0f;  // meters across a puff
    bool is_volume() const { return volume_density > 0.0f; }
    // Only the inside shows: the surface is not drawn (glass filled with a volume keeps it).
    bool volume_only() const { return is_volume() && transmission <= 0.0f; }

    // A node material (ops::apply_material_graph): where it drives a channel (base color, roughness,
    // metallic, relief, emission, alpha) it takes the place of the numbers and pattern above.
    std::shared_ptr<const MaterialGraph> graph;

    bool emits() const { return emission_strength > 0.0f && (emission.r > 0.0f || emission.g > 0.0f || emission.b > 0.0f); }
    bool operator==(const Material&) const = default;
};

enum class ObjectType { Mesh, Light, Camera, Bone };
enum class LightType { Point, Spot, Area };

const char* to_string(ObjectType type);
const char* to_string(LightType type);

// A lamp. It shines from the object's location; a spot points along the object's local -Z axis
// (straight down with no rotation), as in Blender and glTF. An area light is a glowing rectangle
// of size_x by size_y meters along the object's local X and Y, shining toward its local -Z (a
// softbox or a window): soft light and soft shadows, as Blender's area light.
struct Light {
    LightType type = LightType::Point;
    glm::vec3 color{1.0f};     // linear RGB
    float power = 1000.0f;     // watts, as in Blender
    float spot_size = 45.0f;   // full cone angle in degrees
    float spot_blend = 0.15f;  // 0 = hard edge, 1 = fades all the way from the center
    float size_x = 1.0f;       // area: meters
    float size_y = 1.0f;
    bool operator==(const Light&) const = default;
};

// A camera looks along its local -Z axis with local +Y up, as in Blender and glTF.
struct Camera {
    float lens = 50.0f;  // focal length in mm, on a 36 mm sensor across the wider side of the image
    float clip_start = 0.1f;
    float clip_end = 1000.0f;
    // Depth of field in renders: the lens's f-number (1.4 very blurry, 16 nearly all sharp); 0 keeps
    // everything sharp. The focus is at `focus_object` if set, else `focus_distance` meters along the
    // view, else (0) on whatever is in the middle of the picture.
    float fstop = 0.0f;
    float focus_distance = 0.0f;
    ObjectId focus_object = 0;
    bool operator==(const Camera&) const = default;
};

// Vertical field of view in radians for an image with the given width / height.
float vertical_fov(const Camera& camera, float aspect);

// A panorama around the scene that lights it (an HDRI): linear RGB, rows top first, laid out
// equirectangularly as in Blender: the top row looks straight up, the middle of the picture faces
// +X, and +Y is a quarter of the width to its left.
struct SkyImage {
    int width = 0;
    int height = 0;
    std::vector<float> rgb;
    std::vector<std::uint8_t> encoded;  // the original file, kept for scene files
    std::string source;                 // where it came from, for display
};

// What surrounds the scene, lighting it and showing in reflections.
enum class SkyMode {
    Studio,  // a soft grey photo studio
    Sky,     // a daylight sky that follows the sun: blue at noon, orange at sunset, dark at night
    Image,   // a panorama picture (sky_image)
    Dusk,    // the sky while the sun sets, on every side: orange low toward it, pink and violet away from it
};

const char* to_string(SkyMode mode);

// How light becomes the colors on screen (see display_color).
enum class ViewTransform {
    Standard,  // linear light clipped at white, then gamma encoded
    AgX,       // Blender's default since 4.0: bright light rolls off softly instead of clipping
};

const char* to_string(ViewTransform view);

// Scene-wide lighting.
struct Environment {
    glm::vec3 background{0.0222f};                  // linear RGB behind everything
    glm::vec3 sun_direction{0.45f, -0.35f, 0.82f};  // points toward the sun; need not be normalized
    glm::vec3 sun_color{1.0f};                      // linear RGB
    float sun_strength = 3.0f;                      // like Blender's sun strength; 0 turns the sun off
    float ambient = 1.0f;                           // soft studio fill and reflections; 0 for darkness
    bool shadows = true;                            // the sun casts shadows
    SkyMode sky = SkyMode::Studio;                  // the light all around; `ambient` is its strength
    std::shared_ptr<const SkyImage> sky_image;      // the panorama when sky is Image
    float sky_rotation = 0.0f;                      // degrees the panorama is turned about Z
    bool show_sky = false;                          // the camera sees the sky instead of the background color
    // Haze filling the box around the scene's objects and lamps (renders): how much of the light
    // it scatters per meter (0 none, 0.05 light haze, 0.5 thick fog), and its color.
    float fog = 0.0f;
    glm::vec3 fog_color{1.0f};                      // linear RGB
    float fog_height = 0.0f;      // meters: the fog thins to a third (1/e) every this much above z = 0; 0 even
    float fog_anisotropy = 0.0f;  // -0.95..0.95: scatters back, evenly (0) or forward (bright toward the light)
    // How the light is shown: exposure in stops (each +1 doubles the brightness, like a camera) and
    // the view transform from light to screen colors.
    float exposure = 0.0f;
    ViewTransform view_transform = ViewTransform::Standard;
    float bloom = 0.0f;  // 0..1, renders: how much light brighter than white spills over its surroundings
    bool operator==(const Environment&) const = default;
};

// How an object's own mesh was made: the create tool and the arguments that shaped it (JSON, without
// name, placement and, for plain shapes, material), then the face edits made since, in order.
struct Recipe {
    struct Edit {
        std::string arguments;           // edit_faces' arguments, without the name
        glm::mat4 placement{1.0f};       // the object's world matrix then: edits speak of world places
        std::size_t faces = 0;           // how many faces it picked
    };
    std::string tool;
    std::string arguments = "{}";
    glm::vec3 origin{0.0f};  // where the tool put the object's origin, in the coordinates of its points (a tube's middle)
    std::vector<Edit> edits;
};

// How the copies in a group were scattered (scatter_objects), kept on the group: the whole of them is one
// thing that can be scattered again otherwise. What it speaks of is kept by id, so renaming is safe.
struct Scatter {
    std::string arguments = "{}";  // scatter_objects' arguments, without those below, 'group' and what is said of the group itself
    std::vector<ObjectId> sources;
    ObjectId over = 0;
    std::vector<ObjectId> avoid;  // 'avoid_objects' as a list
    std::size_t placed = 0;       // how many copies it made
};

// Which part of which file an imported mesh is, so that a later version of the file can take its place
// (import_mesh with update). Where the object stands follows from where the part lay in the file.
struct ImportSource {
    std::string file;        // its name, without the folder: scene files are passed on
    std::string part;        // the part's name in it, numbered when several share one
    glm::vec3 center{0.0f};  // where the object's origin lay, in the file's units
    float scale = 1.0f;      // meters per unit of the file
    glm::vec3 color{0.5f};   // the color it came with, linear RGB
    bool painted = false;    // colored by a picture made from the file's face colors
};

struct Object {
    ObjectId id = 0;
    std::string name;
    std::string kind;                  // what made it, e.g. "cube" or "torus"
    ObjectType type = ObjectType::Mesh;
    std::shared_ptr<const Mesh> mesh;  // the object's own geometry (meshes only); shared and immutable, replace it to change
    // The recipe of `mesh`, kept while the object still has the very mesh it made: whatever else
    // replaces the mesh ends it, with no need to say so. The parts of a generated thing (a tree's
    // crown) are made by their parent's recipe; `recipe_part` says which part this is.
    std::shared_ptr<const Recipe> recipe;
    std::string recipe_part;
    std::weak_ptr<const Mesh> recipe_mesh;
    bool part_holds() const { return mesh && recipe_mesh.lock() == mesh; }
    bool recipe_holds() const { return recipe && part_holds(); }
    // Set on imported parts; `recipe_mesh` is then the mesh the file gave, so part_holds() says whether it still has it.
    std::shared_ptr<const ImportSource> source;
    std::shared_ptr<const Scatter> scatter;  // on the group of scattered copies
    ObjectId scattered_from = 0;       // on each copy in it: what it is a copy of
    Light light;                       // used when type is Light
    Camera camera;                     // used when type is Camera
    Bone bone;                         // used when type is Bone
    Transform transform;               // relative to the parent, if there is one
    ObjectId parent = 0;               // 0: none. The object follows its parent's placement and animation.
    std::vector<Relation> relations;   // what its placement follows from; `transform` is the solved result
    glm::vec3 nudge{0.0f};             // meters in the world, part of `transform`: how far it is off where its relations put it
    Material material;
    bool visible = true;               // hidden objects are not drawn or exported (e.g. boolean cutters)
    std::string collection;            // the collection it belongs to, for organizing; empty for none
    std::vector<Modifier> modifiers;   // applied in order on top of `mesh`
    // Keyframes that move the object over time. `transform` stays the rest pose: modifiers are
    // evaluated with it, and the animation then moves the finished shape as a whole.
    Animation animation;
    // The clip a click on it (or on a child without one) plays in the window, forward and then back; empty for none.
    std::string on_click;

    // Result of the modifier stack, maintained by ops::evaluate_modifiers. Null when there are
    // no modifiers. `evaluation_key` and `evaluation_inputs` let unchanged objects skip work.
    std::shared_ptr<const Mesh> evaluated;
    std::string evaluation_key;
    std::vector<std::shared_ptr<const Mesh>> evaluation_inputs;

    // Shape keys over the shape after the modifiers, and the weight of each (its rest pose; keys
    // in `animation.shapes` and clips change it over time).
    std::shared_ptr<const ShapeKeys> shapes;
    std::vector<float> shape_values;

    // Bones the shape bends with, applied after the modifiers and the shape keys. `skinned` is the
    // shape moved by its shape keys and bent by its bones, kept up to date by
    // ops::evaluate_modifiers (and by posed() for animation); `skinned_for` and `shaped_for` record
    // the bone placements and the weights it was made for.
    Skin skin;
    std::shared_ptr<const Mesh> skinned;
    std::vector<glm::mat4> skinned_for;
    std::vector<float> shaped_for;

    // Whether the shape keys fit the shape they are for.
    bool shapes_fit() const { return shapes && unskinned_mesh() && shapes->fits(*unskinned_mesh()); }

    // The shape before the shape keys and bones move it: the evaluated mesh if there is one.
    const std::shared_ptr<const Mesh>& unskinned_mesh() const { return evaluated ? evaluated : mesh; }
    // The geometry to show and export: moved by its shape keys and bent by its bones, else the
    // evaluated mesh, else its own.
    const std::shared_ptr<const Mesh>& shown_mesh() const { return skinned ? skinned : evaluated ? evaluated : mesh; }
};

// A flat list of objects with unique ids and unique names.
// Pointers returned by find() are invalidated by add() and remove().
class Scene {
public:
    // Adds an object and returns its id. If the name is taken, a suffix is added
    // ("Cube" -> "Cube.001"), the same way Blender does it.
    ObjectId add(std::string_view name,
                 std::shared_ptr<const Mesh> mesh,
                 const Transform& transform = {},
                 const Material& material = {});

    // Adds a copy of `object`, assigning a new id and a unique version of its name.
    ObjectId add(Object object);

    // Removes an object. Its children move to its parent and keep their place in the world.
    bool remove(ObjectId id);

    Object* find(ObjectId id);
    const Object* find(ObjectId id) const;
    Object* find_by_name(std::string_view name);
    const Object* find_by_name(std::string_view name) const;

    const std::vector<Object>& objects() const { return objects_; }
    // For bulk updates that keep ids and names, such as modifier evaluation.
    std::vector<Object>& objects_for_update() { return objects_; }

    // Bounds of all visible objects in world space, using their shown meshes.
    Bounds world_bounds() const;
    // World-space bounds of one object's shown mesh (empty if it has none).
    Bounds world_bounds(const Object& object) const;

    // Placement in the world: the object's transform after its parents' (identity for no parent).
    glm::mat4 world_matrix(const Object& object) const;
    glm::mat4 parent_matrix(const Object& object) const;
    // World matrices of all objects, in the order of objects(): faster than one at a time.
    std::vector<glm::mat4> world_matrices() const;
    std::vector<ObjectId> children(ObjectId id) const;

    // Makes `parent` (0 for none) the parent of `child`. With keep_world the child stays where it is
    // in the world (its transform is recomputed); otherwise its transform is kept and it moves with
    // the parent. Throws std::invalid_argument for unknown objects and loops. Returns false when the
    // placement could not be kept exactly (shear from a non-uniformly scaled, turned parent).
    bool set_parent(ObjectId child, ObjectId parent, bool keep_world);

    // Returns `requested` if no object uses it, otherwise the first free "name.NNN".
    std::string unique_name(std::string_view requested) const;

    Environment& environment() { return environment_; }
    const Environment& environment() const { return environment_; }

    // The scene's current time in seconds: what is shown when animation is not playing.
    float time() const { return time_; }
    void set_time(float seconds) { time_ = seconds; }
    // Time of the last keyframe of any object; 0 without animation.
    float animation_end() const;

    // The clip library: named pieces of animation that objects play (see Animation::plays).
    const std::vector<Clip>& clips() const { return clips_; }
    std::vector<Clip>& clips() { return clips_; }
    const Clip* find_clip(std::string_view name) const;
    // Adds a clip under a name no other clip has ("Walk", "Walk.001", ...) and returns that name.
    std::string add_clip(Clip clip);
    // Removes a clip and every play of it. Returns false if there is none by that name.
    bool remove_clip(std::string_view name);

    // What the scene was described with where that says more than the objects do: named values, parts and repeats
    // (apply_scene's rules, as JSON text); null for none. The objects are complete without them.
    const std::shared_ptr<const std::string>& rules() const { return rules_; }
    void set_rules(std::string text) { rules_ = text.empty() ? nullptr : std::make_shared<const std::string>(std::move(text)); }

    // The camera renders use by default: the one set active, else the first camera; null if none.
    const Object* active_camera() const;
    void set_active_camera(ObjectId id) { active_camera_ = id; }

private:
    std::vector<Object> objects_;
    Environment environment_;
    std::vector<Clip> clips_;
    std::shared_ptr<const std::string> rules_;
    ObjectId active_camera_ = 0;
    float time_ = 0.0f;
    ObjectId next_id_ = 1;
};

// The objects in an order in which each comes after its parent and the targets of its relations. Those
// in a loop of dependencies cannot be ordered: they are left out and listed in `loop`.
std::vector<ObjectId> dependency_order(const Scene& scene, std::vector<ObjectId>& loop);

// Whether `object` depends on `other`, itself or through others: by parent or by relation.
bool depends_on(const Scene& scene, ObjectId object, ObjectId other);

// The object's front, for following a path and tracking: the one it was given, or -Z for cameras
// and lights (the way they look) and -Y for anything else (the side Blender's front view sees).
Facing facing_of(const Object& object);

// Where a tracker looks at `target`: the middle of its shape, or its origin if it has none.
glm::vec3 aim_point(const Scene& scene, const Object& target);

// Plays a clip of the library on every object it moves, with the timing of `settings` (its start,
// speed, repeat and blend). Returns the number of objects; throws std::invalid_argument if the
// scene has no clip by that name.
std::size_t play_clip(Scene& scene, std::string_view name, const ClipPlay& settings);

// Puts what the clip moves where it is `time` seconds into it, over where it is in `posed`; the caller
// then bends skins (update_skins).
void pose_clip(Scene& posed, const Clip& clip, float time);

// Whether the clip ends as it began (a full turn, a walk in place): it can play again without going back.
bool comes_around(const Clip& clip);

// One object's transform (relative to its parent) at `time`: its keys, its path and its tracking.
Transform posed_transform(const Scene& scene, const Object& object, float time);

// The weights of an object's shape keys at `time` (one per key): its own keys over its clips over
// the weights it rests with.
std::vector<float> shape_values_at(const Object& object, float time);

// A copy of the scene with every animated object moved to where it is at `time` (seconds), and
// skinned meshes bent by their bones there. Returns a plain copy when nothing is animated. Meshes
// are shared, so this is cheap.
Scene posed(const Scene& scene, float time);

// Moves each mesh by its shape keys' weights and bends each skinned mesh whose weights are ready to
// its bones' current placement, skipping those already made for them. Returns the number made.
std::size_t update_skins(Scene& scene);

}  // namespace shapeword

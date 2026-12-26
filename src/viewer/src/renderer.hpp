#pragma once

#include <array>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "gl.hpp"
#include "shapeword/core/scene.hpp"
#include "shapeword/ops/pattern.hpp"

namespace shapeword::detail {

// Where the scene is seen from.
struct RenderView {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec3 eye{0.0f};
    float focus = 0.0f;  // how far away what the view looks at is (0: unknown), for the near sun shadow
};

enum class Shading { Solid, Wireframe, XRay };

// A place the user pointed at: a cross there, and the box around the object it is on.
struct Mark {
    glm::vec3 point{0.0f};
    std::optional<std::array<glm::vec3, 8>> box;  // corner i: bit 0 is x, bit 1 y, bit 2 z
};

struct RenderOptions {
    bool grid = true;     // the ground grid
    bool helpers = true;  // line markers showing where lights and cameras are
    // Wireframe: only the edges, those in front strong and those behind faint. X-ray: the surfaces
    // see-through with every edge over them, so what is inside or behind shows.
    Shading shading = Shading::Solid;
    bool corner_shading = true;  // ambient occlusion; off for quicker pictures while the view moves
    // Pictures with the same number (not 0) show the same scene: the shadows are then drawn only once.
    std::uint64_t scene_version = 0;
    std::vector<Mark> marks;  // drawn over everything
};

// Draws a scene with its environment lighting, lamps, sun shadows, pattern textures and a ground grid.
// Meshes and pattern textures are uploaded on first use and released once nothing uses them.
// Requires a current OpenGL 3.3 context for its whole lifetime.
class Renderer {
public:
    Renderer();
    ~Renderer();
    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void draw(const Scene& scene, const RenderView& view, int width, int height, const RenderOptions& options = {});

    // The surface point drawn at a pixel (from the bottom left) of the last picture, if that was drawn
    // with this view and size, with corner shading (which keeps the depths), and shows a surface there.
    std::optional<glm::vec3> surface_at(const RenderView& view, int width, int height, int x, int y) const;

private:
    struct GpuMesh {
        gl::GLuint vao = 0;
        gl::GLuint position_buffer = 0;
        gl::GLuint normal_buffer = 0;
        gl::GLuint index_buffer = 0;
        gl::GLuint uv_buffer = 0;
        gl::GLuint uv2_buffer = 0;
        gl::GLuint piece_buffer = 0;  // the size of each vertex's piece, made when first shown in timber
        gl::GLsizei index_count = 0;
        Bounds bounds;  // measured once: finding it goes through every vertex
        gl::GLuint edge_vao = 0;     // the edges as lines, made when first drawn as a wireframe
        gl::GLuint edge_buffer = 0;
        gl::GLsizei edge_count = -1;  // -1: not made yet
    };
    struct CacheEntry {
        std::shared_ptr<const Mesh> mesh;  // keeps the key's address valid
        GpuMesh gpu;
        std::unique_ptr<ops::MeshParts> parts;  // found when first shown in timber
        bool used = false;
    };

    struct ImageEntry {
        std::shared_ptr<const Image> image;  // keeps the key's address valid
        gl::GLuint texture = 0;
        bool used = false;
    };
    struct TextureEntry {
        gl::GLuint texture = 0;
        bool used = false;
    };
    struct GraphTextureEntry {
        std::shared_ptr<const MaterialGraph> graph;  // keeps the key's address valid
        gl::GLuint texture = 0;
        bool used = false;
    };
    struct SunShadow {
        glm::mat4 view_proj{1.0f};
        glm::vec3 center{0.0f};
        float radius = 0.0f;
        bool enabled = false;
        // The near cascade, over the part of the scene the view looks at closely.
        glm::mat4 near_view_proj{1.0f};
        glm::vec3 near_center{0.0f};
        float near_radius = 0.0f;
        float near_depth = 1.0f;  // meters from its near plane to its far one
        bool near_enabled = false;
    };

    const GpuMesh& gpu_mesh_for(const std::shared_ptr<const Mesh>& mesh);
    const ops::MeshParts& pieces_of(const std::shared_ptr<const Mesh>& mesh);  // for timber
    const GpuMesh& wire_mesh_for(const std::shared_ptr<const Mesh>& mesh);  // with its edges
    void draw_marks(const std::vector<Mark>& marks, const RenderView& view, const glm::mat4& view_proj);
    void draw_wires(const Scene& scene, const glm::mat4& view_proj, const RenderOptions& options);
    gl::GLuint texture_for(const Material& material);
    gl::GLuint texture_for(const std::shared_ptr<const Image>& image);
    gl::GLuint map_texture_for(const std::shared_ptr<const Image>& image);  // numbers, not colors: no sRGB
    // Lamps that cast shadows: up to kShadowLamps of the lamps the shader lights with, each with six
    // views (a cube around it) in one atlas of tiles: a row per lamp, a column per side.
    static constexpr int kShadowLamps = 4;
    static constexpr int kLampTile = 512;
    struct LampShadows {
        int slot[8] = {-1, -1, -1, -1, -1, -1, -1, -1};  // by light index: its row in the atlas, or -1
        glm::mat4 faces[kShadowLamps * 6];
        float far[kShadowLamps] = {};
        bool drawn[kShadowLamps * 6] = {};
        int count = 0;
    };
    Bounds scene_bounds_;  // around all that shows in the picture being drawn
    SunShadow fit_light(const Scene& scene, const RenderView& view) const;
    void draw_shadow_maps(const Scene& scene, const SunShadow& light);  // those not drawn yet
    void draw_casters(const Scene& scene, const glm::mat4& view_proj, bool for_lamps);
    LampShadows plan_lamp_shadows(const Scene& scene) const;
    void draw_lamp_shadows(const Scene& scene, const LampShadows& lamps);
    void build_lamp_target();
    void build_depth_target(gl::GLuint& framebuffer, gl::GLuint& texture);
    // Screen-space ambient occlusion: the view's depth, how much of the open sky around each
    // pixel nearby surfaces hide, and that softened. The fill light is dimmed by it.
    bool draw_ambient_occlusion(const Scene& scene, const RenderView& view, int width, int height);
    void build_ao_targets(int width, int height);
    void release_ao_targets();
    void draw_ground_shadow(const glm::mat4& view_proj, const SunShadow& light);
    void build_shadow_target();
    void build_catcher();
    static GpuMesh upload(const Mesh& mesh);
    static void destroy(GpuMesh& gpu);
    void build_grid();
    void draw_helpers(const Scene& scene, const glm::mat4& view_proj, float radius);
    void set_lights(const Scene& scene);
    void update_sky(const Environment& environment);
    void draw_sky(const Environment& environment, const RenderView& view);
    void release();

    gl::GLuint mesh_program_ = 0;
    gl::GLint mesh_model_ = -1;
    gl::GLint mesh_view_proj_ = -1;
    gl::GLint mesh_color_ = -1;
    gl::GLint mesh_eye_ = -1;
    gl::GLint mesh_roughness_ = -1;
    gl::GLint mesh_metallic_ = -1;
    gl::GLint mesh_emission_ = -1;
    gl::GLint mesh_transmission_ = -1;
    gl::GLint mesh_object_scale_ = -1;
    gl::GLint mesh_has_pattern_ = -1;
    gl::GLint mesh_pattern_ = -1;
    gl::GLint mesh_pattern_scale_ = -1;
    gl::GLint mesh_swap_xy_ = -1;
    gl::GLint mesh_bump_ = -1;
    gl::GLint mesh_fog_ = -1;
    gl::GLint mesh_fog_light_ = -1;
    gl::GLint mesh_fog_height_ = -1;
    gl::GLint mesh_volume_ = -1;
    gl::GLint mesh_shadow_map_ = -1;
    gl::GLint mesh_use_shadow_ = -1;
    gl::GLint mesh_light_view_proj_ = -1;
    gl::GLint mesh_shadow_texel_ = -1;
    gl::GLint mesh_normal_offset_ = -1;
    gl::GLint mesh_image_ = -1;
    gl::GLint mesh_image_mode_ = -1;
    gl::GLint mesh_second_uv_ = -1;
    gl::GLint mesh_image_scale_ = -1;
    gl::GLint mesh_image_aspect_ = -1;
    gl::GLint mesh_has_image_ = -1;
    gl::GLint mesh_alpha_mode_ = -1;
    gl::GLint mesh_alpha_cutoff_ = -1;
    gl::GLint mesh_opacity_ = -1;
    gl::GLint mesh_image_tint_ = -1;
    gl::GLint mesh_has_map_[5] = {-1, -1, -1, -1, -1};  // normal, roughness, metallic, occlusion, emission
    gl::GLint mesh_map_[5] = {-1, -1, -1, -1, -1};
    gl::GLint mesh_normal_strength_ = -1;
    gl::GLint mesh_occlusion_strength_ = -1;
    gl::GLint mesh_bounds_min_ = -1;
    gl::GLint mesh_bounds_size_ = -1;
    gl::GLint mesh_sun_direction_ = -1;
    gl::GLint mesh_sun_radiance_ = -1;
    gl::GLint mesh_ambient_ = -1;
    gl::GLint mesh_exposure_ = -1;
    gl::GLint mesh_agx_ = -1;
    gl::GLint mesh_light_count_ = -1;
    gl::GLint mesh_light_position_ = -1;
    gl::GLint mesh_light_radiance_ = -1;
    gl::GLint mesh_light_direction_ = -1;
    gl::GLint mesh_light_cone_ = -1;
    gl::GLint mesh_sky_mode_ = -1;
    gl::GLint mesh_sky_ = -1;
    gl::GLint mesh_sky_light_ = -1;
    gl::GLint mesh_sky_lod_ = -1;
    gl::GLint mesh_sky_rotation_ = -1;

    // The sky or picture around the scene (none for the studio): the panorama with mipmaps for
    // reflections, and a small copy blurred to the light a matte surface facing each way receives.
    gl::GLuint sky_program_ = 0;
    gl::GLint sky_inverse_view_proj_ = -1;
    gl::GLint sky_mode_ = -1;
    gl::GLint sky_texture_unit_ = -1;
    gl::GLint sky_rotation_ = -1;
    gl::GLint sky_ambient_ = -1;
    gl::GLint sky_exposure_ = -1;
    gl::GLint sky_agx_ = -1;
    gl::GLuint sky_texture_ = 0;
    gl::GLuint sky_light_texture_ = 0;
    std::string sky_key_;  // what the textures show; empty for none
    float sky_lod_ = 0.0f;
    // The panorama's light in bands of elevation (sum of radiance times solid angle), bottom to top,
    // for the light fog scatters toward the eye.
    static constexpr int kSkyBands = 16;
    std::array<glm::vec3, kSkyBands> sky_bands_{};

    gl::GLuint shadow_program_ = 0;
    gl::GLint shadow_model_ = -1;
    gl::GLint shadow_light_view_proj_ = -1;
    gl::GLint shadow_object_scale_ = -1;
    gl::GLint shadow_cut_ = -1;
    gl::GLint shadow_alpha_cutoff_ = -1;
    gl::GLint shadow_opacity_ = -1;
    gl::GLint shadow_image_ = -1;
    gl::GLint shadow_has_image_ = -1;
    gl::GLint shadow_image_mode_ = -1;
    gl::GLint shadow_second_uv_ = -1;
    gl::GLint shadow_image_scale_ = -1;
    gl::GLint shadow_image_aspect_ = -1;
    gl::GLint shadow_bounds_min_ = -1;
    gl::GLint shadow_bounds_size_ = -1;
    gl::GLuint shadow_framebuffer_ = 0;
    gl::GLuint shadow_texture_ = 0;
    gl::GLuint ao_program_ = 0;
    gl::GLuint blur_program_ = 0;
    gl::GLint ao_inverse_projection_ = -1;
    gl::GLint ao_projection_ = -1;
    gl::GLint ao_texel_ = -1;
    gl::GLint ao_radius_ = -1;
    gl::GLint blur_depth_ = -1;
    gl::GLint blur_inverse_projection_ = -1;
    gl::GLint ao_depth_ = -1;
    gl::GLint blur_texel_ = -1;
    gl::GLint blur_source_ = -1;
    gl::GLint mesh_ao_ = -1;
    gl::GLint mesh_use_ao_ = -1;
    gl::GLint mesh_screen_texel_ = -1;
    int ao_width_ = 0;
    int ao_height_ = 0;
    gl::GLuint ao_depth_framebuffer_ = 0;
    gl::GLuint ao_depth_texture_ = 0;
    gl::GLuint ao_framebuffer_[2] = {0, 0};  // the raw occlusion, then the softened one
    gl::GLuint ao_texture_[2] = {0, 0};
    gl::GLuint near_framebuffer_ = 0;
    gl::GLuint near_texture_ = 0;
    gl::GLint mesh_near_shadow_map_ = -1;
    gl::GLint mesh_use_near_ = -1;
    gl::GLint mesh_near_view_proj_ = -1;
    gl::GLint mesh_near_offset_ = -1;
    gl::GLint mesh_near_bias_ = -1;
    gl::GLuint lamp_framebuffer_ = 0;
    gl::GLuint lamp_texture_ = 0;
    gl::GLint mesh_lamp_shadows_ = -1;
    gl::GLint mesh_lamp_slot_ = -1;
    gl::GLint mesh_lamp_faces_ = -1;
    gl::GLint mesh_lamp_texel_ = -1;
    static constexpr int kShadowSize = 2048;
    // What the shadow maps hold, so that they are drawn again only when the scene has changed.
    std::uint64_t shadows_version_ = 0;
    bool sun_drawn_ = false;
    bool lamps_drawn_ = false;
    std::optional<glm::mat4> near_drawn_;  // the near cascade also follows the view
    glm::mat4 ao_view_proj_{0.0f};         // the view whose depths ao_depth_texture_ holds

    gl::GLuint catcher_program_ = 0;
    gl::GLint catcher_view_proj_ = -1;
    gl::GLint catcher_shadow_map_ = -1;
    gl::GLint catcher_light_view_proj_ = -1;
    gl::GLint catcher_shadow_texel_ = -1;
    gl::GLint catcher_center_ = -1;
    gl::GLint catcher_fade_start_ = -1;
    gl::GLint catcher_fade_end_ = -1;
    gl::GLuint catcher_vao_ = 0;
    gl::GLuint catcher_buffer_ = 0;

    gl::GLuint line_program_ = 0;
    gl::GLint line_view_proj_ = -1;
    gl::GLint line_depth_push_ = -1;
    gl::GLuint wire_program_ = 0;
    gl::GLint wire_model_ = -1;
    gl::GLint wire_view_proj_ = -1;
    gl::GLint wire_color_ = -1;
    gl::GLint wire_depth_push_ = -1;
    gl::GLuint grid_vao_ = 0;
    gl::GLuint grid_buffer_ = 0;
    gl::GLsizei grid_vertex_count_ = 0;
    gl::GLuint helper_vao_ = 0;
    gl::GLuint helper_buffer_ = 0;

    std::unordered_map<const Mesh*, CacheEntry> cache_;
    std::unordered_map<std::string, TextureEntry> textures_;  // keyed by the pattern's settings
    std::unordered_map<const Image*, ImageEntry> images_;
    std::unordered_map<const Image*, ImageEntry> maps_;  // the same pictures as data (normal maps and such)
    std::unordered_map<const MaterialGraph*, GraphTextureEntry> graph_textures_;  // node materials' programs
    gl::GLuint pattern_weights_ = 0;  // the patterns for node materials, made when first needed
    gl::GLuint graph_texture_for(const std::shared_ptr<const MaterialGraph>& graph);
    gl::GLuint pattern_weights_texture();
    gl::GLint mesh_has_graph_ = -1, mesh_graph_steps_ = -1, mesh_graph_ = -1, mesh_graph_data_ = -1, mesh_graph_mode_ = -1,
              mesh_graph_scale_ = -1, mesh_graph_out0_ = -1, mesh_graph_out1_ = -1, mesh_graph_patterns_ = -1;
};

}  // namespace shapeword::detail

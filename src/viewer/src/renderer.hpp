#pragma once

#include <array>

#include <memory>
#include <string>
#include <unordered_map>

#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "gl.hpp"
#include "shapeword/core/scene.hpp"

namespace shapeword::detail {

// Where the scene is seen from.
struct RenderView {
    glm::mat4 view{1.0f};
    glm::mat4 projection{1.0f};
    glm::vec3 eye{0.0f};
};

struct RenderOptions {
    bool grid = true;     // the ground grid
    bool helpers = true;  // line markers showing where lights and cameras are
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

private:
    struct GpuMesh {
        gl::GLuint vao = 0;
        gl::GLuint position_buffer = 0;
        gl::GLuint normal_buffer = 0;
        gl::GLuint index_buffer = 0;
        gl::GLuint uv_buffer = 0;
        gl::GLsizei index_count = 0;
    };
    struct CacheEntry {
        std::shared_ptr<const Mesh> mesh;  // keeps the key's address valid
        GpuMesh gpu;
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
    struct SunShadow {
        glm::mat4 view_proj{1.0f};
        glm::vec3 center{0.0f};
        float radius = 0.0f;
        bool enabled = false;
    };

    const GpuMesh& gpu_mesh_for(const std::shared_ptr<const Mesh>& mesh);
    gl::GLuint texture_for(const Material& material);
    gl::GLuint texture_for(const std::shared_ptr<const Image>& image);
    gl::GLuint map_texture_for(const std::shared_ptr<const Image>& image);  // numbers, not colors: no sRGB
    SunShadow fit_light(const Scene& scene) const;
    void draw_shadow_map(const Scene& scene, const SunShadow& light);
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
    gl::GLint shadow_image_scale_ = -1;
    gl::GLint shadow_image_aspect_ = -1;
    gl::GLint shadow_bounds_min_ = -1;
    gl::GLint shadow_bounds_size_ = -1;
    gl::GLuint shadow_framebuffer_ = 0;
    gl::GLuint shadow_texture_ = 0;
    static constexpr int kShadowSize = 2048;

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
    gl::GLuint grid_vao_ = 0;
    gl::GLuint grid_buffer_ = 0;
    gl::GLsizei grid_vertex_count_ = 0;
    gl::GLuint helper_vao_ = 0;
    gl::GLuint helper_buffer_ = 0;

    std::unordered_map<const Mesh*, CacheEntry> cache_;
    std::unordered_map<std::string, TextureEntry> textures_;  // keyed by the pattern's settings
    std::unordered_map<const Image*, ImageEntry> images_;
    std::unordered_map<const Image*, ImageEntry> maps_;  // the same pictures as data (normal maps and such)
};

}  // namespace shapeword::detail

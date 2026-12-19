#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/sky.hpp"
#include "shapeword/ops/pattern.hpp"

namespace shapeword::detail {
namespace {

constexpr const char* kMeshVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;
uniform mat4 u_model;
uniform mat4 u_view_proj;
uniform vec3 u_object_scale;
out vec3 v_world;
out vec3 v_normal;
out vec3 v_sized;  // object space with the object's scale applied: meters along its own axes
out vec2 v_uv;
void main() {
    v_uv = a_uv;
    vec4 world = u_model * vec4(a_position, 1.0);
    v_world = world.xyz;
    v_normal = mat3(transpose(inverse(u_model))) * a_normal;
    v_sized = a_position * u_object_scale;
    gl_Position = u_view_proj * world;
}
)";

// Studio lighting with a metallic-roughness material. Colors are linear; the output is gamma corrected.
constexpr const char* kMeshFragmentShader = R"(#version 330 core
in vec3 v_world;
in vec3 v_normal;
in vec3 v_sized;
in vec2 v_uv;
uniform vec3 u_color;
uniform sampler2D u_image;
uniform int u_has_image;
uniform vec3 u_image_tint;
uniform int u_alpha_mode;      // 0 opaque, 1 mask (cut out below the cutoff), 2 blend
uniform float u_alpha_cutoff;
uniform float u_opacity;       // times the image's alpha
uniform int u_image_mode;  // 0 none, 1 tile, 2 fit, 3 the mesh's uvs (the layout of the image and the maps)
uniform sampler2D u_normal_map;
uniform sampler2D u_roughness_map;
uniform sampler2D u_metallic_map;
uniform sampler2D u_occlusion_map;
uniform sampler2D u_emission_map;
uniform int u_has_normal_map;
uniform int u_has_roughness_map;
uniform int u_has_metallic_map;
uniform int u_has_occlusion_map;
uniform int u_has_emission_map;
uniform float u_normal_strength;
uniform float u_occlusion_strength;
uniform float u_image_scale;
uniform float u_image_aspect;  // height / width
uniform vec3 u_bounds_min;     // the object's sized bounding box, for fit
uniform vec3 u_bounds_size;
uniform sampler2D u_pattern;
uniform int u_has_pattern;
uniform float u_pattern_scale;
uniform int u_swap_xy;
uniform float u_bump;       // the relief's depth in meters (0: flat); its height is in the pattern's alpha
uniform float u_fog;        // fog per meter (0 none)
uniform float u_fog_height; // it thins by e every this many meters above z = 0 (0: even)
uniform vec3 u_fog_light;   // the color it takes on, lit
uniform float u_volume;     // a volume (smoke, a cloud): its density per meter; 0 for surfaces
uniform mat4 u_model;
uniform vec3 u_object_scale;
uniform sampler2DShadow u_shadow_map;
uniform int u_use_shadow;
uniform mat4 u_light_view_proj;
uniform float u_shadow_texel;   // one shadow-map texel, in shadow-map coordinates
uniform float u_normal_offset;  // one shadow-map texel, in meters
uniform vec3 u_eye;
uniform float u_roughness;
uniform float u_metallic;
uniform vec3 u_sun_direction;  // toward the sun, normalized
uniform vec3 u_sun_radiance;   // sun color times strength, scaled to this shader's units
uniform float u_ambient;       // studio fill and reflections
uniform vec3 u_emission;       // glow, already times its strength
uniform float u_transmission;  // glass: added over what is behind, which the blend tints by its color
const int kMaxLights = 8;
uniform int u_light_count;
uniform vec3 u_light_position[kMaxLights];
uniform vec3 u_light_radiance[kMaxLights];   // at 1 m
uniform vec3 u_light_direction[kMaxLights];  // spot axis
uniform vec2 u_light_cone[kMaxLights];       // cosines of the outer and inner cone angles
uniform int u_sky_mode;         // 0 the studio, 1 a panorama (daylight sky or picture)
uniform sampler2D u_sky;        // the panorama, linear, with mipmaps
uniform sampler2D u_sky_light;  // the light a matte surface facing each way receives from it
uniform float u_sky_lod;        // the panorama's smallest mipmap level
uniform float u_sky_rotation;   // radians about Z
out vec4 frag_color;
uniform float u_exposure;  // 2^stops
uniform int u_agx;         // 1: AgX view transform, 0: standard
// Same as shapeword::display_color: linear light to gamma-encoded screen colors.
vec3 agx_contrast(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}
vec3 display(vec3 linear) {
    vec3 c = linear * u_exposure;
    if (u_agx == 0) return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
    const mat3 inset = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                            0.0784335999999992, 0.878468636469772, 0.0784336,
                            0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 outset = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                             -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                             -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    vec3 v = inset * max(c, vec3(0.0));
    v = clamp(log2(max(v, vec3(1e-10))), -12.47393, 4.026069);
    v = (v + 12.47393) / 16.50000;
    return clamp(outset * agx_contrast(v), 0.0, 1.0);
}

// Same layout as shapeword::panorama_uv: the middle faces +X, the top row looks up.
vec2 sky_uv(vec3 d) {
    return vec2(0.5 - (atan(d.y, d.x) - u_sky_rotation) / 6.2831853, acos(clamp(d.z, -1.0, 1.0)) / 3.1415927);
}

// A soft studio environment: grey floor, bright horizon band, light sky and a large softbox
// toward the sun. Metals show mostly this, so it must not be dark. Rough surfaces see it blurred.
vec3 environment(vec3 dir, float roughness) {
    if (u_sky_mode == 1) return textureLod(u_sky, sky_uv(dir), roughness * max(u_sky_lod - 1.0, 0.0)).rgb * u_ambient;
    vec3 floor_color = vec3(0.16, 0.155, 0.15);
    vec3 horizon = vec3(0.85, 0.85, 0.85);
    vec3 sky = vec3(0.55, 0.60, 0.68);
    float blur = 0.15 + 0.6 * roughness;
    vec3 sharp = dir.z < 0.0 ? mix(horizon, floor_color, smoothstep(0.0, blur, -dir.z))
                             : mix(horizon, sky, smoothstep(0.0, blur, dir.z));
    sharp *= u_ambient;
    float softbox = smoothstep(0.80 - 0.4 * roughness, 0.93, dot(dir, u_sun_direction));
    sharp += 2.67 * u_sun_radiance * softbox * (1.0 - 0.7 * roughness);
    return mix(sharp, vec3(0.27) * u_ambient + 0.3 * u_sun_radiance, roughness * roughness);
}

// How much of its surroundings a surface reflects, for its roughness and the viewing angle
// (Karis' fit of the split-sum GGX integral). Rough surfaces seen edge-on reflect far less than a
// plain Fresnel term says, as in renders.
vec3 reflectance(vec3 f0, float roughness, float nv) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// Same box projection as ops::pattern_uv: v follows the object's Y wherever the face contains it.
// Same projection as ops::image_uv: upright and readable from outside each face.
vec2 image_uv() {
    if (u_image_mode == 3) return v_uv;
    vec3 p = v_sized;
    vec3 n = cross(dFdx(p), dFdy(p));
    vec3 a = abs(n);
    vec3 bmax = u_bounds_min + u_bounds_size;
    float across, across_min, across_size, up, up_min, up_size;
    if (a.x >= a.y && a.x >= a.z) {
        float side = n.x >= 0.0 ? 1.0 : -1.0;
        across = side * p.y; across_min = side > 0.0 ? u_bounds_min.y : -bmax.y; across_size = u_bounds_size.y;
        up = p.z; up_min = u_bounds_min.z; up_size = u_bounds_size.z;
    } else if (a.y >= a.z) {
        float side = n.y >= 0.0 ? -1.0 : 1.0;
        across = side * p.x; across_min = side > 0.0 ? u_bounds_min.x : -bmax.x; across_size = u_bounds_size.x;
        up = p.z; up_min = u_bounds_min.z; up_size = u_bounds_size.z;
    } else {
        float side = n.z >= 0.0 ? 1.0 : -1.0;
        across = side * p.x; across_min = side > 0.0 ? u_bounds_min.x : -bmax.x; across_size = u_bounds_size.x;
        up = p.y; up_min = u_bounds_min.y; up_size = u_bounds_size.y;
    }
    if (u_image_mode == 1) return vec2(across / u_image_scale, -up / (u_image_scale * u_image_aspect));
    return vec2((across - across_min) / max(across_size, 1e-6), 1.0 - (up - up_min) / max(up_size, 1e-6));
}

// The fog between two points: even, or thinning with height above z = 0 as in renders.
float fog_depth(vec3 a, vec3 b) {
    float len = length(b - a);
    if (u_fog_height <= 0.0) return u_fog * len;
    float za = max(a.z, 0.0), zb = max(b.z, 0.0), dz = zb - za;
    if (abs(dz) < 1e-3) return u_fog * exp(-0.5 * (za + zb) / u_fog_height) * len;
    return u_fog * len * u_fog_height / dz * (exp(-za / u_fog_height) - exp(-zb / u_fog_height));
}

// How many times the picture is halved where this pixel samples it.
float mip_level(vec2 uv) {
    vec2 texels = uv * vec2(textureSize(u_image, 0));
    vec2 dx = dFdx(texels), dy = dFdy(texels);
    return max(0.0, 0.5 * log2(max(dot(dx, dx), dot(dy, dy))));
}

vec3 base_color() {
    if (u_image_mode != 0 && u_has_image != 0) return texture(u_image, image_uv()).rgb * u_image_tint;  // sRGB texture: sampled as linear
    if (u_has_pattern == 0) return u_color;
    vec3 p = u_swap_xy != 0 ? v_sized.yxz : v_sized;
    vec3 a = abs(cross(dFdx(p), dFdy(p)));
    vec2 uv = a.x >= a.y && a.x >= a.z ? p.zy : (a.y >= a.z ? p.xz : p.xy);
    return texture(u_pattern, uv / u_pattern_scale).rgb;  // sRGB texture: sampled as linear
}

// The normal tilted down the slope of the pattern's relief, as the path tracer does it.
vec3 bumped(vec3 n) {
    if (u_has_pattern == 0 || u_image_mode != 0 || u_bump <= 0.0) return n;
    vec3 p = u_swap_xy != 0 ? v_sized.yxz : v_sized;
    vec3 a = abs(cross(dFdx(p), dFdy(p)));
    vec2 uv;
    vec3 tu, tv;
    if (a.x >= a.y && a.x >= a.z) { uv = p.zy; tu = vec3(0, 0, 1); tv = vec3(0, 1, 0); }
    else if (a.y >= a.z) { uv = p.xz; tu = vec3(1, 0, 0); tv = vec3(0, 0, 1); }
    else { uv = p.xy; tu = vec3(1, 0, 0); tv = vec3(0, 1, 0); }
    if (u_swap_xy != 0) { tu = tu.yxz; tv = tv.yxz; }
    uv /= u_pattern_scale;
    const float e = 1.5 / 512.0;
    float du = (texture(u_pattern, uv + vec2(e, 0.0)).a - texture(u_pattern, uv - vec2(e, 0.0)).a) / (2.0 * e);
    float dv = (texture(u_pattern, uv + vec2(0.0, e)).a - texture(u_pattern, uv - vec2(0.0, e)).a) / (2.0 * e);
    vec3 wu = mat3(u_model) * (tu / u_object_scale), wv = mat3(u_model) * (tv / u_object_scale);
    vec3 slope = (u_bump / u_pattern_scale) * (du * wu / dot(wu, wu) + dv * wv / dot(wv, wv));
    return normalize(n - (slope - n * dot(n, slope)));
}

// The normal tilted by the normal map, on a tangent frame found from how the picture runs across the
// screen (the renders use MikkTSpace's, which this follows closely on smooth meshes).
vec3 mapped(vec3 n, vec2 uv) {
    if (u_has_normal_map == 0 || u_image_mode == 0) return n;
    vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
    vec2 duv1 = dFdx(uv), duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;  // along +u
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;  // along +v, down the picture
    float scale = max(dot(t, t), dot(b, b));
    if (scale <= 0.0) return n;
    scale = inversesqrt(scale);
    t *= scale;
    b *= -scale;  // up the picture: the map's +Y
    vec3 m = texture(u_normal_map, uv).xyz * 2.0 - 1.0;
    m.xy *= u_normal_strength;
    vec3 r = t * m.x + b * m.y + n * max(m.z, 0.0);
    return dot(r, r) > 1e-12 ? normalize(r) : n;
}

// 1 = in sunlight, 0 = in shadow, softened by sampling a 4 x 4 neighbourhood.
float sunlit(vec3 n) {
    if (u_use_shadow == 0) return 1.0;
    vec4 l = u_light_view_proj * vec4(v_world + n * u_normal_offset * 1.5, 1.0);
    vec3 p = l.xyz / l.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float sum = 0.0;
    for (int x = -2; x < 2; ++x) {
        for (int y = -2; y < 2; ++y) {
            sum += texture(u_shadow_map, vec3(p.xy + (vec2(x, y) + 0.5) * u_shadow_texel, p.z - 0.0005));
        }
    }
    return sum / 16.0;
}

void main() {
    vec3 n = bumped(normalize(v_normal));
    vec2 uv = u_image_mode != 0 ? image_uv() : vec2(0.0);
    float alpha = u_opacity;
    if (u_has_image != 0 && u_image_mode != 0) {
        // Farther away the picture is averaged (mipmaps), which thins cut-out details such as
        // fences, twigs and lettering until they vanish: their alpha is read from a sharper level.
        // Smooth alpha reads the same at every level, so where a gradient is cut does not move.
        alpha *= u_alpha_mode == 1 ? textureLod(u_image, uv, 0.5 * mip_level(uv)).a : texture(u_image, uv).a;
    }
    if (u_alpha_mode == 1 && alpha < u_alpha_cutoff) discard;  // cut out
    n = mapped(n, uv);
    if (!gl_FrontFacing) n = -n;  // light the back of open surfaces too
    vec3 albedo = base_color();
    float metallic = u_metallic;
    if (u_has_metallic_map != 0) metallic *= texture(u_metallic_map, uv).b;
    float occlusion = u_has_occlusion_map != 0 ? mix(1.0, texture(u_occlusion_map, uv).r, u_occlusion_strength) : 1.0;
    vec3 emission = u_emission;
    if (u_has_emission_map != 0) emission *= texture(u_emission_map, uv).rgb;
    vec3 to_eye = normalize(u_eye - v_world);
    float head_light = max(dot(n, to_eye), 0.0);
    vec3 ambient = mix(vec3(0.10, 0.09, 0.08), vec3(0.22, 0.24, 0.28), 0.5 + 0.5 * n.z);

    float roughness = u_roughness;
    if (u_has_roughness_map != 0) roughness *= texture(u_roughness_map, uv).g;
    roughness = clamp(roughness, 0.03, 1.0);
    vec3 f0 = mix(vec3(0.04), albedo, metallic);  // reflectance at normal incidence
    vec3 fresnel = reflectance(f0, roughness, max(head_light, 1e-3));
    float shininess = exp2(mix(11.0, 1.5, roughness));

    // Direct light: the sun, then the lamps. Each adds diffuse light and a highlight.
    vec3 sun_light = u_sun_radiance * max(dot(n, u_sun_direction), 0.0);
    if (dot(u_sun_radiance, u_sun_radiance) > 0.0) sun_light *= sunlit(n);
    vec3 direct = sun_light;
    vec3 highlights = sun_light * pow(max(dot(n, normalize(u_sun_direction + to_eye)), 0.0), shininess);
    vec3 scattered = u_sun_radiance * 0.5;  // a volume scatters light from every side alike
    if (u_volume > 0.0 && dot(u_sun_radiance, u_sun_radiance) > 0.0) scattered *= sunlit(n);
    for (int i = 0; i < u_light_count; ++i) {
        vec3 to_light = u_light_position[i] - v_world;
        float distance2 = max(dot(to_light, to_light), 0.0025);
        vec3 l = to_light * inversesqrt(distance2);
        // An area light (cone -3): brightest straight ahead, 4 times a point lamp of the same power.
        float cone = u_light_cone[i].x < -2.5 ? 4.0 * max(dot(-l, u_light_direction[i]), 0.0)
                                              : smoothstep(u_light_cone[i].x, u_light_cone[i].y, dot(-l, u_light_direction[i]));
        vec3 light = u_light_radiance[i] * (cone * max(dot(n, l), 0.0) / distance2);
        direct += light;
        highlights += light * pow(max(dot(n, normalize(l + to_eye)), 0.0), shininess);
        scattered += u_light_radiance[i] * (cone / distance2);
    }

    vec3 fill = u_sky_mode == 1 ? texture(u_sky_light, sky_uv(n)).rgb : ambient + 0.45 * head_light;
    vec3 diffuse = albedo * (1.0 - metallic) * (u_ambient * fill * occlusion + direct);
    vec3 specular = f0 * highlights * (shininess + 2.0) / 8.0 * 0.75;
    vec3 reflection = fresnel * environment(reflect(-to_eye, n), roughness) * occlusion;

    // Glass loses its diffuse look: what is behind shows through, tinted by the blend, and the
    // reflections are added on top. Sums of gamma-encoded light come out too bright, hence the scale.
    vec3 color = diffuse * (1.0 - u_transmission) + specular + reflection + emission;
    // A volume has no surface: the light it scatters, and its glow over its depth (blended by its opacity).
    if (u_volume > 0.0) color = albedo * (u_ambient * fill * 0.8 + scattered) + emission / u_volume;
    if (u_fog > 0.0) color = mix(color, u_fog_light, 1.0 - exp(-fog_depth(u_eye, v_world)));  // a simple haze
    frag_color = vec4(display(color) * (1.0 - 0.5 * u_transmission), u_alpha_mode == 2 ? clamp(alpha, 0.0, 1.0) : 1.0);
}
)";

constexpr const char* kShadowVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;
uniform mat4 u_model;
uniform mat4 u_light_view_proj;
uniform vec3 u_object_scale;
out vec3 v_sized;
out vec3 v_sized_normal;
out vec2 v_uv;
void main() {
    v_uv = a_uv;
    v_sized = a_position * u_object_scale;
    v_sized_normal = a_normal / u_object_scale;
    gl_Position = u_light_view_proj * u_model * vec4(a_position, 1.0);
}
)";

// Cut-out surfaces leave holes in their shadows; see-through (blend) ones cast shadow where they
// are at least half there. The picture is laid on as in the mesh shader, its sides told apart by
// the surface's normal (the light's view may see a face from the other side).
constexpr const char* kShadowFragmentShader = R"(#version 330 core
in vec3 v_sized;
in vec3 v_sized_normal;
in vec2 v_uv;
uniform int u_cut;           // 0: solid
uniform float u_alpha_cutoff;
uniform float u_opacity;
uniform sampler2D u_image;
uniform int u_has_image;
uniform int u_image_mode;    // 1 tile, 2 fit, 3 the mesh's uvs
uniform float u_image_scale;
uniform float u_image_aspect;
uniform vec3 u_bounds_min;
uniform vec3 u_bounds_size;
vec2 image_uv() {
    if (u_image_mode == 3) return v_uv;
    vec3 p = v_sized;
    vec3 n = v_sized_normal;
    vec3 a = abs(n);
    vec3 bmax = u_bounds_min + u_bounds_size;
    float across, across_min, across_size, up, up_min, up_size;
    if (a.x >= a.y && a.x >= a.z) {
        float side = n.x >= 0.0 ? 1.0 : -1.0;
        across = side * p.y; across_min = side > 0.0 ? u_bounds_min.y : -bmax.y; across_size = u_bounds_size.y;
        up = p.z; up_min = u_bounds_min.z; up_size = u_bounds_size.z;
    } else if (a.y >= a.z) {
        float side = n.y >= 0.0 ? -1.0 : 1.0;
        across = side * p.x; across_min = side > 0.0 ? u_bounds_min.x : -bmax.x; across_size = u_bounds_size.x;
        up = p.z; up_min = u_bounds_min.z; up_size = u_bounds_size.z;
    } else {
        float side = n.z >= 0.0 ? 1.0 : -1.0;
        across = side * p.x; across_min = side > 0.0 ? u_bounds_min.x : -bmax.x; across_size = u_bounds_size.x;
        up = p.y; up_min = u_bounds_min.y; up_size = u_bounds_size.y;
    }
    if (u_image_mode == 1) return vec2(across / u_image_scale, -up / (u_image_scale * u_image_aspect));
    return vec2((across - across_min) / max(across_size, 1e-6), 1.0 - (up - up_min) / max(up_size, 1e-6));
}
void main() {
    if (u_cut == 0) return;
    float alpha = u_opacity;
    if (u_has_image != 0 && u_image_mode != 0) {
        vec2 uv = image_uv();
        vec2 texels = uv * vec2(textureSize(u_image, 0));
        vec2 dx = dFdx(texels), dy = dFdy(texels);
        alpha *= textureLod(u_image, uv, 0.25 * max(0.0, log2(max(dot(dx, dx), dot(dy, dy))))).a;  // a sharper level, as in the mesh shader
    }
    if (alpha < u_alpha_cutoff) discard;
}
)";

// A transparent ground plane at z = 0 that only shows the shadows falling on it, so objects
// visibly rest on (or float above) the ground.
constexpr const char* kCatcherVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;  // unit square corner
uniform mat4 u_view_proj;
uniform vec2 u_center;
uniform float u_half_size;
uniform float u_ground_z;
out vec3 v_world;
void main() {
    v_world = vec3(u_center + a_position.xy * u_half_size, u_ground_z);
    gl_Position = u_view_proj * vec4(v_world, 1.0);
}
)";

constexpr const char* kCatcherFragmentShader = R"(#version 330 core
in vec3 v_world;
uniform sampler2DShadow u_shadow_map;
uniform mat4 u_light_view_proj;
uniform float u_shadow_texel;
uniform vec2 u_center;
uniform float u_fade_start;
uniform float u_fade_end;
out vec4 frag_color;
void main() {
    vec4 l = u_light_view_proj * vec4(v_world, 1.0);
    vec3 p = l.xyz / l.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) discard;
    float lit = 0.0;
    for (int x = -2; x < 2; ++x) {
        for (int y = -2; y < 2; ++y) {
            lit += texture(u_shadow_map, vec3(p.xy + (vec2(x, y) + 0.5) * u_shadow_texel, p.z - 0.0005));
        }
    }
    lit /= 16.0;
    float fade = 1.0 - smoothstep(u_fade_start, u_fade_end, length(v_world.xy - u_center));
    frag_color = vec4(0.0, 0.0, 0.0, (1.0 - lit) * 0.45 * fade);
}
)";

constexpr const char* kLineVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_color;
uniform mat4 u_view_proj;
uniform float u_depth_push;  // the grid: a step back in depth, so a floor lying on it hides it
out vec3 v_color;
void main() {
    v_color = a_color;
    gl_Position = u_view_proj * vec4(a_position, 1.0);
    gl_Position.z += u_depth_push * gl_Position.w;
}
)";

constexpr const char* kLineFragmentShader = R"(#version 330 core
in vec3 v_color;
out vec4 frag_color;
void main() {
    frag_color = vec4(pow(v_color, vec3(1.0 / 2.2)), 1.0);
}
)";

// The surroundings behind everything: one triangle covering the screen, looking up each pixel's
// direction in the panorama (or the studio, as shapeword::studio_sky).
constexpr const char* kSkyVertexShader = R"(#version 330 core
out vec2 v_ndc;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    v_ndc = p;
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

constexpr const char* kSkyFragmentShader = R"(#version 330 core
in vec2 v_ndc;
uniform mat4 u_inverse_view_proj;
uniform int u_sky_mode;
uniform sampler2D u_sky;
uniform float u_sky_rotation;
uniform float u_ambient;
out vec4 frag_color;
uniform float u_exposure;  // 2^stops
uniform int u_agx;         // 1: AgX view transform, 0: standard
// Same as shapeword::display_color: linear light to gamma-encoded screen colors.
vec3 agx_contrast(vec3 x) {
    vec3 x2 = x * x;
    vec3 x4 = x2 * x2;
    return 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;
}
vec3 display(vec3 linear) {
    vec3 c = linear * u_exposure;
    if (u_agx == 0) return pow(clamp(c, 0.0, 1.0), vec3(1.0 / 2.2));
    const mat3 inset = mat3(0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                            0.0784335999999992, 0.878468636469772, 0.0784336,
                            0.0792237451477643, 0.0791661274605434, 0.879142973793104);
    const mat3 outset = mat3(1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                             -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                             -0.0990297440797205, -0.0989611768448433, 1.15107367264116);
    vec3 v = inset * max(c, vec3(0.0));
    v = clamp(log2(max(v, vec3(1e-10))), -12.47393, 4.026069);
    v = (v + 12.47393) / 16.50000;
    return clamp(outset * agx_contrast(v), 0.0, 1.0);
}
void main() {
    vec4 near = u_inverse_view_proj * vec4(v_ndc, -1.0, 1.0);
    vec4 far = u_inverse_view_proj * vec4(v_ndc, 1.0, 1.0);
    vec3 d = normalize(far.xyz / far.w - near.xyz / near.w);
    vec3 color;
    if (u_sky_mode == 1) {
        vec2 uv = vec2(0.5 - (atan(d.y, d.x) - u_sky_rotation) / 6.2831853, acos(clamp(d.z, -1.0, 1.0)) / 3.1415927);
        color = textureLod(u_sky, uv, 0.0).rgb;
    } else {
        vec3 horizon = vec3(0.85);
        color = d.z < 0.0 ? mix(horizon, vec3(0.16, 0.155, 0.15), smoothstep(0.0, 0.15, -d.z))
                          : mix(horizon, vec3(0.55, 0.60, 0.68), smoothstep(0.0, 0.15, d.z));
    }
    frag_color = vec4(display(color * u_ambient), 1.0);
}
)";

// Averages the panorama down to w x h, each cell covering the same share of the picture.
std::vector<glm::vec3> resample(const SkyImage& image, int w, int h) {
    std::vector<glm::vec3> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h), glm::vec3(0.0f));
    for (int cy = 0; cy < h; ++cy) {
        const int y0 = cy * image.height / h, y1 = std::max(y0 + 1, (cy + 1) * image.height / h);
        for (int cx = 0; cx < w; ++cx) {
            const int x0 = cx * image.width / w, x1 = std::max(x0 + 1, (cx + 1) * image.width / w);
            glm::vec3 sum(0.0f);
            for (int y = y0; y < y1; ++y) {
                for (int x = x0; x < x1; ++x) {
                    const float* p = &image.rgb[(static_cast<std::size_t>(y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x)) * 3];
                    sum += glm::vec3(p[0], p[1], p[2]);
                }
            }
            out[static_cast<std::size_t>(cy) * static_cast<std::size_t>(w) + static_cast<std::size_t>(cx)] =
                sum / static_cast<float>((y1 - y0) * (x1 - x0));
        }
    }
    return out;
}

gl::GLuint compile_shader(gl::GLenum type, const char* source) {
    const gl::GLuint shader = gl::CreateShader(type);
    gl::ShaderSource(shader, 1, &source, nullptr);
    gl::CompileShader(shader);
    gl::GLint ok = 0;
    gl::GetShaderiv(shader, gl::COMPILE_STATUS, &ok);
    if (!ok) {
        gl::GLint length = 0;
        gl::GetShaderiv(shader, gl::INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        gl::GetShaderInfoLog(shader, length, nullptr, log.data());
        gl::DeleteShader(shader);
        throw std::runtime_error("shader failed to compile: " + log);
    }
    return shader;
}

gl::GLuint link_program(const char* vertex_source, const char* fragment_source) {
    const gl::GLuint vertex = compile_shader(gl::VERTEX_SHADER, vertex_source);
    gl::GLuint fragment = 0;
    try {
        fragment = compile_shader(gl::FRAGMENT_SHADER, fragment_source);
    } catch (...) {
        gl::DeleteShader(vertex);
        throw;
    }
    const gl::GLuint program = gl::CreateProgram();
    gl::AttachShader(program, vertex);
    gl::AttachShader(program, fragment);
    gl::LinkProgram(program);
    gl::DeleteShader(vertex);
    gl::DeleteShader(fragment);

    gl::GLint ok = 0;
    gl::GetProgramiv(program, gl::LINK_STATUS, &ok);
    if (!ok) {
        gl::GLint length = 0;
        gl::GetProgramiv(program, gl::INFO_LOG_LENGTH, &length);
        std::string log(static_cast<std::size_t>(length > 1 ? length : 1), '\0');
        gl::GetProgramInfoLog(program, length, nullptr, log.data());
        gl::DeleteProgram(program);
        throw std::runtime_error("shader program failed to link: " + log);
    }
    return program;
}

template <typename T>
gl::GLsizeiptr byte_size(const std::vector<T>& v) {
    return static_cast<gl::GLsizeiptr>(v.size() * sizeof(T));
}

// How much a volume (smoke, a cloud) hides what is behind it, through its middle: its density over its
// mean depth (4 V / S of its box), thinner on average with noise. `density` is that density.
float volume_opacity(const Scene& scene, const Object& o, float& density) {
    const glm::vec3 s = scene.world_bounds(o).size();
    const float faces = s.x * s.y + s.y * s.z + s.z * s.x;
    const float depth = faces > 0.0f ? 2.0f * s.x * s.y * s.z / faces : 0.0f;
    // Noise breaks a volume into puffs with clear gaps: on average full noise lets through about
    // as much as a tenth of its density would.
    density = std::max(o.material.volume_density * (1.0f - 0.9f * std::clamp(o.material.volume_noise, 0.0f, 1.0f)), 1e-6f);
    return 1.0f - std::exp(-density * depth);
}

}  // namespace

Renderer::Renderer() {
    try {
        mesh_program_ = link_program(kMeshVertexShader, kMeshFragmentShader);
        mesh_model_ = gl::GetUniformLocation(mesh_program_, "u_model");
        mesh_view_proj_ = gl::GetUniformLocation(mesh_program_, "u_view_proj");
        mesh_color_ = gl::GetUniformLocation(mesh_program_, "u_color");
        mesh_eye_ = gl::GetUniformLocation(mesh_program_, "u_eye");
        mesh_roughness_ = gl::GetUniformLocation(mesh_program_, "u_roughness");
        mesh_metallic_ = gl::GetUniformLocation(mesh_program_, "u_metallic");
        mesh_emission_ = gl::GetUniformLocation(mesh_program_, "u_emission");
        mesh_transmission_ = gl::GetUniformLocation(mesh_program_, "u_transmission");
        mesh_object_scale_ = gl::GetUniformLocation(mesh_program_, "u_object_scale");
        mesh_has_pattern_ = gl::GetUniformLocation(mesh_program_, "u_has_pattern");
        mesh_pattern_ = gl::GetUniformLocation(mesh_program_, "u_pattern");
        mesh_pattern_scale_ = gl::GetUniformLocation(mesh_program_, "u_pattern_scale");
        mesh_swap_xy_ = gl::GetUniformLocation(mesh_program_, "u_swap_xy");
        mesh_bump_ = gl::GetUniformLocation(mesh_program_, "u_bump");
        mesh_shadow_map_ = gl::GetUniformLocation(mesh_program_, "u_shadow_map");
        mesh_use_shadow_ = gl::GetUniformLocation(mesh_program_, "u_use_shadow");
        mesh_light_view_proj_ = gl::GetUniformLocation(mesh_program_, "u_light_view_proj");
        mesh_shadow_texel_ = gl::GetUniformLocation(mesh_program_, "u_shadow_texel");
        mesh_normal_offset_ = gl::GetUniformLocation(mesh_program_, "u_normal_offset");
        mesh_image_ = gl::GetUniformLocation(mesh_program_, "u_image");
        mesh_image_mode_ = gl::GetUniformLocation(mesh_program_, "u_image_mode");
        mesh_image_scale_ = gl::GetUniformLocation(mesh_program_, "u_image_scale");
        mesh_image_aspect_ = gl::GetUniformLocation(mesh_program_, "u_image_aspect");
        mesh_has_image_ = gl::GetUniformLocation(mesh_program_, "u_has_image");
        mesh_alpha_mode_ = gl::GetUniformLocation(mesh_program_, "u_alpha_mode");
        mesh_alpha_cutoff_ = gl::GetUniformLocation(mesh_program_, "u_alpha_cutoff");
        mesh_opacity_ = gl::GetUniformLocation(mesh_program_, "u_opacity");
        mesh_image_tint_ = gl::GetUniformLocation(mesh_program_, "u_image_tint");
        static const char* const kMapNames[5] = {"normal", "roughness", "metallic", "occlusion", "emission"};
        for (int i = 0; i < 5; ++i) {
            mesh_map_[i] = gl::GetUniformLocation(mesh_program_, (std::string("u_") + kMapNames[i] + "_map").c_str());
            mesh_has_map_[i] = gl::GetUniformLocation(mesh_program_, (std::string("u_has_") + kMapNames[i] + "_map").c_str());
        }
        mesh_normal_strength_ = gl::GetUniformLocation(mesh_program_, "u_normal_strength");
        mesh_occlusion_strength_ = gl::GetUniformLocation(mesh_program_, "u_occlusion_strength");
        mesh_bounds_min_ = gl::GetUniformLocation(mesh_program_, "u_bounds_min");
        mesh_bounds_size_ = gl::GetUniformLocation(mesh_program_, "u_bounds_size");
        mesh_sun_direction_ = gl::GetUniformLocation(mesh_program_, "u_sun_direction");
        mesh_sun_radiance_ = gl::GetUniformLocation(mesh_program_, "u_sun_radiance");
        mesh_ambient_ = gl::GetUniformLocation(mesh_program_, "u_ambient");
        mesh_exposure_ = gl::GetUniformLocation(mesh_program_, "u_exposure");
        mesh_agx_ = gl::GetUniformLocation(mesh_program_, "u_agx");
        mesh_fog_ = gl::GetUniformLocation(mesh_program_, "u_fog");
        mesh_fog_light_ = gl::GetUniformLocation(mesh_program_, "u_fog_light");
        mesh_fog_height_ = gl::GetUniformLocation(mesh_program_, "u_fog_height");
        mesh_volume_ = gl::GetUniformLocation(mesh_program_, "u_volume");
        mesh_light_count_ = gl::GetUniformLocation(mesh_program_, "u_light_count");
        mesh_light_position_ = gl::GetUniformLocation(mesh_program_, "u_light_position");
        mesh_light_radiance_ = gl::GetUniformLocation(mesh_program_, "u_light_radiance");
        mesh_light_direction_ = gl::GetUniformLocation(mesh_program_, "u_light_direction");
        mesh_light_cone_ = gl::GetUniformLocation(mesh_program_, "u_light_cone");
        mesh_sky_mode_ = gl::GetUniformLocation(mesh_program_, "u_sky_mode");
        mesh_sky_ = gl::GetUniformLocation(mesh_program_, "u_sky");
        mesh_sky_light_ = gl::GetUniformLocation(mesh_program_, "u_sky_light");
        mesh_sky_lod_ = gl::GetUniformLocation(mesh_program_, "u_sky_lod");
        mesh_sky_rotation_ = gl::GetUniformLocation(mesh_program_, "u_sky_rotation");

        sky_program_ = link_program(kSkyVertexShader, kSkyFragmentShader);
        sky_inverse_view_proj_ = gl::GetUniformLocation(sky_program_, "u_inverse_view_proj");
        sky_mode_ = gl::GetUniformLocation(sky_program_, "u_sky_mode");
        sky_texture_unit_ = gl::GetUniformLocation(sky_program_, "u_sky");
        sky_rotation_ = gl::GetUniformLocation(sky_program_, "u_sky_rotation");
        sky_ambient_ = gl::GetUniformLocation(sky_program_, "u_ambient");
        sky_exposure_ = gl::GetUniformLocation(sky_program_, "u_exposure");
        sky_agx_ = gl::GetUniformLocation(sky_program_, "u_agx");

        shadow_program_ = link_program(kShadowVertexShader, kShadowFragmentShader);
        shadow_model_ = gl::GetUniformLocation(shadow_program_, "u_model");
        shadow_light_view_proj_ = gl::GetUniformLocation(shadow_program_, "u_light_view_proj");
        shadow_object_scale_ = gl::GetUniformLocation(shadow_program_, "u_object_scale");
        shadow_cut_ = gl::GetUniformLocation(shadow_program_, "u_cut");
        shadow_alpha_cutoff_ = gl::GetUniformLocation(shadow_program_, "u_alpha_cutoff");
        shadow_opacity_ = gl::GetUniformLocation(shadow_program_, "u_opacity");
        shadow_image_ = gl::GetUniformLocation(shadow_program_, "u_image");
        shadow_has_image_ = gl::GetUniformLocation(shadow_program_, "u_has_image");
        shadow_image_mode_ = gl::GetUniformLocation(shadow_program_, "u_image_mode");
        shadow_image_scale_ = gl::GetUniformLocation(shadow_program_, "u_image_scale");
        shadow_image_aspect_ = gl::GetUniformLocation(shadow_program_, "u_image_aspect");
        shadow_bounds_min_ = gl::GetUniformLocation(shadow_program_, "u_bounds_min");
        shadow_bounds_size_ = gl::GetUniformLocation(shadow_program_, "u_bounds_size");

        catcher_program_ = link_program(kCatcherVertexShader, kCatcherFragmentShader);
        catcher_view_proj_ = gl::GetUniformLocation(catcher_program_, "u_view_proj");
        catcher_shadow_map_ = gl::GetUniformLocation(catcher_program_, "u_shadow_map");
        catcher_light_view_proj_ = gl::GetUniformLocation(catcher_program_, "u_light_view_proj");
        catcher_shadow_texel_ = gl::GetUniformLocation(catcher_program_, "u_shadow_texel");
        catcher_center_ = gl::GetUniformLocation(catcher_program_, "u_center");
        catcher_fade_start_ = gl::GetUniformLocation(catcher_program_, "u_fade_start");
        catcher_fade_end_ = gl::GetUniformLocation(catcher_program_, "u_fade_end");

        line_program_ = link_program(kLineVertexShader, kLineFragmentShader);
        line_view_proj_ = gl::GetUniformLocation(line_program_, "u_view_proj");
        line_depth_push_ = gl::GetUniformLocation(line_program_, "u_depth_push");

        build_grid();
        gl::GenVertexArrays(1, &helper_vao_);
        gl::BindVertexArray(helper_vao_);
        gl::GenBuffers(1, &helper_buffer_);
        gl::BindBuffer(gl::ARRAY_BUFFER, helper_buffer_);
        constexpr auto stride = static_cast<gl::GLsizei>(2 * sizeof(glm::vec3));
        gl::EnableVertexAttribArray(0);
        gl::VertexAttribPointer(0, 3, gl::FLOAT, 0, stride, nullptr);
        gl::EnableVertexAttribArray(1);
        gl::VertexAttribPointer(1, 3, gl::FLOAT, 0, stride, reinterpret_cast<const void*>(sizeof(glm::vec3)));
        gl::BindVertexArray(0);
        build_shadow_target();
        build_catcher();
    } catch (...) {
        release();
        throw;
    }
}

Renderer::~Renderer() {
    release();
}

void Renderer::release() {
    for (auto& [key, entry] : cache_) {
        destroy(entry.gpu);
    }
    cache_.clear();
    for (auto& [key, entry] : textures_) {
        gl::DeleteTextures(1, &entry.texture);
    }
    textures_.clear();
    for (auto& [key, entry] : images_) {
        gl::DeleteTextures(1, &entry.texture);
    }
    for (auto& [key, entry] : maps_) {
        gl::DeleteTextures(1, &entry.texture);
    }
    maps_.clear();
    images_.clear();
    if (shadow_framebuffer_ != 0) {
        gl::DeleteFramebuffers(1, &shadow_framebuffer_);
        shadow_framebuffer_ = 0;
    }
    if (shadow_texture_ != 0) {
        gl::DeleteTextures(1, &shadow_texture_);
        shadow_texture_ = 0;
    }
    if (catcher_buffer_ != 0) {
        gl::DeleteBuffers(1, &catcher_buffer_);
        catcher_buffer_ = 0;
    }
    if (catcher_vao_ != 0) {
        gl::DeleteVertexArrays(1, &catcher_vao_);
        catcher_vao_ = 0;
    }
    for (gl::GLuint* texture : {&sky_texture_, &sky_light_texture_}) {
        if (*texture != 0) {
            gl::DeleteTextures(1, texture);
            *texture = 0;
        }
    }
    sky_key_.clear();
    for (gl::GLuint* program : {&shadow_program_, &catcher_program_, &sky_program_}) {
        if (*program != 0) {
            gl::DeleteProgram(*program);
            *program = 0;
        }
    }
    if (helper_buffer_ != 0) {
        gl::DeleteBuffers(1, &helper_buffer_);
        helper_buffer_ = 0;
    }
    if (helper_vao_ != 0) {
        gl::DeleteVertexArrays(1, &helper_vao_);
        helper_vao_ = 0;
    }
    if (grid_buffer_ != 0) {
        gl::DeleteBuffers(1, &grid_buffer_);
        grid_buffer_ = 0;
    }
    if (grid_vao_ != 0) {
        gl::DeleteVertexArrays(1, &grid_vao_);
        grid_vao_ = 0;
    }
    if (line_program_ != 0) {
        gl::DeleteProgram(line_program_);
        line_program_ = 0;
    }
    if (mesh_program_ != 0) {
        gl::DeleteProgram(mesh_program_);
        mesh_program_ = 0;
    }
}

void Renderer::build_grid() {
    constexpr int kHalfExtent = 10;  // meters
    const glm::vec3 minor(0.045f);
    const glm::vec3 major(0.075f);
    const glm::vec3 x_axis(0.60f, 0.08f, 0.10f);
    const glm::vec3 y_axis(0.20f, 0.45f, 0.05f);

    std::vector<glm::vec3> data;  // position, color, position, color, ...
    const auto line = [&](glm::vec3 from, glm::vec3 to, glm::vec3 color) {
        data.insert(data.end(), {from, color, to, color});
    };
    const auto e = static_cast<float>(kHalfExtent);
    for (int i = -kHalfExtent; i <= kHalfExtent; ++i) {
        const auto f = static_cast<float>(i);
        const glm::vec3 color = (i % 5 == 0) ? major : minor;
        line({-e, f, 0.0f}, {e, f, 0.0f}, i == 0 ? x_axis : color);  // parallel to X
        line({f, -e, 0.0f}, {f, e, 0.0f}, i == 0 ? y_axis : color);  // parallel to Y
    }
    grid_vertex_count_ = static_cast<gl::GLsizei>(data.size() / 2);

    gl::GenVertexArrays(1, &grid_vao_);
    gl::BindVertexArray(grid_vao_);
    gl::GenBuffers(1, &grid_buffer_);
    gl::BindBuffer(gl::ARRAY_BUFFER, grid_buffer_);
    gl::BufferData(gl::ARRAY_BUFFER, byte_size(data), data.data(), gl::STATIC_DRAW);
    constexpr auto stride = static_cast<gl::GLsizei>(2 * sizeof(glm::vec3));
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 3, gl::FLOAT, 0, stride, nullptr);
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(1, 3, gl::FLOAT, 0, stride, reinterpret_cast<const void*>(sizeof(glm::vec3)));
    gl::BindVertexArray(0);
}

Renderer::GpuMesh Renderer::upload(const Mesh& mesh) {
    constexpr auto stride = static_cast<gl::GLsizei>(sizeof(glm::vec3));
    GpuMesh gpu;
    gl::GenVertexArrays(1, &gpu.vao);
    gl::BindVertexArray(gpu.vao);

    gl::GenBuffers(1, &gpu.position_buffer);
    gl::BindBuffer(gl::ARRAY_BUFFER, gpu.position_buffer);
    gl::BufferData(gl::ARRAY_BUFFER, byte_size(mesh.positions), mesh.positions.data(), gl::STATIC_DRAW);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 3, gl::FLOAT, 0, stride, nullptr);

    gl::GenBuffers(1, &gpu.normal_buffer);
    gl::BindBuffer(gl::ARRAY_BUFFER, gpu.normal_buffer);
    gl::BufferData(gl::ARRAY_BUFFER, byte_size(mesh.normals), mesh.normals.data(), gl::STATIC_DRAW);
    gl::EnableVertexAttribArray(1);
    gl::VertexAttribPointer(1, 3, gl::FLOAT, 0, stride, nullptr);

    if (!mesh.uvs.empty()) {
        gl::GenBuffers(1, &gpu.uv_buffer);
        gl::BindBuffer(gl::ARRAY_BUFFER, gpu.uv_buffer);
        gl::BufferData(gl::ARRAY_BUFFER, byte_size(mesh.uvs), mesh.uvs.data(), gl::STATIC_DRAW);
        gl::EnableVertexAttribArray(2);
        gl::VertexAttribPointer(2, 2, gl::FLOAT, 0, static_cast<gl::GLsizei>(sizeof(glm::vec2)), nullptr);
    }

    gl::GenBuffers(1, &gpu.index_buffer);
    gl::BindBuffer(gl::ELEMENT_ARRAY_BUFFER, gpu.index_buffer);
    gl::BufferData(gl::ELEMENT_ARRAY_BUFFER, byte_size(mesh.indices), mesh.indices.data(), gl::STATIC_DRAW);
    gpu.index_count = static_cast<gl::GLsizei>(mesh.indices.size());

    gl::BindVertexArray(0);
    return gpu;
}

void Renderer::destroy(GpuMesh& gpu) {
    const gl::GLuint buffers[] = {gpu.position_buffer, gpu.normal_buffer, gpu.index_buffer, gpu.uv_buffer};
    gl::DeleteBuffers(4, buffers);
    gl::DeleteVertexArrays(1, &gpu.vao);
    gpu = {};
}

const Renderer::GpuMesh& Renderer::gpu_mesh_for(const std::shared_ptr<const Mesh>& mesh) {
    auto it = cache_.find(mesh.get());
    if (it == cache_.end()) {
        it = cache_.emplace(mesh.get(), CacheEntry{mesh, upload(*mesh), false}).first;
    }
    it->second.used = true;
    return it->second.gpu;
}

void Renderer::build_shadow_target() {
    gl::GenTextures(1, &shadow_texture_);
    gl::BindTexture(gl::TEXTURE_2D, shadow_texture_);
    gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::DEPTH_COMPONENT24), kShadowSize, kShadowSize, 0,
                   gl::DEPTH_COMPONENT, gl::FLOAT, nullptr);
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    // Hardware depth comparison: sampler2DShadow returns a filtered 0..1 visibility.
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_COMPARE_MODE, static_cast<gl::GLint>(gl::COMPARE_REF_TO_TEXTURE));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_COMPARE_FUNC, static_cast<gl::GLint>(gl::LEQUAL));

    gl::GLint previous = 0;
    gl::GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &previous);
    gl::GenFramebuffers(1, &shadow_framebuffer_);
    gl::BindFramebuffer(gl::FRAMEBUFFER, shadow_framebuffer_);
    gl::FramebufferTexture2D(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::TEXTURE_2D, shadow_texture_, 0);
    gl::DrawBuffer(gl::NONE);
    gl::ReadBuffer(gl::NONE);
    const bool complete = gl::CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    gl::BindFramebuffer(gl::FRAMEBUFFER, static_cast<gl::GLuint>(previous));
    gl::BindTexture(gl::TEXTURE_2D, 0);
    if (!complete) {
        // Shadows are a nicety: render without them rather than fail.
        gl::DeleteFramebuffers(1, &shadow_framebuffer_);
        gl::DeleteTextures(1, &shadow_texture_);
        shadow_framebuffer_ = 0;
        shadow_texture_ = 0;
    }
}

void Renderer::build_catcher() {
    const glm::vec3 corners[] = {{-1, -1, 0}, {1, -1, 0}, {1, 1, 0}, {-1, -1, 0}, {1, 1, 0}, {-1, 1, 0}};
    gl::GenVertexArrays(1, &catcher_vao_);
    gl::BindVertexArray(catcher_vao_);
    gl::GenBuffers(1, &catcher_buffer_);
    gl::BindBuffer(gl::ARRAY_BUFFER, catcher_buffer_);
    gl::BufferData(gl::ARRAY_BUFFER, sizeof corners, corners, gl::STATIC_DRAW);
    gl::EnableVertexAttribArray(0);
    gl::VertexAttribPointer(0, 3, gl::FLOAT, 0, static_cast<gl::GLsizei>(sizeof(glm::vec3)), nullptr);
    gl::BindVertexArray(0);
}

gl::GLuint Renderer::texture_for(const Material& m) {
    char key[160];
    std::snprintf(key, sizeof key, "%d|%.5f,%.5f,%.5f|%.5f,%.5f,%.5f", static_cast<int>(m.pattern), m.base_color.r,
                  m.base_color.g, m.base_color.b, m.pattern_color.r, m.pattern_color.g, m.pattern_color.b);
    auto it = textures_.find(key);
    if (it == textures_.end()) {
        const ops::PatternImage image = ops::bake_pattern(m, 512, true);  // the relief in alpha, for bump
        TextureEntry entry;
        gl::GenTextures(1, &entry.texture);
        gl::BindTexture(gl::TEXTURE_2D, entry.texture);
        gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::SRGB8_ALPHA8), image.size, image.size, 0, gl::RGBA,
                       gl::UNSIGNED_BYTE, image.rgba.data());
        gl::GenerateMipmap(gl::TEXTURE_2D);
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR_MIPMAP_LINEAR));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::REPEAT));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::REPEAT));
        it = textures_.emplace(key, entry).first;
    }
    it->second.used = true;
    return it->second.texture;
}

gl::GLuint Renderer::texture_for(const std::shared_ptr<const Image>& image) {
    auto it = images_.find(image.get());
    if (it == images_.end()) {
        ImageEntry entry{image, 0, false};
        gl::GenTextures(1, &entry.texture);
        gl::BindTexture(gl::TEXTURE_2D, entry.texture);
        gl::PixelStorei(gl::UNPACK_ALIGNMENT, 1);
        gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::SRGB8_ALPHA8), image->width, image->height, 0, gl::RGBA,
                       gl::UNSIGNED_BYTE, image->rgba.data());
        gl::GenerateMipmap(gl::TEXTURE_2D);
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR_MIPMAP_LINEAR));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
        it = images_.emplace(image.get(), std::move(entry)).first;
    }
    it->second.used = true;
    return it->second.texture;
}

gl::GLuint Renderer::map_texture_for(const std::shared_ptr<const Image>& image) {
    auto it = maps_.find(image.get());
    if (it == maps_.end()) {
        ImageEntry entry{image, 0, false};
        gl::GenTextures(1, &entry.texture);
        gl::BindTexture(gl::TEXTURE_2D, entry.texture);
        gl::PixelStorei(gl::UNPACK_ALIGNMENT, 1);
        gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::RGBA8), image->width, image->height, 0, gl::RGBA,
                       gl::UNSIGNED_BYTE, image->rgba.data());
        gl::GenerateMipmap(gl::TEXTURE_2D);
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR_MIPMAP_LINEAR));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
        it = maps_.emplace(image.get(), std::move(entry)).first;
    }
    it->second.used = true;
    return it->second.texture;
}

Renderer::SunShadow Renderer::fit_light(const Scene& scene) const {
    SunShadow light;
    const Bounds bounds = scene.world_bounds();
    const Environment& environment = scene.environment();
    if (bounds.empty || shadow_framebuffer_ == 0 || !environment.shadows || environment.sun_strength <= 0.0f) return light;
    const glm::vec3 sun = glm::normalize(environment.sun_direction);
    if (sun.z < 0.02f) return light;  // the sun is down: nothing to cast shadows
    light.center = bounds.center();
    light.radius = std::max(0.5f * glm::length(bounds.size()), 0.05f) * 1.02f;
    const float distance = light.radius * 3.0f;
    const glm::mat4 view = glm::lookAt(light.center + sun * distance, light.center, glm::vec3(0, 0, 1));
    // Deep enough to reach the ground beyond the objects, where their shadows fall.
    const glm::mat4 projection =
        glm::ortho(-light.radius, light.radius, -light.radius, light.radius, distance - light.radius * 1.5f, distance + light.radius * 4.0f);
    light.view_proj = projection * view;
    light.enabled = true;
    return light;
}

void Renderer::draw_shadow_map(const Scene& scene, const SunShadow& light) {
    gl::BindFramebuffer(gl::FRAMEBUFFER, shadow_framebuffer_);
    gl::Viewport(0, 0, kShadowSize, kShadowSize);
    gl::Clear(gl::DEPTH_BUFFER_BIT);
    gl::Enable(gl::DEPTH_TEST);
    gl::Enable(gl::POLYGON_OFFSET_FILL);
    gl::PolygonOffset(2.0f, 4.0f);  // keeps surfaces from shadowing themselves ("acne")
    gl::UseProgram(shadow_program_);
    gl::UniformMatrix4fv(shadow_light_view_proj_, 1, 0, glm::value_ptr(light.view_proj));
    gl::Uniform1i(shadow_image_, 0);
    gl::ActiveTexture(gl::TEXTURE0);
    for (const Object& object : scene.objects()) {
        const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
        if (!object.visible || !mesh || mesh->indices.empty() || object.material.transmission > 0.5f) continue;
        if (object.material.volume_only()) {  // as a see-through surface: a shadow where it hides half or more
            float density = 0.0f;
            if (volume_opacity(scene, object, density) < 0.5f) continue;
        }
        const GpuMesh& gpu = gpu_mesh_for(mesh);
        const glm::mat4 model = scene.world_matrix(object);
        gl::UniformMatrix4fv(shadow_model_, 1, 0, glm::value_ptr(model));
        gl::Uniform3fv(shadow_object_scale_, 1, glm::value_ptr(object.transform.scale));
        const Material& m = object.material;
        const bool cut = m.alpha_mode != AlphaMode::Opaque && !m.volume_only();
        gl::Uniform1i(shadow_cut_, cut ? 1 : 0);
        if (cut) {
            gl::Uniform1f(shadow_alpha_cutoff_, m.alpha_mode == AlphaMode::Mask ? m.alpha_cutoff : 0.5f);
            gl::Uniform1f(shadow_opacity_, m.opacity);
            int mode = 0;
            if (m.image && m.image->width > 0) {
                mode = m.image_mapping == ImageMapping::Tile ? 1 : m.image_mapping == ImageMapping::Fit ? 2 : 3;
                if (mode == 3 && mesh->uvs.size() != mesh->positions.size()) mode = 2;
                const auto wrap = static_cast<gl::GLint>(mode == 2 ? gl::CLAMP_TO_EDGE : gl::REPEAT);
                gl::BindTexture(gl::TEXTURE_2D, texture_for(m.image));
                gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, wrap);
                gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, wrap);
                gl::Uniform1f(shadow_image_scale_, std::max(m.image_scale, 0.001f));
                gl::Uniform1f(shadow_image_aspect_, static_cast<float>(m.image->height) / static_cast<float>(std::max(m.image->width, 1)));
                const Bounds local = mesh->bounds();
                const glm::vec3 a = local.min * object.transform.scale, b = local.max * object.transform.scale;
                const glm::vec3 low = glm::min(a, b), size = glm::max(a, b) - low;
                gl::Uniform3fv(shadow_bounds_min_, 1, glm::value_ptr(low));
                gl::Uniform3fv(shadow_bounds_size_, 1, glm::value_ptr(size));
            }
            gl::Uniform1i(shadow_image_mode_, mode);
            gl::Uniform1i(shadow_has_image_, mode != 0 ? 1 : 0);
        }
        gl::BindVertexArray(gpu.vao);
        gl::DrawElements(gl::TRIANGLES, gpu.index_count, gl::UNSIGNED_INT, nullptr);
    }
    gl::Disable(gl::POLYGON_OFFSET_FILL);
}

void Renderer::draw_ground_shadow(const glm::mat4& view_proj, const SunShadow& light) {
    gl::UseProgram(catcher_program_);
    gl::UniformMatrix4fv(catcher_view_proj_, 1, 0, glm::value_ptr(view_proj));
    gl::UniformMatrix4fv(catcher_light_view_proj_, 1, 0, glm::value_ptr(light.view_proj));
    gl::Uniform1i(catcher_shadow_map_, 1);
    gl::Uniform1f(catcher_shadow_texel_, 1.0f / static_cast<float>(kShadowSize));
    const glm::vec2 center(light.center);
    const gl::GLint half = gl::GetUniformLocation(catcher_program_, "u_half_size");
    const gl::GLint ground = gl::GetUniformLocation(catcher_program_, "u_ground_z");
    gl::Uniform1f(half, light.radius * 2.5f);
    gl::Uniform1f(ground, -0.0005f * light.radius);  // just under z = 0, so floors drawn at 0 win
    gl::Uniform1f(catcher_fade_start_, light.radius * 1.0f);
    gl::Uniform1f(catcher_fade_end_, light.radius * 2.5f);
    gl::Uniform2f(catcher_center_, center.x, center.y);
    gl::Enable(gl::BLEND);
    gl::BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
    gl::DepthMask(0);
    gl::BindVertexArray(catcher_vao_);
    gl::DrawArrays(gl::TRIANGLES, 0, 6);
    gl::DepthMask(1);
    gl::Disable(gl::BLEND);
}

void Renderer::set_lights(const Scene& scene) {
    constexpr int kMaxLights = 8;  // as in the shader
    glm::vec3 positions[kMaxLights], radiance[kMaxLights], directions[kMaxLights];
    glm::vec2 cones[kMaxLights];
    int count = 0;
    for (const Object& o : scene.objects()) {
        if (o.type != ObjectType::Light || !o.visible || count == kMaxLights) continue;
        const Light& l = o.light;
        const glm::mat4 m = scene.world_matrix(o);
        positions[count] = glm::vec3(m[3]);
        // Watts to this shader's units: Blender's sun strength 3 gives 0.6, and a light of P watts
        // gives P / (4 pi r^2) W/m^2 at r meters, scaled the same way.
        radiance[count] = l.color * (l.power * 0.2f / (4.0f * glm::pi<float>()));
        const glm::vec3 axis = glm::vec3(m * glm::vec4(0, 0, -1, 0));
        directions[count] = glm::length(axis) > 0.0f ? glm::normalize(axis) : glm::vec3(0, 0, -1);
        if (l.type == LightType::Spot) {
            const float outer = glm::radians(std::clamp(l.spot_size, 1.0f, 180.0f) * 0.5f);
            const float inner = outer * (1.0f - std::clamp(l.spot_blend, 0.0f, 1.0f));
            cones[count] = glm::vec2(std::cos(outer), std::max(std::cos(inner), std::cos(outer) + 1e-4f));
        } else if (l.type == LightType::Area) {
            cones[count] = glm::vec2(-3.0f, -3.0f);  // the shader's mark for an area light
        } else {
            cones[count] = glm::vec2(-2.0f, -1.0f);  // every direction is inside
        }
        ++count;
    }
    gl::Uniform1i(mesh_light_count_, count);
    if (count > 0) {
        gl::Uniform3fv(mesh_light_position_, count, glm::value_ptr(positions[0]));
        gl::Uniform3fv(mesh_light_radiance_, count, glm::value_ptr(radiance[0]));
        gl::Uniform3fv(mesh_light_direction_, count, glm::value_ptr(directions[0]));
        gl::Uniform2fv(mesh_light_cone_, count, glm::value_ptr(cones[0]));
    }
}

void Renderer::update_sky(const Environment& environment) {
    char key[200] = "";
    if (environment.sky == SkyMode::Image && environment.sky_image) {
        std::snprintf(key, sizeof key, "image %p", static_cast<const void*>(environment.sky_image.get()));
    } else if (environment.sky == SkyMode::Sky) {
        const glm::vec3 d = environment.sun_direction, c = environment.sun_color;
        std::snprintf(key, sizeof key, "sky %.4f %.4f %.4f %.4f %.4f %.4f", d.x, d.y, d.z, c.r, c.g, c.b);
    }
    if (key == sky_key_) return;
    sky_key_ = key;
    if (sky_key_.empty()) return;
    std::shared_ptr<const SkyImage> panorama = sky_panorama(environment, 1024);
    if (!panorama || panorama->width <= 0 || panorama->height <= 0) {
        sky_key_.clear();
        return;
    }

    // The panorama itself, at most 2048 wide, with mipmaps for blurred reflections.
    int w = panorama->width, h = panorama->height;
    while (w > 2048) {
        w /= 2;
        h = std::max(h / 2, 1);
    }
    const std::vector<glm::vec3> pixels = w == panorama->width ? std::vector<glm::vec3>() : resample(*panorama, w, h);
    const void* data = pixels.empty() ? static_cast<const void*>(panorama->rgb.data()) : static_cast<const void*>(pixels.data());
    if (sky_texture_ == 0) gl::GenTextures(1, &sky_texture_);
    gl::BindTexture(gl::TEXTURE_2D, sky_texture_);
    gl::PixelStorei(gl::UNPACK_ALIGNMENT, 4);
    gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::RGB16F), w, h, 0, gl::RGB, gl::FLOAT, data);
    gl::GenerateMipmap(gl::TEXTURE_2D);
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR_MIPMAP_LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::REPEAT));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    sky_lod_ = std::floor(std::log2(static_cast<float>(std::max(w, h))));

    // The light on a matte surface facing each way: the cosine-weighted average of the panorama
    // over the half of it the surface faces, as the path tracer's diffuse bounce sees it.
    constexpr int kInW = 64, kInH = 32, kOutW = 32, kOutH = 16;
    const std::vector<glm::vec3> small = resample(*panorama, kInW, kInH);
    std::vector<glm::vec3> directions(small.size());
    std::vector<float> solid_angle(small.size());
    const float pi = glm::pi<float>();
    for (int y = 0; y < kInH; ++y) {
        for (int x = 0; x < kInW; ++x) {
            const glm::vec2 uv((static_cast<float>(x) + 0.5f) / kInW, (static_cast<float>(y) + 0.5f) / kInH);
            const std::size_t i = static_cast<std::size_t>(y) * kInW + static_cast<std::size_t>(x);
            directions[i] = panorama_direction(uv, 0.0f);
            solid_angle[i] = (2.0f * pi / kInW) * (pi / kInH) * std::sin(uv.y * pi);
        }
    }
    sky_bands_.fill(glm::vec3(0.0f));
    for (std::size_t i = 0; i < small.size(); ++i) {
        const int band = std::clamp(static_cast<int>((directions[i].z * 0.5f + 0.5f) * kSkyBands), 0, kSkyBands - 1);
        sky_bands_[static_cast<std::size_t>(band)] += small[i] * solid_angle[i];
    }
    std::vector<glm::vec3> light(static_cast<std::size_t>(kOutW) * kOutH);
    for (int y = 0; y < kOutH; ++y) {
        for (int x = 0; x < kOutW; ++x) {
            const glm::vec3 n = panorama_direction({(static_cast<float>(x) + 0.5f) / kOutW, (static_cast<float>(y) + 0.5f) / kOutH}, 0.0f);
            glm::vec3 sum(0.0f);
            for (std::size_t i = 0; i < small.size(); ++i) {
                const float c = glm::dot(n, directions[i]);
                if (c > 0.0f) sum += small[i] * (c * solid_angle[i]);
            }
            light[static_cast<std::size_t>(y) * kOutW + static_cast<std::size_t>(x)] = sum / pi;
        }
    }
    if (sky_light_texture_ == 0) gl::GenTextures(1, &sky_light_texture_);
    gl::BindTexture(gl::TEXTURE_2D, sky_light_texture_);
    gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::RGB16F), kOutW, kOutH, 0, gl::RGB, gl::FLOAT, light.data());
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::REPEAT));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    gl::BindTexture(gl::TEXTURE_2D, 0);
}

void Renderer::draw_sky(const Environment& environment, const RenderView& view) {
    const bool panorama = !sky_key_.empty();
    gl::UseProgram(sky_program_);
    const glm::mat4 inverse = glm::inverse(view.projection * view.view);
    gl::UniformMatrix4fv(sky_inverse_view_proj_, 1, 0, glm::value_ptr(inverse));
    gl::Uniform1i(sky_mode_, panorama ? 1 : 0);
    gl::Uniform1i(sky_texture_unit_, 2);
    gl::Uniform1f(sky_rotation_, environment.sky == SkyMode::Image ? glm::radians(environment.sky_rotation) : 0.0f);
    gl::Uniform1f(sky_ambient_, environment.ambient);
    gl::Uniform1f(sky_exposure_, std::exp2(environment.exposure));
    gl::Uniform1i(sky_agx_, environment.view_transform == ViewTransform::AgX ? 1 : 0);
    gl::Disable(gl::DEPTH_TEST);
    gl::DepthMask(0);
    gl::BindVertexArray(catcher_vao_);  // any vertex array: the triangle comes from gl_VertexID
    gl::DrawArrays(gl::TRIANGLES, 0, 3);
    gl::BindVertexArray(0);
    gl::DepthMask(1);
    gl::Enable(gl::DEPTH_TEST);
}

void Renderer::draw_helpers(const Scene& scene, const glm::mat4& view_proj, float radius) {
    std::vector<glm::vec3> data;  // position, color, position, color, ...
    const auto line = [&](glm::vec3 from, glm::vec3 to, glm::vec3 color) { data.insert(data.end(), {from, color, to, color}); };
    const float size = std::clamp(radius * 0.04f, 0.08f, 2.0f);
    for (const Object& o : scene.objects()) {
        if (!o.visible || o.type == ObjectType::Mesh) continue;
        const glm::mat4 m = scene.world_matrix(o);
        const glm::vec3 origin(m[3]);
        const glm::vec3 x = glm::normalize(glm::vec3(m[0])), y = glm::normalize(glm::vec3(m[1])),
                        z = glm::normalize(glm::vec3(m[2]));
        if (o.type == ObjectType::Bone) {
            // Blender's octahedral bone: wide near the head, pointed at the tail.
            const glm::vec3 color(0.55f, 0.75f, 0.95f);
            const glm::vec3 tail(m * glm::vec4(o.bone.tail, 1.0f));
            const glm::vec3 along = tail - origin;
            const float length = glm::length(along);
            if (length < 1e-6f) continue;
            const glm::vec3 u = along / length;
            glm::vec3 a = glm::cross(u, glm::vec3(0.0f, 0.0f, 1.0f));
            if (glm::length(a) < 0.1f) a = glm::cross(u, glm::vec3(1.0f, 0.0f, 0.0f));
            a = glm::normalize(a) * (0.1f * length);
            const glm::vec3 b = glm::normalize(glm::cross(u, a)) * (0.1f * length);
            const glm::vec3 waist = origin + along * 0.1f;
            const glm::vec3 ring[4] = {waist + a, waist + b, waist - a, waist - b};
            for (int i = 0; i < 4; ++i) {
                line(origin, ring[i], color);
                line(ring[i], tail, color);
                line(ring[i], ring[(i + 1) % 4], color);
            }
            continue;
        }
        if (o.type == ObjectType::Light) {
            const glm::vec3 color = glm::mix(glm::vec3(1.0f, 0.75f, 0.2f), o.light.color, 0.3f);
            for (const glm::vec3& axis : {glm::vec3(1, 0, 0), glm::vec3(0, 1, 0), glm::vec3(0, 0, 1),
                                          glm::normalize(glm::vec3(1, 1, 1)), glm::normalize(glm::vec3(1, -1, 1)),
                                          glm::normalize(glm::vec3(-1, 1, 1)), glm::normalize(glm::vec3(-1, -1, 1))}) {
                line(origin - axis * size * 0.5f, origin + axis * size * 0.5f, color);
            }
            if (o.light.type == LightType::Area) {
                const glm::vec3 hx = glm::vec3(m[0]) * (o.light.size_x * 0.5f), hy = glm::vec3(m[1]) * (o.light.size_y * 0.5f);
                const glm::vec3 corners[4] = {origin - hx - hy, origin + hx - hy, origin + hx + hy, origin - hx + hy};
                for (int i = 0; i < 4; ++i) line(corners[i], corners[(i + 1) % 4], color);
                line(origin, origin - z * size * 2.0f, color);
            }
            if (o.light.type == LightType::Spot) {
                const float length = size * 4.0f;
                const float spread = std::tan(glm::radians(std::min(o.light.spot_size, 170.0f) * 0.5f)) * length;
                line(origin, origin - z * length, color);
                for (int i = 0; i < 8; ++i) {
                    const float a = static_cast<float>(i) * glm::pi<float>() / 4.0f;
                    const float b = static_cast<float>(i + 1) * glm::pi<float>() / 4.0f;
                    const glm::vec3 p = origin - z * length + (x * std::cos(a) + y * std::sin(a)) * spread;
                    const glm::vec3 q = origin - z * length + (x * std::cos(b) + y * std::sin(b)) * spread;
                    if (i % 2 == 0) line(origin, p, color);
                    line(p, q, color);
                }
            }
        } else {
            const Object* active = scene.active_camera();
            const glm::vec3 color = active != nullptr && active->id == o.id ? glm::vec3(0.9f) : glm::vec3(0.35f);
            const float depth = size * 5.0f;
            const float half_h = std::tan(vertical_fov(o.camera, 16.0f / 9.0f) * 0.5f) * depth;
            const float half_w = half_h * 16.0f / 9.0f;
            const glm::vec3 center = origin - z * depth;
            const glm::vec3 corners[] = {center + x * half_w + y * half_h, center - x * half_w + y * half_h,
                                         center - x * half_w - y * half_h, center + x * half_w - y * half_h};
            for (int i = 0; i < 4; ++i) {
                line(origin, corners[i], color);
                line(corners[i], corners[(i + 1) % 4], color);
            }
            // A triangle on the top edge shows which way is up.
            const glm::vec3 top = center + y * (half_h * 1.5f);
            line(corners[0] - x * half_w * 0.5f, top, color);
            line(top, corners[1] + x * half_w * 0.5f, color);
        }
    }
    if (data.empty()) return;
    gl::UseProgram(line_program_);
    gl::UniformMatrix4fv(line_view_proj_, 1, 0, glm::value_ptr(view_proj));
    gl::Uniform1f(line_depth_push_, 0.0f);
    gl::BindVertexArray(helper_vao_);
    gl::BindBuffer(gl::ARRAY_BUFFER, helper_buffer_);
    gl::BufferData(gl::ARRAY_BUFFER, byte_size(data), data.data(), gl::DYNAMIC_DRAW);
    gl::DrawArrays(gl::LINES, 0, static_cast<gl::GLsizei>(data.size() / 2));
    gl::BindVertexArray(0);
}

void Renderer::draw(const Scene& scene, const RenderView& view, int width, int height, const RenderOptions& options) {
    gl::GLint target = 0;
    gl::GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &target);
    for (auto& [key, entry] : cache_) entry.used = false;
    for (auto& [key, entry] : textures_) entry.used = false;
    for (auto& [key, entry] : images_) entry.used = false;
    for (auto& [key, entry] : maps_) entry.used = false;

    const SunShadow light = fit_light(scene);
    if (light.enabled) draw_shadow_map(scene, light);

    gl::BindFramebuffer(gl::FRAMEBUFFER, static_cast<gl::GLuint>(target));
    gl::Viewport(0, 0, width, height);
    const Environment& environment = scene.environment();
    const auto encode = [](float c) {  // linear to sRGB, as colors are given
        c = std::clamp(c, 0.0f, 1.0f);
        return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
    };
    gl::ClearColor(encode(environment.background.r), encode(environment.background.g), encode(environment.background.b), 1.0f);
    gl::Clear(gl::COLOR_BUFFER_BIT | gl::DEPTH_BUFFER_BIT);
    gl::Enable(gl::DEPTH_TEST);
    gl::DepthFunc(gl::LEQUAL);
    gl::Enable(gl::MULTISAMPLE);
    update_sky(environment);
    const bool panorama = !sky_key_.empty();
    gl::ActiveTexture(gl::TEXTURE2);
    gl::BindTexture(gl::TEXTURE_2D, panorama ? sky_texture_ : 0);
    gl::ActiveTexture(gl::TEXTURE3);
    gl::BindTexture(gl::TEXTURE_2D, panorama ? sky_light_texture_ : 0);
    gl::ActiveTexture(gl::TEXTURE0);
    if (environment.show_sky) draw_sky(environment, view);

    const glm::mat4 view_proj = view.projection * view.view;
    const glm::vec3 eye = view.eye;

    gl::UseProgram(mesh_program_);
    gl::UniformMatrix4fv(mesh_view_proj_, 1, 0, glm::value_ptr(view_proj));
    gl::Uniform3fv(mesh_eye_, 1, glm::value_ptr(eye));
    gl::Uniform1i(mesh_pattern_, 0);
    gl::Uniform1i(mesh_image_, 0);
    for (int i = 0; i < 5; ++i) gl::Uniform1i(mesh_map_[i], 4 + i);  // texture units 4-8
    gl::Uniform1i(mesh_shadow_map_, 1);
    gl::Uniform1i(mesh_use_shadow_, light.enabled ? 1 : 0);
    gl::UniformMatrix4fv(mesh_light_view_proj_, 1, 0, glm::value_ptr(light.view_proj));
    gl::Uniform1f(mesh_shadow_texel_, 1.0f / static_cast<float>(kShadowSize));
    gl::Uniform1f(mesh_normal_offset_, 2.0f * light.radius / static_cast<float>(kShadowSize));
    const glm::vec3 sun_direction = glm::length(environment.sun_direction) > 0.0f ? glm::normalize(environment.sun_direction)
                                                                                  : glm::vec3(0, 0, 1);
    const glm::vec3 sun_radiance = environment.sun_color * (environment.sun_strength * 0.2f);
    gl::Uniform3fv(mesh_sun_direction_, 1, glm::value_ptr(sun_direction));
    gl::Uniform3fv(mesh_sun_radiance_, 1, glm::value_ptr(sun_radiance));
    gl::Uniform1f(mesh_ambient_, environment.ambient);
    gl::Uniform1f(mesh_exposure_, std::exp2(environment.exposure));
    gl::Uniform1i(mesh_agx_, environment.view_transform == ViewTransform::AgX ? 1 : 0);
    gl::Uniform1f(mesh_fog_, environment.fog);
    gl::Uniform1f(mesh_fog_height_, environment.fog_height);
    {
        // Thick fog takes on the light it scatters toward the eye, as in renders: the surroundings'
        // light and a quarter of the sun's (scattered evenly in all directions), each dimmed by the
        // fog it crosses to reach the middle of the scene's box (low light from the side crosses
        // the most), times the fog's color.
        static const std::array<glm::vec3, kSkyBands> studio_bands = [] {
            std::array<glm::vec3, kSkyBands> bands{};
            const float pi = glm::pi<float>();
            for (int b = 0; b < kSkyBands; ++b) {
                const float z = -1.0f + 2.0f * (static_cast<float>(b) + 0.5f) / kSkyBands;
                const glm::vec3 radiance = studio_sky(glm::vec3(std::sqrt(std::max(0.0f, 1.0f - z * z)), 0.0f, z));
                bands[static_cast<std::size_t>(b)] = radiance * (4.0f * pi / kSkyBands);  // equal z = equal solid angle
            }
            return bands;
        }();
        const std::array<glm::vec3, kSkyBands>& bands = panorama ? sky_bands_ : studio_bands;
        Bounds box = scene.world_bounds();
        for (const Object& o : scene.objects()) {
            if (o.type == ObjectType::Light && o.visible) box.expand(glm::vec3(scene.world_matrix(o)[3]));
        }
        const glm::vec3 half = box.empty ? glm::vec3(1.0f) : glm::max(box.size() * 0.5f, glm::vec3(0.01f));
        const float across = std::min(half.x, half.y);
        const auto through = [&](float z) {  // fog crossed from the middle of the box along elevation sine z
            const float up = std::abs(z) > 1e-3f ? half.z / std::abs(z) : 1e9f;
            return std::exp(-environment.fog * std::min(up, across / std::max(std::sqrt(std::max(0.0f, 1.0f - z * z)), 1e-3f)));
        };
        glm::vec3 surroundings(0.0f);
        for (int b = 0; b < kSkyBands; ++b) {
            const float z = -1.0f + 2.0f * (static_cast<float>(b) + 0.5f) / kSkyBands;
            surroundings += bands[static_cast<std::size_t>(b)] * through(z);
        }
        surroundings *= environment.ambient / (4.0f * glm::pi<float>());
        const glm::vec3 sun = sun_direction.z > 0.0f ? 0.25f * sun_radiance * through(sun_direction.z) : glm::vec3(0.0f);
        const glm::vec3 lit = glm::clamp(environment.fog_color, 0.0f, 1.0f) * (surroundings + sun);
        gl::Uniform3fv(mesh_fog_light_, 1, glm::value_ptr(lit));
    }
    gl::Uniform1i(mesh_sky_mode_, panorama ? 1 : 0);
    gl::Uniform1i(mesh_sky_, 2);
    gl::Uniform1i(mesh_sky_light_, 3);
    gl::Uniform1f(mesh_sky_lod_, sky_lod_);
    gl::Uniform1f(mesh_sky_rotation_, environment.sky == SkyMode::Image ? glm::radians(environment.sky_rotation) : 0.0f);
    set_lights(scene);
    gl::ActiveTexture(gl::TEXTURE1);
    gl::BindTexture(gl::TEXTURE_2D, shadow_texture_);
    gl::ActiveTexture(gl::TEXTURE0);
    std::vector<const Object*> glass;  // drawn last, see-through
    const auto draw_object = [&](const Object& object) {
        const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
        const GpuMesh& gpu = gpu_mesh_for(mesh);
        const glm::mat4 model = scene.world_matrix(object);
        gl::UniformMatrix4fv(mesh_model_, 1, 0, glm::value_ptr(model));
        gl::Uniform3fv(mesh_color_, 1, glm::value_ptr(object.material.base_color));
        gl::Uniform1f(mesh_roughness_, object.material.roughness);
        gl::Uniform1f(mesh_metallic_, object.material.metallic);
        const glm::vec3 emission = object.material.emits() ? object.material.emission * object.material.emission_strength : glm::vec3(0.0f);
        gl::Uniform3fv(mesh_emission_, 1, glm::value_ptr(emission));
        gl::Uniform1f(mesh_transmission_, std::clamp(object.material.transmission, 0.0f, 1.0f));
        gl::Uniform3fv(mesh_object_scale_, 1, glm::value_ptr(object.transform.scale));
        const Material& material = object.material;
        int image_mode = 0;
        const Image* first_picture = material.first_picture();
        int has_map[5] = {0, 0, 0, 0, 0};
        if (first_picture != nullptr) {
            image_mode = material.image_mapping == ImageMapping::Tile ? 1 : material.image_mapping == ImageMapping::Fit ? 2 : 3;
            if (image_mode == 3 && mesh->uvs.size() != mesh->positions.size()) image_mode = 2;  // no uvs of its own: fit instead
            const auto wrap = static_cast<gl::GLint>(image_mode == 2 ? gl::CLAMP_TO_EDGE : gl::REPEAT);
            const std::shared_ptr<const Image>* maps[5] = {&material.normal_map, &material.roughness_map, &material.metallic_map,
                                                            &material.occlusion_map, &material.emission_map};
            for (int i = 0; i < 5; ++i) {
                if (!*maps[i] || (*maps[i])->width <= 0) continue;
                has_map[i] = 1;
                gl::ActiveTexture(gl::TEXTURE4 + static_cast<gl::GLenum>(i));
                // The emission map is a color; the others are numbers.
                gl::BindTexture(gl::TEXTURE_2D, i == 4 ? texture_for(*maps[i]) : map_texture_for(*maps[i]));
                gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, wrap);
                gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, wrap);
            }
            gl::ActiveTexture(gl::TEXTURE0);
            if (material.image) {
                gl::BindTexture(gl::TEXTURE_2D, texture_for(material.image));
                gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, wrap);
                gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, wrap);
            }
            gl::Uniform3fv(mesh_image_tint_, 1, glm::value_ptr(material.image_tint));
            gl::Uniform1f(mesh_normal_strength_, material.normal_strength);
            gl::Uniform1f(mesh_occlusion_strength_, material.occlusion_strength);
            gl::Uniform1f(mesh_image_scale_, std::max(material.image_scale, 0.001f));
            gl::Uniform1f(mesh_image_aspect_, static_cast<float>(first_picture->height) / static_cast<float>(std::max(first_picture->width, 1)));
            const Bounds local = mesh->bounds();
            const glm::vec3 a = local.min * object.transform.scale, b = local.max * object.transform.scale;
            const glm::vec3 low = glm::min(a, b), size = glm::max(a, b) - low;
            gl::Uniform3fv(mesh_bounds_min_, 1, glm::value_ptr(low));
            gl::Uniform3fv(mesh_bounds_size_, 1, glm::value_ptr(size));
        }
        gl::Uniform1i(mesh_image_mode_, image_mode);
        gl::Uniform1i(mesh_has_image_, material.image ? 1 : 0);
        // A volume shows as a soft see-through shape: both its sides are drawn, so each hides the
        // share that makes its whole opacity when the two are stacked.
        float volume_density = 0.0f, opacity = std::clamp(material.opacity, 0.0f, 1.0f);
        if (material.volume_only()) opacity = 1.0f - std::sqrt(std::max(1.0f - volume_opacity(scene, object, volume_density), 0.0f));
        gl::Uniform1f(mesh_volume_, volume_density);
        gl::Uniform1i(mesh_alpha_mode_, material.volume_only() ? 2 : static_cast<int>(material.alpha_mode));
        gl::Uniform1f(mesh_alpha_cutoff_, material.alpha_cutoff);
        gl::Uniform1f(mesh_opacity_, opacity);
        for (int i = 0; i < 5; ++i) gl::Uniform1i(mesh_has_map_[i], has_map[i]);
        const bool patterned = !material.image && material.pattern != Pattern::None;
        gl::Uniform1i(mesh_has_pattern_, patterned ? 1 : 0);
        if (patterned) {
            gl::BindTexture(gl::TEXTURE_2D, texture_for(object.material));
            gl::Uniform1f(mesh_pattern_scale_, std::max(object.material.pattern_scale, 0.001f));
            const glm::vec3 extent = mesh->bounds().size() * glm::abs(object.transform.scale);
            gl::Uniform1i(mesh_swap_xy_, ops::grain_along_x(object.material, extent) ? 1 : 0);
        }
        gl::Uniform1f(mesh_bump_, patterned ? object.material.bump : 0.0f);
        gl::BindVertexArray(gpu.vao);
        gl::DrawElements(gl::TRIANGLES, gpu.index_count, gl::UNSIGNED_INT, nullptr);
    };
    // The ground shadow first: it writes no depth, so any object drawn over it hides it. It then
    // shows only where nothing else is, and never over terrain or a floor that dips below z = 0.
    if (light.enabled && eye.z > 0.0f) {
        draw_ground_shadow(view_proj, light);
        gl::UseProgram(mesh_program_);
    }
    for (const Object& object : scene.objects()) {
        const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
        if (!object.visible || !mesh || mesh->indices.empty()) continue;
        if (object.material.transmission > 0.0f || object.material.alpha_mode == AlphaMode::Blend || object.material.volume_only()) {
            glass.push_back(&object);  // see-through: after everything solid
        } else {
            draw_object(object);
        }
    }

    if (!glass.empty()) {
        // Farthest first, blended over everything already drawn, without hiding what comes after.
        std::vector<std::pair<float, const Object*>> order;
        for (const Object* o : glass) {
            const Bounds b = scene.world_bounds(*o);
            order.emplace_back(glm::length(b.center() - eye), o);
        }
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        gl::UseProgram(mesh_program_);
        gl::ActiveTexture(gl::TEXTURE1);
        gl::BindTexture(gl::TEXTURE_2D, shadow_texture_);
        gl::ActiveTexture(gl::TEXTURE0);
        gl::Enable(gl::BLEND);
        gl::BlendFunc(gl::ONE, gl::CONSTANT_COLOR);  // its own light plus what is behind, times its tint
        gl::DepthMask(0);
        for (const auto& [distance, object] : order) {
            // Light passing through: dimmed by the surface's reflection and tinted by the glass color.
            // Both sides of the glass are drawn, so each applies the square root: once in all, like renders.
            if (object->material.transmission <= 0.0f) {
                gl::BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);  // see-through (blend): over what is behind by its alpha
                draw_object(*object);
                continue;
            }
            const float t = std::clamp(object->material.transmission, 0.0f, 1.0f);
            const glm::vec3 tint = glm::pow(glm::clamp(object->material.base_color, 0.0f, 1.0f) * (0.92f * t), glm::vec3(0.5f / 2.2f));
            gl::BlendFunc(gl::ONE, gl::CONSTANT_COLOR);  // its own light plus what is behind, times its tint
            gl::BlendColor(tint.r, tint.g, tint.b, 1.0f);
            draw_object(*object);
        }
        gl::DepthMask(1);
        gl::BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
        gl::Disable(gl::BLEND);
    }

    if (options.grid) {
        gl::UseProgram(line_program_);
        gl::UniformMatrix4fv(line_view_proj_, 1, 0, glm::value_ptr(view_proj));
        // Lines and triangles at the same depth fight (a floor at z = 0 shows the grid dotted); a fixed
        // step in depth-buffer terms grows with distance just as depth precision shrinks.
        gl::Uniform1f(line_depth_push_, 1e-4f);  // about 0.5% of the view distance back: more than a pixel of a grazing floor
        gl::BindVertexArray(grid_vao_);
        gl::DrawArrays(gl::LINES, 0, grid_vertex_count_);
        gl::BindVertexArray(0);
    }
    if (options.helpers) {
        const Bounds bounds = scene.world_bounds();
        draw_helpers(scene, view_proj, bounds.empty ? 5.0f : 0.5f * glm::length(bounds.size()));
    }

    for (auto it = cache_.begin(); it != cache_.end();) {
        if (!it->second.used) {
            destroy(it->second.gpu);
            it = cache_.erase(it);
        } else {
            ++it;
        }
    }
    for (auto* cache : {&images_, &maps_}) {
        for (auto it = cache->begin(); it != cache->end();) {
            if (!it->second.used) {
                gl::DeleteTextures(1, &it->second.texture);
                it = cache->erase(it);
            } else {
                ++it;
            }
        }
    }
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (!it->second.used) {
            gl::DeleteTextures(1, &it->second.texture);
            it = textures_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace shapeword::detail

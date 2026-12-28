#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/matrix.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vector_relational.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec3.hpp>

#include "shapeword/core/sky.hpp"
#include "material_graph_glsl.hpp"
#include "shapeword/ops/material_graph.hpp"
#include "shapeword/ops/pattern.hpp"

namespace shapeword::detail {
namespace {

constexpr const char* kMeshVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec2 a_uv2;
layout(location = 4) in vec3 a_piece;  // timber: the size of the piece this vertex is of
uniform int u_swap_xy;  // 1: the pattern turned to X; 3: timber, along each piece's longest side
flat out int v_turn;
uniform mat4 u_model;
uniform mat4 u_view_proj;
uniform vec3 u_object_scale;
out vec3 v_world;
out vec3 v_normal;
out vec3 v_sized;  // object space with the object's scale applied: meters along its own axes
out vec3 v_sized_normal;  // the smooth normal in that frame
out vec2 v_uv;
out vec2 v_uv2;
void main() {
    vec3 piece = abs(a_piece * u_object_scale);
    v_turn = u_swap_xy != 3 ? u_swap_xy : piece.z > piece.x && piece.z > piece.y ? 2 : piece.x > piece.y ? 1 : 0;
    v_uv = a_uv;
    v_uv2 = a_uv2;
    v_sized_normal = a_normal / u_object_scale;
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
in vec3 v_sized_normal;
in vec2 v_uv;
in vec2 v_uv2;
uniform int u_second_uv;   // maps that read the mesh's second set of uvs (Material::MapBit), with mode 3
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
flat in int v_turn;
// Into the frame whose Y the pattern's grain follows, and back (ops::pattern_uv's turn).
vec3 turned(vec3 v) { return v_turn == 1 ? v.yxz : v_turn == 2 ? v.xzy : v; }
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
uniform sampler2DShadow u_near_shadow_map;  // the near cascade, when the view looks closely at a small part
uniform int u_use_near;
uniform mat4 u_near_view_proj;
uniform float u_near_offset;    // one of its texels, in meters
uniform float u_near_bias;      // its depth bias, as a share of its depth
uniform sampler2D u_ao;         // screen-space ambient occlusion, per pixel of the picture
uniform int u_use_ao;
uniform vec2 u_screen_texel;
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
uniform sampler2DShadow u_lamp_shadows;     // the lamps' shadow atlas: a row of six cube sides per lamp
uniform int u_lamp_slot[kMaxLights];        // the lamp's row, or -1 when it casts no shadow
uniform mat4 u_lamp_faces[24];              // row * 6 + side: world to that side's view
uniform float u_lamp_texel;                 // one texel of a side, in that side's 0..1 coordinates
uniform int u_sky_mode;         // 0 the studio, 1 a panorama (daylight sky or picture)
uniform sampler2D u_sky;        // the panorama, linear, with mipmaps
uniform sampler2D u_sky_light;  // the light a matte surface facing each way receives from it
uniform float u_sky_lod;        // the panorama's smallest mipmap level
uniform float u_sky_rotation;   // radians about Z
out vec4 frag_color;
uniform float u_exposure;  // 2^stops
uniform int u_agx;         // 1: AgX view transform, 0: standard
// Same as shapeword::display_color: linear light to gamma-encoded screen colors.
vec3 srgb_encode(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}
// Half a step of 8-bit noise, the same for a pixel every frame: smooth gradients show no bands.
vec3 dither() {
    return vec3((fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0);
}
const float kAgxCurve[25] = float[25](0, 0.000451442771, 0.00101966101, 0.00205095757, 0.00382309027, 0.00688625462, 0.0120907272, 0.0213420717, 0.0370281361, 0.0646197486, 0.109576798, 0.18239106, 0.277367813, 0.383398711, 0.490630588, 0.594380098, 0.688697096, 0.773843191, 0.847963525, 0.912692091, 0.966906974, 1, 1, 1, 1);
const float kAgxSlope[25] = float[25](0.0108346265, 0.0120754493, 0.0175853783, 0.0312918647, 0.0538870757, 0.0925564872, 0.159874857, 0.279324326, 0.480029992, 0.820704308, 1.33418477, 1.97836449, 2.40479691, 2.55907214, 2.53108691, 2.37140765, 2.14793331, 1.9020376, 1.65856366, 1.41616945, 0.986376361, 0, 0, 0, 0);
float agx_curve(float t) {
    t = clamp(t, 0.0, 1.0);
    int i = min(int(t * 24.0), 23);
    float u = t * 24.0 - float(i), h = 1.0 / 24.0, u2 = u * u, u3 = u2 * u;
    return (2.0 * u3 - 3.0 * u2 + 1.0) * kAgxCurve[i] + (u3 - 2.0 * u2 + u) * h * kAgxSlope[i] + (-2.0 * u3 + 3.0 * u2) * kAgxCurve[i + 1] + (u3 - u2) * h * kAgxSlope[i + 1];
}
vec3 display(vec3 linear) {
    vec3 c = linear * u_exposure;
    if (u_agx == 0) return srgb_encode(clamp(c, 0.0, 1.0));
    const mat3 inset = mat3(0.563553776, 0.123769018, 0.0995482763, 0.336513108, 0.745311637, 0.202470397, 0.0999331166, 0.130919345, 0.697981326);
    const mat3 outset = mat3(1.86561433, -0.238820934, -0.207399091, -0.71420136, 1.31650122, -0.312021572, -0.151412965, -0.0776802905, 1.51942066);
    vec3 v = inset * max(c, vec3(0.0));
    v = clamp(log2(max(v, vec3(1e-10))), -9.91276492, 6.42143743);
    v = (v - (-9.91276492)) / 16.3342023;
    return srgb_encode(clamp(outset * vec3(agx_curve(v.x), agx_curve(v.y), agx_curve(v.z)), 0.0, 1.0));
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

// How much each side of the box projection gives, as ops::pattern_projections: by the smooth normal,
// so curves fade from one side to the next.
vec3 pattern_weights() {
    vec3 n = turned(v_sized_normal);
    if (dot(n, n) <= 0.0) n = cross(dFdx(v_sized), dFdy(v_sized));
    vec3 a = abs(normalize(n));
    vec3 w = a * a * a;
    w *= w;
    w /= w.x + w.y + w.z;
    w = mix(w, vec3(0.0), lessThan(w, vec3(0.01)));
    return w / (w.x + w.y + w.z);
}

// Where a map reads: the layout given, or the second set of uvs for the maps that ask for it.
vec2 uv_for(vec2 uv, int bit) { return u_image_mode == 3 && (u_second_uv & bit) != 0 ? v_uv2 : uv; }

vec3 base_color() {
    if (u_image_mode != 0 && u_has_image != 0) return texture(u_image, uv_for(image_uv(), 1)).rgb * u_image_tint;  // sRGB texture: sampled as linear
    if (u_has_pattern == 0) return u_color;
    vec3 p = turned(v_sized);
    vec3 w = pattern_weights();
    vec3 sum = vec3(0.0);  // sRGB texture: sampled as linear
    if (w.x > 0.0) sum += w.x * texture(u_pattern, p.zy / u_pattern_scale).rgb;
    if (w.y > 0.0) sum += w.y * texture(u_pattern, p.xz / u_pattern_scale).rgb;
    if (w.z > 0.0) sum += w.z * texture(u_pattern, p.xy / u_pattern_scale).rgb;
    return sum;
}

// The normal tilted down the slope of the pattern's relief, as the path tracer does it.
vec3 bumped(vec3 n) {
    if (u_has_pattern == 0 || u_image_mode != 0 || u_bump <= 0.0) return n;
    vec3 p = turned(v_sized);
    vec3 w = pattern_weights();
    vec3 slope = vec3(0.0);
    for (int side = 0; side < 3; ++side) {
        if (w[side] <= 0.0) continue;
        vec2 uv;
        vec3 tu, tv;
        if (side == 0) { uv = p.zy; tu = vec3(0, 0, 1); tv = vec3(0, 1, 0); }
        else if (side == 1) { uv = p.xz; tu = vec3(1, 0, 0); tv = vec3(0, 0, 1); }
        else { uv = p.xy; tu = vec3(1, 0, 0); tv = vec3(0, 1, 0); }
        tu = turned(tu);
        tv = turned(tv);
        uv /= u_pattern_scale;
        const float e = 1.5 / 512.0;
        float du = (texture(u_pattern, uv + vec2(e, 0.0)).a - texture(u_pattern, uv - vec2(e, 0.0)).a) / (2.0 * e);
        float dv = (texture(u_pattern, uv + vec2(0.0, e)).a - texture(u_pattern, uv - vec2(0.0, e)).a) / (2.0 * e);
        vec3 wu = mat3(u_model) * (tu / u_object_scale), wv = mat3(u_model) * (tv / u_object_scale);
        slope += w[side] * (u_bump / u_pattern_scale) * (du * wu / dot(wu, wu) + dv * wv / dot(wv, wv));
    }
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

// The face's own normal (not smoothed or normal-mapped), set at the start of main.
vec3 g_face_normal;

// How far along the face's normal to look up a shadow map whose texels are `texel` meters wide,
// so a surface does not shadow itself (as EEVEE does): more where the sun grazes it, whose texels
// then stretch across more depth, and a little for the neighbouring faces; the 4 x 4 samples reach
// two texels aside, hence the scale.
float shadow_offset(float texel) {
    float cos_t = abs(dot(g_face_normal, u_sun_direction));
    float sin_t = sqrt(max(1.0 - cos_t * cos_t, 0.0));
    return texel * (0.3 + min(sin_t / max(cos_t, 0.2), 2.0));
}

// 1 = in sunlight, 0 = in shadow, softened by sampling a 4 x 4 neighbourhood.
float sunlit(vec3 n) {
    if (u_use_shadow == 0) return 1.0;
    // A facet turned from the sun on a surface whose smooth normal still faces it (near where the
    // light ends on a ball) would look up its own inside, shadowing whole facets: such facets look
    // up along the smooth normal instead.
    vec3 smooth_n = gl_FrontFacing ? normalize(v_normal) : -normalize(v_normal);
    vec3 toward = dot(g_face_normal, u_sun_direction) >= 0.0 ? g_face_normal : smooth_n;
    if (u_use_near != 0) {
        vec4 c = u_near_view_proj * vec4(v_world + toward * shadow_offset(u_near_offset), 1.0);
        vec3 q = c.xyz / c.w * 0.5 + 0.5;
        float edge = 3.0 * u_shadow_texel;
        if (q.x > edge && q.x < 1.0 - edge && q.y > edge && q.y < 1.0 - edge && q.z <= 1.0) {
            float sum = 0.0;
            for (int x = -2; x < 2; ++x) {
                for (int y = -2; y < 2; ++y) {
                    sum += texture(u_near_shadow_map, vec3(q.xy + (vec2(x, y) + 0.5) * u_shadow_texel, q.z - u_near_bias));
                }
            }
            return sum / 16.0;
        }
    }
    vec4 l = u_light_view_proj * vec4(v_world + toward * shadow_offset(u_normal_offset), 1.0);
    vec3 p = l.xyz / l.w * 0.5 + 0.5;
    if (p.x < 0.0 || p.x > 1.0 || p.y < 0.0 || p.y > 1.0 || p.z > 1.0) return 1.0;
    float sum = 0.0;
    for (int x = -2; x < 2; ++x) {
        for (int y = -2; y < 2; ++y) {
            sum += texture(u_shadow_map, vec3(p.xy + (vec2(x, y) + 0.5) * u_shadow_texel, p.z - 0.0001));
        }
    }
    return sum / 16.0;
}

)"  // split: MSVC limits one string literal to 16 KB
R"(
// 1 = lit by lamp i, 0 = something is between: the cube side the point is seen from, 2 x 2 samples.
float lamp_lit(int i, vec3 n) {
    int slot = u_lamp_slot[i];
    if (slot < 0) return 1.0;
    vec3 d = v_world - u_light_position[i];
    vec3 a = abs(d);
    int side = a.x >= a.y && a.x >= a.z ? (d.x > 0.0 ? 0 : 1) : a.y >= a.z ? (d.y > 0.0 ? 2 : 3) : (d.z > 0.0 ? 4 : 5);
    float texel_size = 2.0 * max(max(a.x, a.y), a.z) * u_lamp_texel;  // a texel's width in meters there
    vec4 c = u_lamp_faces[slot * 6 + side] * vec4(v_world + n * texel_size * 1.5, 1.0);
    vec3 p = c.xyz / c.w * 0.5 + 0.5;
    if (p.z > 1.0) return 1.0;
    vec2 tile = vec2(float(side), float(slot));
    float sum = 0.0;
    for (int x = 0; x < 2; ++x) {
        for (int y = 0; y < 2; ++y) {
            vec2 q = clamp(p.xy + (vec2(x, y) - 0.5) * u_lamp_texel, 0.5 * u_lamp_texel, 1.0 - 0.5 * u_lamp_texel);
            sum += texture(u_lamp_shadows, vec3((tile + q) / vec2(6.0, 4.0), p.z - 0.0002));
        }
    }
    return sum * 0.25;
}

// @graph
void main() {
    g_face_normal = cross(dFdx(v_world), dFdy(v_world));
    g_face_normal = dot(g_face_normal, g_face_normal) > 1e-20 ? normalize(g_face_normal) : normalize(v_normal);
    GraphOut graph;
    vec3 n = normalize(v_normal);
    if (u_has_graph != 0) {
        vec3 slope;
        graph = graph_shade(slope);
        if (dot(slope, slope) > 0.0) n = normalize(n - (slope - n * dot(n, slope)));
    } else {
        n = bumped(n);
    }
    vec2 uv = u_image_mode != 0 ? image_uv() : vec2(0.0);
    float alpha = u_opacity;
    if (u_has_graph != 0) alpha *= graph.alpha;
    if (u_has_image != 0 && u_image_mode != 0) {
        // Farther away the picture is averaged (mipmaps), which thins cut-out details such as
        // fences, twigs and lettering until they vanish: their alpha is read from a sharper level.
        // Smooth alpha reads the same at every level, so where a gradient is cut does not move.
        vec2 at = uv_for(uv, 1);
        alpha *= u_alpha_mode == 1 ? textureLod(u_image, at, 0.5 * mip_level(at)).a : texture(u_image, at).a;
    }
    if (u_alpha_mode == 1 && alpha < u_alpha_cutoff) discard;  // cut out
    n = mapped(n, uv_for(uv, 2));
    if (!gl_FrontFacing) n = -n;  // light the back of open surfaces too
    vec3 albedo = u_has_graph != 0 && u_graph_out0.x >= 0 ? graph.base_color : base_color();
    float metallic = u_has_graph != 0 ? graph.metallic : u_metallic;
    if (u_has_metallic_map != 0) metallic *= texture(u_metallic_map, uv_for(uv, 8)).b;
    float occlusion = u_has_occlusion_map != 0 ? mix(1.0, texture(u_occlusion_map, uv_for(uv, 16)).r, u_occlusion_strength) : 1.0;
    // Creases and contacts the screen shows (glass, see-through surfaces and volumes are not in it).
    if (u_use_ao != 0 && u_transmission < 0.5 && u_alpha_mode != 2 && u_volume <= 0.0) {
        occlusion *= texture(u_ao, gl_FragCoord.xy * u_screen_texel).r;
    }
    vec3 emission = u_emission;
    if (u_has_graph != 0) emission *= graph.emission;
    if (u_has_emission_map != 0) emission *= texture(u_emission_map, uv_for(uv, 32)).rgb;
    vec3 to_eye = normalize(u_eye - v_world);
    float head_light = max(dot(n, to_eye), 0.0);
    vec3 ambient = mix(vec3(0.10, 0.09, 0.08), vec3(0.22, 0.24, 0.28), 0.5 + 0.5 * n.z);

    float roughness = u_has_graph != 0 ? graph.roughness : u_roughness;
    if (u_has_roughness_map != 0) roughness *= texture(u_roughness_map, uv_for(uv, 4)).g;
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
        if (u_lamp_slot[i] >= 0 && dot(light, light) > 0.0) light *= lamp_lit(i, n);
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
    frag_color = vec4(display(color) * (1.0 - 0.5 * u_transmission) + dither(), u_alpha_mode == 2 ? clamp(alpha, 0.0, 1.0) : 1.0);
}
)";

constexpr const char* kShadowVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;
layout(location = 1) in vec3 a_normal;
layout(location = 2) in vec2 a_uv;
layout(location = 3) in vec2 a_uv2;
uniform mat4 u_model;
uniform mat4 u_light_view_proj;
uniform vec3 u_object_scale;
out vec3 v_sized;
out vec3 v_sized_normal;
out vec2 v_uv;
out vec2 v_uv2;
void main() {
    v_uv = a_uv;
    v_uv2 = a_uv2;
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
in vec2 v_uv2;
uniform int u_second_uv;     // the picture reads the second set of uvs (bit 1), with mode 3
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
        vec2 uv = u_image_mode == 3 && (u_second_uv & 1) != 0 ? v_uv2 : image_uv();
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
    vec3 c = clamp(v_color, 0.0, 1.0);
    frag_color = vec4(mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c)), 1.0);
}
)";

// Mesh edges for the wireframe and x-ray views: one flat color, pulled a little toward the eye so
// edges lying on a surface are not hidden by it.
constexpr const char* kWireVertexShader = R"(#version 330 core
layout(location = 0) in vec3 a_position;
uniform mat4 u_model;
uniform mat4 u_view_proj;
uniform float u_depth_push;
void main() {
    gl_Position = u_view_proj * u_model * vec4(a_position, 1.0);
    gl_Position.z -= u_depth_push * gl_Position.w;
}
)";

constexpr const char* kWireFragmentShader = R"(#version 330 core
uniform vec3 u_color;
out vec4 frag_color;
void main() {
    frag_color = vec4(u_color, 1.0);
}
)";

// The edges to draw of a mesh, as pairs of vertex indices. Vertices split for normals or texture
// seams are joined by position, and the diagonal splitting each quad into two triangles is left out
// (the longest side of both, between faces turned less than 15 degrees), as Blender shows quads.
std::vector<std::uint32_t> wire_edges(const Mesh& mesh) {
    const std::size_t n = mesh.positions.size();
    std::vector<std::uint32_t> weld(n);
    {
        struct Key {
            std::uint32_t x, y, z;
            bool operator==(const Key&) const = default;
        };
        struct Hash {
            std::size_t operator()(const Key& k) const {
                return (std::size_t{k.x} * 73856093u) ^ (std::size_t{k.y} * 19349663u) ^ (std::size_t{k.z} * 83492791u);
            }
        };
        std::unordered_map<Key, std::uint32_t, Hash> first;
        first.reserve(n);
        for (std::uint32_t i = 0; i < n; ++i) {
            const glm::vec3 p = mesh.positions[i] + glm::vec3(0.0f);  // -0 and 0 alike
            Key k{};
            std::memcpy(&k.x, &p.x, 4);
            std::memcpy(&k.y, &p.y, 4);
            std::memcpy(&k.z, &p.z, 4);
            weld[i] = first.emplace(k, i).first->second;
        }
    }
    struct Edge {
        std::uint32_t a, b, t0, t1;
        int count;
    };
    const std::size_t triangles = mesh.indices.size() / 3;
    std::unordered_map<std::uint64_t, std::uint32_t> lookup;
    lookup.reserve(triangles * 2);
    std::vector<Edge> edges;
    edges.reserve(triangles * 3 / 2 + 1);
    std::vector<glm::vec3> normals(triangles);
    std::vector<float> longest(triangles, 0.0f);
    for (std::size_t t = 0; t < triangles; ++t) {
        const std::uint32_t* v = &mesh.indices[3 * t];
        if (v[0] >= n || v[1] >= n || v[2] >= n) continue;
        const glm::vec3 &p0 = mesh.positions[v[0]], &p1 = mesh.positions[v[1]], &p2 = mesh.positions[v[2]];
        const glm::vec3 c = glm::cross(p1 - p0, p2 - p0);
        normals[t] = glm::length(c) > 0.0f ? glm::normalize(c) : glm::vec3(0.0f);
        longest[t] = std::max({glm::dot(p1 - p0, p1 - p0), glm::dot(p2 - p1, p2 - p1), glm::dot(p0 - p2, p0 - p2)});
        for (int k = 0; k < 3; ++k) {
            const std::uint32_t ia = v[k], ib = v[(k + 1) % 3];
            const std::uint32_t wa = weld[ia], wb = weld[ib];
            if (wa == wb) continue;
            const std::uint64_t key = (std::uint64_t{std::min(wa, wb)} << 32) | std::max(wa, wb);
            const auto [it, added] = lookup.emplace(key, static_cast<std::uint32_t>(edges.size()));
            if (added) {
                edges.push_back({ia, ib, static_cast<std::uint32_t>(t), UINT32_MAX, 1});
            } else if (++edges[it->second].count == 2) {
                edges[it->second].t1 = static_cast<std::uint32_t>(t);
            }
        }
    }
    std::vector<char> paired(triangles, 0);
    std::vector<std::uint32_t> out;
    out.reserve(edges.size() * 2);
    for (const Edge& e : edges) {
        if (e.count == 2 && !paired[e.t0] && !paired[e.t1]) {
            const glm::vec3 d = mesh.positions[e.b] - mesh.positions[e.a];
            const float length = glm::dot(d, d);
            if (length >= 0.999f * longest[e.t0] && length >= 0.999f * longest[e.t1] && glm::dot(normals[e.t0], normals[e.t1]) > 0.966f) {
                paired[e.t0] = paired[e.t1] = 1;
                continue;
            }
        }
        out.push_back(e.a);
        out.push_back(e.b);
    }
    return out;
}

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

// Ambient occlusion from the view's depth, by horizons (after Jimenez et al., "Practical Real-Time
// Strategies for Accurate Indirect Occlusion", the ground-truth AO that Blender's EEVEE builds on):
// in a few slices through the view direction, the highest point on each side within the radius
// bounds the sky the pixel sees, and the visible part of the cosine-weighted hemisphere is
// integrated exactly. So occlusion never exceeds what is really hidden (a crease or a floating
// brow darkens, but not to black), and points farther than the radius fade out of the horizon.
// The slices and steps are turned by a pattern that repeats every 4 x 4 pixels, which the blur
// after it averages away exactly.
constexpr const char* kAoFragmentShader = R"(#version 330 core
in vec2 v_ndc;
uniform sampler2D u_depth;
uniform mat4 u_inverse_projection;
uniform mat4 u_projection;
uniform vec2 u_texel;
uniform float u_radius;  // meters
out vec4 frag_color;
vec3 view_position(vec2 uv) {
    float d = texture(u_depth, uv).r;
    vec4 p = u_inverse_projection * vec4(uv * 2.0 - 1.0, d * 2.0 - 1.0, 1.0);
    return p.xyz / p.w;
}
// The highest horizon (as the cosine of its angle from the view direction) along one side.
float horizon(vec2 uv, vec2 step_uv, vec3 p, vec3 v, float offset) {
    const int kSteps = 6;
    float best = -1.0;
    for (int j = 0; j < kSteps; ++j) {
        float t = (float(j) + offset) / float(kSteps);
        vec2 q_uv = uv + step_uv * max(t * t, 0.0) + sign(step_uv) * u_texel * 0.5;
        if (q_uv.x < 0.0 || q_uv.x > 1.0 || q_uv.y < 0.0 || q_uv.y > 1.0) break;
        if (texture(u_depth, q_uv).r >= 1.0) continue;  // the background hides nothing
        vec3 d = view_position(q_uv) - p;
        float dist2 = dot(d, d);
        if (dist2 < 1e-12) continue;
        float c = dot(d, v) * inversesqrt(dist2);
        // Farther points weigh less, so what lies beyond the radius hides nothing.
        float falloff = clamp(1.0 - dist2 / (u_radius * u_radius), 0.0, 1.0);
        best = max(best, mix(-1.0, c, falloff));
    }
    return best;
}
void main() {
    vec2 uv = v_ndc * 0.5 + 0.5;
    if (texture(u_depth, uv).r >= 1.0) {
        frag_color = vec4(1.0);
        return;
    }
    vec3 p = view_position(uv);
    // The surface's slope from the neighbour on each side that lies nearer its plane: the GPU's
    // dFdx/dFdy pair pixels two by two, and a pair across a crease between two faces gets a normal
    // tilted into the surface, which drew dashed dark lines along the edges of low-poly models.
    vec3 left = p - view_position(uv - vec2(u_texel.x, 0.0)), right = view_position(uv + vec2(u_texel.x, 0.0)) - p;
    vec3 down = p - view_position(uv - vec2(0.0, u_texel.y)), up = view_position(uv + vec2(0.0, u_texel.y)) - p;
    vec3 n = normalize(cross(abs(left.z) < abs(right.z) ? left : right, abs(down.z) < abs(up.z) ? down : up));
    vec3 v = normalize(-p);
    if (dot(n, v) < 0.0) n = -n;
    // How many pixels the radius spans here.
    float pixels = clamp(u_radius * u_projection[1][1] / max(-p.z, 1e-4) * 0.5 / u_texel.y, 4.0, 96.0);
    ivec2 cell = ivec2(gl_FragCoord.xy) & 3;
    const float kOrder[16] = float[16](0.0, 8.0, 2.0, 10.0, 12.0, 4.0, 14.0, 6.0, 3.0, 11.0, 1.0, 9.0, 15.0, 7.0, 13.0, 5.0);
    float turn = (kOrder[cell.y * 4 + cell.x] + 0.5) / 16.0;
    float offset = fract(turn * 4.0 + 0.125);
    const int kSlices = 3;
    float visible = 0.0, weight = 0.0;
    for (int s = 0; s < kSlices; ++s) {
        float angle = (float(s) + turn) / float(kSlices) * 3.14159265;
        vec2 dir = vec2(cos(angle), sin(angle));
        // The slice's plane holds the view direction and the screen direction.
        vec3 side = normalize(vec3(dir, 0.0) - dot(vec3(dir, 0.0), v) * v);
        vec3 axis = cross(side, v);
        vec3 projected = n - axis * dot(n, axis);
        float length_n = length(projected);
        if (length_n < 1e-4) continue;
        float cos_n = clamp(dot(projected, v) / length_n, -1.0, 1.0);
        float gamma = sign(dot(projected, side)) * acos(cos_n);
        vec2 step_uv = dir * pixels * u_texel;
        float h1 = acos(clamp(horizon(uv, step_uv, p, v, offset), -1.0, 1.0));
        float h0 = -acos(clamp(horizon(uv, -step_uv, p, v, offset), -1.0, 1.0));
        h0 = gamma + max(h0 - gamma, -1.5707963);
        h1 = gamma + min(h1 - gamma, 1.5707963);
        float sin_g = sin(gamma);
        float arc = 0.25 * (-cos(2.0 * h0 - gamma) + cos_n + 2.0 * h0 * sin_g) + 0.25 * (-cos(2.0 * h1 - gamma) + cos_n + 2.0 * h1 * sin_g);
        visible += length_n * arc;
        weight += length_n;
    }
    float ao = weight > 0.0 ? clamp(visible / weight, 0.0, 1.0) : 1.0;
    frag_color = vec4(vec3(ao), 1.0);
}
)";

// A 4 x 4 average, which takes out the 4 x 4 pattern the horizons were turned by; only over
// pixels at about the same depth, so a near edge does not smear its shade onto what lies behind.
constexpr const char* kBlurFragmentShader = R"(#version 330 core
in vec2 v_ndc;
uniform sampler2D u_source;
uniform sampler2D u_depth;
uniform mat4 u_inverse_projection;
uniform vec2 u_texel;
out vec4 frag_color;
float view_depth(vec2 uv) {
    vec4 p = u_inverse_projection * vec4(uv * 2.0 - 1.0, texture(u_depth, uv).r * 2.0 - 1.0, 1.0);
    return -p.z / p.w;
}
void main() {
    vec2 uv = v_ndc * 0.5 + 0.5;
    float center = view_depth(uv);
    float sum = 0.0, total = 0.0;
    for (int x = -2; x < 2; ++x) {
        for (int y = -2; y < 2; ++y) {
            vec2 q = uv + (vec2(x, y) + 0.5) * u_texel;
            float w = 1.0 / (1.0 + 400.0 * abs(view_depth(q) - center) / max(center, 1e-4));
            sum += texture(u_source, q).r * w;
            total += w;
        }
    }
    frag_color = vec4(vec3(sum / total), 1.0);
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
vec3 srgb_encode(vec3 c) {
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));
}
// Half a step of 8-bit noise, the same for a pixel every frame: smooth gradients show no bands.
vec3 dither() {
    return vec3((fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5) / 255.0);
}
const float kAgxCurve[25] = float[25](0, 0.000451442771, 0.00101966101, 0.00205095757, 0.00382309027, 0.00688625462, 0.0120907272, 0.0213420717, 0.0370281361, 0.0646197486, 0.109576798, 0.18239106, 0.277367813, 0.383398711, 0.490630588, 0.594380098, 0.688697096, 0.773843191, 0.847963525, 0.912692091, 0.966906974, 1, 1, 1, 1);
const float kAgxSlope[25] = float[25](0.0108346265, 0.0120754493, 0.0175853783, 0.0312918647, 0.0538870757, 0.0925564872, 0.159874857, 0.279324326, 0.480029992, 0.820704308, 1.33418477, 1.97836449, 2.40479691, 2.55907214, 2.53108691, 2.37140765, 2.14793331, 1.9020376, 1.65856366, 1.41616945, 0.986376361, 0, 0, 0, 0);
float agx_curve(float t) {
    t = clamp(t, 0.0, 1.0);
    int i = min(int(t * 24.0), 23);
    float u = t * 24.0 - float(i), h = 1.0 / 24.0, u2 = u * u, u3 = u2 * u;
    return (2.0 * u3 - 3.0 * u2 + 1.0) * kAgxCurve[i] + (u3 - 2.0 * u2 + u) * h * kAgxSlope[i] + (-2.0 * u3 + 3.0 * u2) * kAgxCurve[i + 1] + (u3 - u2) * h * kAgxSlope[i + 1];
}
vec3 display(vec3 linear) {
    vec3 c = linear * u_exposure;
    if (u_agx == 0) return srgb_encode(clamp(c, 0.0, 1.0));
    const mat3 inset = mat3(0.563553776, 0.123769018, 0.0995482763, 0.336513108, 0.745311637, 0.202470397, 0.0999331166, 0.130919345, 0.697981326);
    const mat3 outset = mat3(1.86561433, -0.238820934, -0.207399091, -0.71420136, 1.31650122, -0.312021572, -0.151412965, -0.0776802905, 1.51942066);
    vec3 v = inset * max(c, vec3(0.0));
    v = clamp(log2(max(v, vec3(1e-10))), -9.91276492, 6.42143743);
    v = (v - (-9.91276492)) / 16.3342023;
    return srgb_encode(clamp(outset * vec3(agx_curve(v.x), agx_curve(v.y), agx_curve(v.z)), 0.0, 1.0));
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
    frag_color = vec4(display(color * u_ambient) + dither(), 1.0);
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

// A float as the 16-bit half float textures take (round to nearest; small values flush to 0).
std::uint16_t half_float(float value) {
    std::uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const int exponent = static_cast<int>((bits >> 23) & 0xffu) - 127 + 15;
    std::uint32_t mantissa = bits & 0x7fffffu;
    if (exponent <= 0) return static_cast<std::uint16_t>(sign);
    if (exponent >= 31) return static_cast<std::uint16_t>(sign | 0x7c00u);
    mantissa += 0x1000u;  // round
    if (mantissa & 0x800000u) {
        mantissa = 0;
        if (exponent + 1 >= 31) return static_cast<std::uint16_t>(sign | 0x7c00u);
        return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent + 1) << 10));
    }
    return static_cast<std::uint16_t>(sign | (static_cast<std::uint32_t>(exponent) << 10) | (mantissa >> 13));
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

// Whether a box lies wholly beyond one side of what a view or a light sees, so that nothing in it
// could be drawn. `to_clip` takes the box's own coordinates to clip space.
bool out_of_view(const Bounds& box, const glm::mat4& to_clip) {
    if (box.empty) return true;
    int beyond[6] = {};
    for (int c = 0; c < 8; ++c) {
        const glm::vec4 p = to_clip * glm::vec4((c & 1) ? box.max.x : box.min.x, (c & 2) ? box.max.y : box.min.y, (c & 4) ? box.max.z : box.min.z, 1.0f);
        const float edge = p.w + 1e-4f * std::abs(p.w);  // a hair wider, against rounding
        for (int axis = 0; axis < 3; ++axis) {
            if (p[axis] < -edge) ++beyond[2 * axis];
            if (p[axis] > edge) ++beyond[2 * axis + 1];
        }
    }
    return std::any_of(std::begin(beyond), std::end(beyond), [](int corners) { return corners == 8; });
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
        std::string fragment = kMeshFragmentShader;
        fragment.replace(fragment.find("// @graph"), 9, kMaterialGraphGlsl);
        mesh_program_ = link_program(kMeshVertexShader, fragment.c_str());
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
        mesh_has_graph_ = gl::GetUniformLocation(mesh_program_, "u_has_graph");
        mesh_graph_steps_ = gl::GetUniformLocation(mesh_program_, "u_graph_steps");
        mesh_graph_ = gl::GetUniformLocation(mesh_program_, "u_graph");
        mesh_graph_data_ = gl::GetUniformLocation(mesh_program_, "u_graph_data");
        mesh_graph_mode_ = gl::GetUniformLocation(mesh_program_, "u_graph_mode");
        mesh_graph_scale_ = gl::GetUniformLocation(mesh_program_, "u_graph_scale");
        mesh_graph_out0_ = gl::GetUniformLocation(mesh_program_, "u_graph_out0");
        mesh_graph_out1_ = gl::GetUniformLocation(mesh_program_, "u_graph_out1");
        mesh_graph_patterns_ = gl::GetUniformLocation(mesh_program_, "u_graph_patterns");
        mesh_shadow_map_ = gl::GetUniformLocation(mesh_program_, "u_shadow_map");
        mesh_use_shadow_ = gl::GetUniformLocation(mesh_program_, "u_use_shadow");
        mesh_light_view_proj_ = gl::GetUniformLocation(mesh_program_, "u_light_view_proj");
        mesh_shadow_texel_ = gl::GetUniformLocation(mesh_program_, "u_shadow_texel");
        mesh_normal_offset_ = gl::GetUniformLocation(mesh_program_, "u_normal_offset");
        mesh_image_ = gl::GetUniformLocation(mesh_program_, "u_image");
        mesh_image_mode_ = gl::GetUniformLocation(mesh_program_, "u_image_mode");
        mesh_second_uv_ = gl::GetUniformLocation(mesh_program_, "u_second_uv");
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
        mesh_lamp_shadows_ = gl::GetUniformLocation(mesh_program_, "u_lamp_shadows");
        mesh_near_shadow_map_ = gl::GetUniformLocation(mesh_program_, "u_near_shadow_map");
        mesh_use_near_ = gl::GetUniformLocation(mesh_program_, "u_use_near");
        mesh_near_view_proj_ = gl::GetUniformLocation(mesh_program_, "u_near_view_proj");
        mesh_near_offset_ = gl::GetUniformLocation(mesh_program_, "u_near_offset");
        mesh_near_bias_ = gl::GetUniformLocation(mesh_program_, "u_near_bias");
        mesh_lamp_slot_ = gl::GetUniformLocation(mesh_program_, "u_lamp_slot");
        mesh_lamp_faces_ = gl::GetUniformLocation(mesh_program_, "u_lamp_faces");
        mesh_lamp_texel_ = gl::GetUniformLocation(mesh_program_, "u_lamp_texel");
        mesh_sky_mode_ = gl::GetUniformLocation(mesh_program_, "u_sky_mode");
        mesh_sky_ = gl::GetUniformLocation(mesh_program_, "u_sky");
        mesh_sky_light_ = gl::GetUniformLocation(mesh_program_, "u_sky_light");
        mesh_sky_lod_ = gl::GetUniformLocation(mesh_program_, "u_sky_lod");
        mesh_sky_rotation_ = gl::GetUniformLocation(mesh_program_, "u_sky_rotation");

        ao_program_ = link_program(kSkyVertexShader, kAoFragmentShader);
        ao_inverse_projection_ = gl::GetUniformLocation(ao_program_, "u_inverse_projection");
        ao_projection_ = gl::GetUniformLocation(ao_program_, "u_projection");
        ao_texel_ = gl::GetUniformLocation(ao_program_, "u_texel");
        ao_radius_ = gl::GetUniformLocation(ao_program_, "u_radius");
        ao_depth_ = gl::GetUniformLocation(ao_program_, "u_depth");
        blur_program_ = link_program(kSkyVertexShader, kBlurFragmentShader);
        blur_texel_ = gl::GetUniformLocation(blur_program_, "u_texel");
        blur_source_ = gl::GetUniformLocation(blur_program_, "u_source");
        blur_depth_ = gl::GetUniformLocation(blur_program_, "u_depth");
        blur_inverse_projection_ = gl::GetUniformLocation(blur_program_, "u_inverse_projection");
        mesh_ao_ = gl::GetUniformLocation(mesh_program_, "u_ao");
        mesh_use_ao_ = gl::GetUniformLocation(mesh_program_, "u_use_ao");
        mesh_screen_texel_ = gl::GetUniformLocation(mesh_program_, "u_screen_texel");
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
        shadow_second_uv_ = gl::GetUniformLocation(shadow_program_, "u_second_uv");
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

        wire_program_ = link_program(kWireVertexShader, kWireFragmentShader);
        wire_model_ = gl::GetUniformLocation(wire_program_, "u_model");
        wire_view_proj_ = gl::GetUniformLocation(wire_program_, "u_view_proj");
        wire_color_ = gl::GetUniformLocation(wire_program_, "u_color");
        wire_depth_push_ = gl::GetUniformLocation(wire_program_, "u_depth_push");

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
        build_lamp_target();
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
    release_ao_targets();
    for (gl::GLuint* program : {&ao_program_, &blur_program_}) {
        if (*program != 0) gl::DeleteProgram(*program);
        *program = 0;
    }
    if (near_framebuffer_ != 0) {
        gl::DeleteFramebuffers(1, &near_framebuffer_);
        near_framebuffer_ = 0;
    }
    if (near_texture_ != 0) {
        gl::DeleteTextures(1, &near_texture_);
        near_texture_ = 0;
    }
    if (lamp_framebuffer_ != 0) {
        gl::DeleteFramebuffers(1, &lamp_framebuffer_);
        lamp_framebuffer_ = 0;
    }
    if (lamp_texture_ != 0) {
        gl::DeleteTextures(1, &lamp_texture_);
        lamp_texture_ = 0;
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
    if (wire_program_ != 0) {
        gl::DeleteProgram(wire_program_);
        wire_program_ = 0;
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
    gpu.bounds = mesh.bounds();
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
    if (!mesh.uvs2.empty() && mesh.uvs2.size() == mesh.positions.size()) {
        gl::GenBuffers(1, &gpu.uv2_buffer);
        gl::BindBuffer(gl::ARRAY_BUFFER, gpu.uv2_buffer);
        gl::BufferData(gl::ARRAY_BUFFER, byte_size(mesh.uvs2), mesh.uvs2.data(), gl::STATIC_DRAW);
        gl::EnableVertexAttribArray(3);
        gl::VertexAttribPointer(3, 2, gl::FLOAT, 0, static_cast<gl::GLsizei>(sizeof(glm::vec2)), nullptr);
    }

    gl::GenBuffers(1, &gpu.index_buffer);
    gl::BindBuffer(gl::ELEMENT_ARRAY_BUFFER, gpu.index_buffer);
    gl::BufferData(gl::ELEMENT_ARRAY_BUFFER, byte_size(mesh.indices), mesh.indices.data(), gl::STATIC_DRAW);
    gpu.index_count = static_cast<gl::GLsizei>(mesh.indices.size());

    gl::BindVertexArray(0);
    return gpu;
}

const ops::MeshParts& Renderer::pieces_of(const std::shared_ptr<const Mesh>& mesh) {
    gpu_mesh_for(mesh);
    CacheEntry& entry = cache_.at(mesh.get());
    if (!entry.parts) {
        entry.parts = std::make_unique<ops::MeshParts>(ops::mesh_parts(*mesh));
        if (!entry.parts->of_vertex.empty()) {
            gl::BindVertexArray(entry.gpu.vao);
            gl::GenBuffers(1, &entry.gpu.piece_buffer);
            gl::BindBuffer(gl::ARRAY_BUFFER, entry.gpu.piece_buffer);
            gl::BufferData(gl::ARRAY_BUFFER, byte_size(entry.parts->of_vertex), entry.parts->of_vertex.data(), gl::STATIC_DRAW);
            gl::EnableVertexAttribArray(4);
            gl::VertexAttribPointer(4, 3, gl::FLOAT, 0, static_cast<gl::GLsizei>(sizeof(glm::vec3)), nullptr);
            gl::BindVertexArray(0);
        }
    }
    return *entry.parts;
}

void Renderer::destroy(GpuMesh& gpu) {
    const gl::GLuint buffers[] = {gpu.position_buffer, gpu.normal_buffer, gpu.index_buffer, gpu.uv_buffer, gpu.edge_buffer, gpu.uv2_buffer, gpu.piece_buffer};
    gl::DeleteBuffers(7, buffers);
    gl::DeleteVertexArrays(1, &gpu.vao);
    if (gpu.edge_vao != 0) gl::DeleteVertexArrays(1, &gpu.edge_vao);
    gpu = {};
}

const Renderer::GpuMesh& Renderer::gpu_mesh_for(const std::shared_ptr<const Mesh>& mesh) {
    auto it = cache_.find(mesh.get());
    if (it == cache_.end()) {
        it = cache_.emplace(mesh.get(), CacheEntry{mesh, upload(*mesh), nullptr, false}).first;
    }
    it->second.used = true;
    return it->second.gpu;
}

const Renderer::GpuMesh& Renderer::wire_mesh_for(const std::shared_ptr<const Mesh>& mesh) {
    gpu_mesh_for(mesh);
    GpuMesh& gpu = cache_.at(mesh.get()).gpu;
    if (gpu.edge_count < 0) {
        const std::vector<std::uint32_t> edges = wire_edges(*mesh);
        gl::GenVertexArrays(1, &gpu.edge_vao);
        gl::BindVertexArray(gpu.edge_vao);
        gl::BindBuffer(gl::ARRAY_BUFFER, gpu.position_buffer);
        gl::EnableVertexAttribArray(0);
        gl::VertexAttribPointer(0, 3, gl::FLOAT, 0, static_cast<gl::GLsizei>(sizeof(glm::vec3)), nullptr);
        gl::GenBuffers(1, &gpu.edge_buffer);
        gl::BindBuffer(gl::ELEMENT_ARRAY_BUFFER, gpu.edge_buffer);
        gl::BufferData(gl::ELEMENT_ARRAY_BUFFER, byte_size(edges), edges.data(), gl::STATIC_DRAW);
        gpu.edge_count = static_cast<gl::GLsizei>(edges.size());
        gl::BindVertexArray(0);
    }
    return gpu;
}

void Renderer::draw_wires(const Scene& scene, const glm::mat4& view_proj, const RenderOptions& options) {
    // Dark edges over a light background, light ones over a dark one, a little of each object's color.
    const glm::vec3 bg = scene.environment().background;
    const bool light_background = 0.2126f * bg.r + 0.7152f * bg.g + 0.0722f * bg.b > 0.18f;
    const glm::vec3 ink = light_background ? glm::vec3(0.05f) : glm::vec3(0.92f);
    gl::UseProgram(wire_program_);
    gl::UniformMatrix4fv(wire_view_proj_, 1, 0, glm::value_ptr(view_proj));
    gl::Enable(gl::BLEND);
    gl::BlendFunc(gl::CONSTANT_ALPHA, gl::ONE_MINUS_CONSTANT_ALPHA);
    gl::DepthMask(0);
    const auto pass = [&](float alpha) {
        gl::BlendColor(0.0f, 0.0f, 0.0f, alpha);
        for (const Object& object : scene.objects()) {
            const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
            if (!object.visible || !mesh || mesh->indices.empty()) continue;
            const GpuMesh& gpu = wire_mesh_for(mesh);
            if (gpu.edge_count == 0) continue;
            const glm::mat4 model = scene.world_matrix(object);
            if (out_of_view(gpu.bounds, view_proj * model)) continue;
            const glm::vec3 tint = glm::pow(glm::clamp(object.material.base_color, 0.0f, 1.0f), glm::vec3(1.0f / 2.2f));
            const glm::vec3 color = glm::mix(ink, tint, 0.3f);
            gl::UniformMatrix4fv(wire_model_, 1, 0, glm::value_ptr(model));
            gl::Uniform3fv(wire_color_, 1, glm::value_ptr(color));
            gl::BindVertexArray(gpu.edge_vao);
            gl::DrawElements(gl::LINES, gpu.edge_count, gl::UNSIGNED_INT, nullptr);
        }
    };
    if (options.shading == Shading::Wireframe) {
        // Edges in front strong, those behind the surfaces faint, as in Blender's wireframe view.
        gl::Uniform1f(wire_depth_push_, 5e-5f);
        gl::DepthFunc(gl::LEQUAL);
        pass(1.0f);
        gl::DepthFunc(gl::GREATER);
        pass(0.22f);
        gl::DepthFunc(gl::LEQUAL);
    } else {
        gl::Uniform1f(wire_depth_push_, 0.0f);
        gl::Disable(gl::DEPTH_TEST);
        pass(0.6f);
        gl::Enable(gl::DEPTH_TEST);
    }
    gl::BindVertexArray(0);
    gl::DepthMask(1);
    gl::BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
    gl::Disable(gl::BLEND);
}

void Renderer::build_shadow_target() {
    build_depth_target(shadow_framebuffer_, shadow_texture_);
    build_depth_target(near_framebuffer_, near_texture_);
}

void Renderer::build_depth_target(gl::GLuint& framebuffer, gl::GLuint& texture) {
    gl::GenTextures(1, &texture);
    gl::BindTexture(gl::TEXTURE_2D, texture);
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
    gl::GenFramebuffers(1, &framebuffer);
    gl::BindFramebuffer(gl::FRAMEBUFFER, framebuffer);
    gl::FramebufferTexture2D(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::TEXTURE_2D, texture, 0);
    gl::DrawBuffer(gl::NONE);
    gl::ReadBuffer(gl::NONE);
    const bool complete = gl::CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    gl::BindFramebuffer(gl::FRAMEBUFFER, static_cast<gl::GLuint>(previous));
    gl::BindTexture(gl::TEXTURE_2D, 0);
    if (!complete) {
        // Shadows are a nicety: render without them rather than fail.
        gl::DeleteFramebuffers(1, &framebuffer);
        gl::DeleteTextures(1, &texture);
        framebuffer = 0;
        texture = 0;
    }
}

void Renderer::release_ao_targets() {
    if (ao_depth_framebuffer_ != 0) gl::DeleteFramebuffers(1, &ao_depth_framebuffer_);
    if (ao_depth_texture_ != 0) gl::DeleteTextures(1, &ao_depth_texture_);
    for (int i = 0; i < 2; ++i) {
        if (ao_framebuffer_[i] != 0) gl::DeleteFramebuffers(1, &ao_framebuffer_[i]);
        if (ao_texture_[i] != 0) gl::DeleteTextures(1, &ao_texture_[i]);
        ao_framebuffer_[i] = ao_texture_[i] = 0;
    }
    ao_depth_framebuffer_ = ao_depth_texture_ = 0;
    ao_width_ = ao_height_ = 0;
}

void Renderer::build_ao_targets(int width, int height) {
    release_ao_targets();
    gl::GLint previous = 0;
    gl::GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &previous);
    bool complete = true;
    const auto texture = [&](gl::GLuint& id, gl::GLenum internal, gl::GLenum format, gl::GLenum type, gl::GLenum filter) {
        gl::GenTextures(1, &id);
        gl::BindTexture(gl::TEXTURE_2D, id);
        gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(internal), width, height, 0, format, type, nullptr);
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(filter));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(filter));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    };
    texture(ao_depth_texture_, gl::DEPTH_COMPONENT24, gl::DEPTH_COMPONENT, gl::FLOAT, gl::NEAREST);
    gl::GenFramebuffers(1, &ao_depth_framebuffer_);
    gl::BindFramebuffer(gl::FRAMEBUFFER, ao_depth_framebuffer_);
    gl::FramebufferTexture2D(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::TEXTURE_2D, ao_depth_texture_, 0);
    gl::DrawBuffer(gl::NONE);
    gl::ReadBuffer(gl::NONE);
    complete = complete && gl::CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    for (int i = 0; i < 2; ++i) {
        texture(ao_texture_[i], gl::RGBA8, gl::RGBA, gl::UNSIGNED_BYTE, gl::LINEAR);
        gl::GenFramebuffers(1, &ao_framebuffer_[i]);
        gl::BindFramebuffer(gl::FRAMEBUFFER, ao_framebuffer_[i]);
        gl::FramebufferTexture2D(gl::FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, ao_texture_[i], 0);
        gl::DrawBuffer(gl::COLOR_ATTACHMENT0);
        complete = complete && gl::CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    }
    gl::BindFramebuffer(gl::FRAMEBUFFER, static_cast<gl::GLuint>(previous));
    gl::BindTexture(gl::TEXTURE_2D, 0);
    if (!complete) {
        release_ao_targets();  // the picture is drawn without it
        return;
    }
    ao_width_ = width;
    ao_height_ = height;
}

bool Renderer::draw_ambient_occlusion(const Scene& scene, const RenderView& view, int width, int height) {
    if (ao_program_ == 0 || blur_program_ == 0 || width <= 0 || height <= 0) return false;
    const Bounds bounds = scene_bounds_;
    if (bounds.empty) return false;
    if (width != ao_width_ || height != ao_height_) build_ao_targets(width, height);
    if (ao_depth_framebuffer_ == 0) return false;
    const glm::mat4 view_proj = view.projection * view.view;
    gl::BindFramebuffer(gl::FRAMEBUFFER, ao_depth_framebuffer_);
    gl::Viewport(0, 0, width, height);
    gl::Clear(gl::DEPTH_BUFFER_BIT);
    draw_casters(scene, view_proj, false);
    ao_view_proj_ = view_proj;
    // How far around a point to look: a share of how far away the view looks, or of the scene.
    const float radius = view.focus > 0.0f ? std::clamp(view.focus * 0.05f, 0.02f, 2.0f) : std::clamp(0.03f * glm::length(bounds.size()), 0.02f, 2.0f);
    gl::Disable(gl::DEPTH_TEST);
    gl::DepthMask(0);
    gl::BindVertexArray(catcher_vao_);  // any vertex array: the triangle comes from gl_VertexID
    gl::BindFramebuffer(gl::FRAMEBUFFER, ao_framebuffer_[0]);
    gl::UseProgram(ao_program_);
    const glm::mat4 inverse_projection = glm::inverse(view.projection);
    gl::UniformMatrix4fv(ao_inverse_projection_, 1, 0, glm::value_ptr(inverse_projection));
    gl::UniformMatrix4fv(ao_projection_, 1, 0, glm::value_ptr(view.projection));
    gl::Uniform2f(ao_texel_, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    gl::Uniform1f(ao_radius_, radius);
    gl::Uniform1i(ao_depth_, 0);
    gl::ActiveTexture(gl::TEXTURE0);
    gl::BindTexture(gl::TEXTURE_2D, ao_depth_texture_);
    gl::DrawArrays(gl::TRIANGLES, 0, 3);
    gl::BindFramebuffer(gl::FRAMEBUFFER, ao_framebuffer_[1]);
    gl::UseProgram(blur_program_);
    gl::Uniform2f(blur_texel_, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    gl::Uniform1i(blur_source_, 0);
    gl::Uniform1i(blur_depth_, 1);
    gl::UniformMatrix4fv(blur_inverse_projection_, 1, 0, glm::value_ptr(inverse_projection));
    gl::BindTexture(gl::TEXTURE_2D, ao_texture_[0]);
    gl::ActiveTexture(gl::TEXTURE1);
    gl::BindTexture(gl::TEXTURE_2D, ao_depth_texture_);
    gl::DrawArrays(gl::TRIANGLES, 0, 3);
    gl::BindTexture(gl::TEXTURE_2D, 0);
    gl::ActiveTexture(gl::TEXTURE0);
    gl::BindTexture(gl::TEXTURE_2D, 0);
    gl::BindVertexArray(0);
    gl::DepthMask(1);
    gl::Enable(gl::DEPTH_TEST);
    return true;
}

std::optional<glm::vec3> Renderer::surface_at(const RenderView& view, int width, int height, int x, int y) const {
    const glm::mat4 view_proj = view.projection * view.view;
    if (ao_depth_framebuffer_ == 0 || width != ao_width_ || height != ao_height_ || view_proj != ao_view_proj_) return std::nullopt;
    if (x < 0 || y < 0 || x >= width || y >= height) return std::nullopt;
    gl::GLint previous = 0;
    gl::GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &previous);
    float depth = 1.0f;
    gl::BindFramebuffer(gl::FRAMEBUFFER, ao_depth_framebuffer_);
    gl::ReadPixels(x, y, 1, 1, gl::DEPTH_COMPONENT, gl::FLOAT, &depth);
    gl::BindFramebuffer(gl::FRAMEBUFFER, static_cast<gl::GLuint>(previous));
    if (!(depth < 1.0f)) return std::nullopt;  // nothing there
    const glm::vec4 ndc(2.0f * (static_cast<float>(x) + 0.5f) / static_cast<float>(width) - 1.0f,
                        2.0f * (static_cast<float>(y) + 0.5f) / static_cast<float>(height) - 1.0f, 2.0f * depth - 1.0f, 1.0f);
    const glm::vec4 world = glm::inverse(view_proj) * ndc;
    if (std::abs(world.w) < 1e-12f) return std::nullopt;
    return glm::vec3(world) / world.w;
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

gl::GLuint Renderer::graph_texture_for(const std::shared_ptr<const MaterialGraph>& shared) {
    const MaterialGraph& graph = *shared;
    auto it = graph_textures_.find(&graph);
    if (it == graph_textures_.end()) {
        // Four texels per step, then the stops (see material_graph_glsl.hpp).
        std::vector<float> texels;
        texels.reserve((graph.steps.size() * 4 + graph.data.size()) * 4);
        for (const MaterialGraph::Step& s : graph.steps) {
            const float row[16] = {static_cast<float>(s.op), static_cast<float>(s.out), static_cast<float>(s.in[0]), static_cast<float>(s.in[1]),
                                   static_cast<float>(s.in[2]), static_cast<float>(s.in[3]), static_cast<float>(s.in[4]), static_cast<float>(s.in[5]),
                                   static_cast<float>(s.mode[0]), static_cast<float>(s.mode[1]), s.value[0], s.value[1],
                                   s.value[2], s.value[3], s.value[4], s.value[5]};
            texels.insert(texels.end(), row, row + 16);
        }
        for (const glm::vec4& d : graph.data) texels.insert(texels.end(), {d.x, d.y, d.z, d.w});
        if (texels.empty()) texels.assign(4, 0.0f);
        GraphTextureEntry entry;
        entry.graph = shared;
        gl::GenTextures(1, &entry.texture);
        gl::BindTexture(gl::TEXTURE_2D, entry.texture);
        gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::RGBA32F), static_cast<gl::GLsizei>(texels.size() / 4), 1, 0, gl::RGBA, gl::FLOAT,
                       texels.data());
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::NEAREST));
        gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::NEAREST));
        it = graph_textures_.emplace(&graph, entry).first;
    }
    it->second.used = true;
    return it->second.texture;
}

gl::GLuint Renderer::pattern_weights_texture() {
    if (pattern_weights_ != 0) return pattern_weights_;
    // Each pattern's shares of its two colors and its height (ops::pattern_weights,
    // ops::pattern_height), one 512 x 512 layer each in the order of the Pattern enum after None.
    constexpr int kSize = 512, kLayers = 9;
    std::vector<std::uint16_t> texels(static_cast<std::size_t>(kSize) * kSize * 4 * kLayers);
    for (int layer = 0; layer < kLayers; ++layer) {
        const auto pattern = static_cast<Pattern>(layer + 1);
        const bool hard = pattern == Pattern::Checker || pattern == Pattern::Stripes || pattern == Pattern::Bricks ||
                          pattern == Pattern::Wood || pattern == Pattern::Tiles || pattern == Pattern::Timber || pattern == Pattern::Grass;
        const int samples = hard ? 3 : 1;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                glm::vec2 sum(0.0f);
                for (int sy = 0; sy < samples; ++sy) {
                    for (int sx = 0; sx < samples; ++sx) {
                        sum += ops::pattern_weights(pattern, (static_cast<float>(x) + (static_cast<float>(sx) + 0.5f) / static_cast<float>(samples)) / kSize,
                                                    (static_cast<float>(y) + (static_cast<float>(sy) + 0.5f) / static_cast<float>(samples)) / kSize);
                    }
                }
                sum /= static_cast<float>(samples * samples);
                const float height = ops::pattern_height(pattern, (static_cast<float>(x) + 0.5f) / kSize, (static_cast<float>(y) + 0.5f) / kSize);
                std::uint16_t* t = &texels[((static_cast<std::size_t>(layer) * kSize + static_cast<std::size_t>(y)) * kSize + static_cast<std::size_t>(x)) * 4];
                t[0] = half_float(sum.x);
                t[1] = half_float(sum.y);
                t[2] = half_float(height);
                t[3] = half_float(1.0f);
            }
        }
    }
    gl::GenTextures(1, &pattern_weights_);
    gl::BindTexture(gl::TEXTURE_2D_ARRAY, pattern_weights_);
    gl::TexImage3D(gl::TEXTURE_2D_ARRAY, 0, static_cast<gl::GLint>(gl::RGBA16F), kSize, kSize, kLayers, 0, gl::RGBA, gl::HALF_FLOAT, texels.data());
    gl::GenerateMipmap(gl::TEXTURE_2D_ARRAY);
    gl::TexParameteri(gl::TEXTURE_2D_ARRAY, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR_MIPMAP_LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D_ARRAY, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D_ARRAY, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::REPEAT));
    gl::TexParameteri(gl::TEXTURE_2D_ARRAY, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::REPEAT));
    return pattern_weights_;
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

void Renderer::build_lamp_target() {
    gl::GenTextures(1, &lamp_texture_);
    gl::BindTexture(gl::TEXTURE_2D, lamp_texture_);
    gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::DEPTH_COMPONENT24), 6 * kLampTile, kShadowLamps * kLampTile, 0,
                   gl::DEPTH_COMPONENT, gl::FLOAT, nullptr);
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MIN_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_MAG_FILTER, static_cast<gl::GLint>(gl::LINEAR));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_S, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_WRAP_T, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_COMPARE_MODE, static_cast<gl::GLint>(gl::COMPARE_REF_TO_TEXTURE));
    gl::TexParameteri(gl::TEXTURE_2D, gl::TEXTURE_COMPARE_FUNC, static_cast<gl::GLint>(gl::LEQUAL));
    gl::GLint previous = 0;
    gl::GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &previous);
    gl::GenFramebuffers(1, &lamp_framebuffer_);
    gl::BindFramebuffer(gl::FRAMEBUFFER, lamp_framebuffer_);
    gl::FramebufferTexture2D(gl::FRAMEBUFFER, gl::DEPTH_ATTACHMENT, gl::TEXTURE_2D, lamp_texture_, 0);
    gl::DrawBuffer(gl::NONE);
    gl::ReadBuffer(gl::NONE);
    const bool complete = gl::CheckFramebufferStatus(gl::FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
    gl::BindFramebuffer(gl::FRAMEBUFFER, static_cast<gl::GLuint>(previous));
    gl::BindTexture(gl::TEXTURE_2D, 0);
    if (!complete) {  // lamps then light without shadows
        gl::DeleteFramebuffers(1, &lamp_framebuffer_);
        gl::DeleteTextures(1, &lamp_texture_);
        lamp_framebuffer_ = 0;
        lamp_texture_ = 0;
    }
}

Renderer::LampShadows Renderer::plan_lamp_shadows(const Scene& scene) const {
    LampShadows plan;
    const Bounds bounds = scene_bounds_;
    if (lamp_framebuffer_ == 0 || !scene.environment().shadows || bounds.empty) return plan;
    // The lamps in the shader's order (as set_lights), the strongest kShadowLamps of them shadowed.
    struct Lamp {
        int index;
        float power;
        glm::vec3 position;
        glm::vec3 axis;
        float half_angle;  // radians; pi for all around
    };
    std::vector<Lamp> lamps;
    int index = 0;
    for (const Object& o : scene.objects()) {
        if (o.type != ObjectType::Light || !o.visible || index == 8) continue;
        const glm::mat4 m = scene.world_matrix(o);
        const glm::vec3 axis = glm::vec3(m * glm::vec4(0, 0, -1, 0));
        const float half = o.light.type == LightType::Spot ? glm::radians(std::clamp(o.light.spot_size, 1.0f, 180.0f) * 0.5f)
                           : o.light.type == LightType::Area ? glm::half_pi<float>()
                                                              : glm::pi<float>();
        if (o.light.power > 0.0f) {
            lamps.push_back({index, o.light.power, glm::vec3(m[3]), glm::length(axis) > 0.0f ? glm::normalize(axis) : glm::vec3(0, 0, -1), half});
        }
        ++index;
    }
    std::stable_sort(lamps.begin(), lamps.end(), [](const Lamp& a, const Lamp& b) { return a.power > b.power; });
    if (lamps.size() > static_cast<std::size_t>(kShadowLamps)) lamps.resize(kShadowLamps);
    static const glm::vec3 kAxes[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    static const glm::vec3 kUps[6] = {{0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 0, 1}, {0, 1, 0}, {0, 1, 0}};
    for (const Lamp& lamp : lamps) {
        const int slot = plan.count++;
        plan.slot[lamp.index] = slot;
        float far = 0.0f;
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 corner((c & 1) ? bounds.max.x : bounds.min.x, (c & 2) ? bounds.max.y : bounds.min.y, (c & 4) ? bounds.max.z : bounds.min.z);
            far = std::max(far, glm::distance(corner, lamp.position));
        }
        far = std::max(far * 1.05f, 0.1f);
        const float near = std::clamp(far * 1e-4f, 0.002f, 0.05f);
        plan.far[slot] = far;
        const glm::mat4 projection = glm::perspective(glm::half_pi<float>(), 1.0f, near, far);
        for (int side = 0; side < 6; ++side) {
            plan.faces[slot * 6 + side] = projection * glm::lookAt(lamp.position, lamp.position + kAxes[side], kUps[side]);
            // A side reaches 54.7 degrees from its axis: skip it when the spot's cone misses it.
            const float apart = std::acos(std::clamp(glm::dot(kAxes[side], lamp.axis), -1.0f, 1.0f));
            plan.drawn[slot * 6 + side] = apart < lamp.half_angle + glm::radians(56.0f);
        }
    }
    return plan;
}

void Renderer::draw_lamp_shadows(const Scene& scene, const LampShadows& lamps) {
    gl::BindFramebuffer(gl::FRAMEBUFFER, lamp_framebuffer_);
    gl::Viewport(0, 0, 6 * kLampTile, kShadowLamps * kLampTile);
    gl::Clear(gl::DEPTH_BUFFER_BIT);
    for (int slot = 0; slot < lamps.count; ++slot) {
        for (int side = 0; side < 6; ++side) {
            if (!lamps.drawn[slot * 6 + side]) continue;
            gl::Viewport(side * kLampTile, slot * kLampTile, kLampTile, kLampTile);
            draw_casters(scene, lamps.faces[slot * 6 + side], true);
        }
    }
}

// The sun's shadow in two cascades: one over the whole scene, as it always was, and, when the view
// looks closely at a small part of a large scene, one over that part alone (the view's frustum out
// to a few times the distance it looks at, within the scene's box) at the same resolution.
Renderer::SunShadow Renderer::fit_light(const Scene& scene, const RenderView& view) const {
    SunShadow light;
    const Bounds bounds = scene_bounds_;
    const Environment& environment = scene.environment();
    if (bounds.empty || shadow_framebuffer_ == 0 || !environment.shadows || environment.sun_strength <= 0.0f) return light;
    const glm::vec3 sun = glm::normalize(environment.sun_direction);
    if (sun.z < 0.02f) return light;  // the sun is down: nothing to cast shadows
    light.center = bounds.center();
    light.radius = std::max(0.5f * glm::length(bounds.size()), 0.05f) * 1.02f;
    const float distance = light.radius * 3.0f;
    const glm::mat4 sun_view = glm::lookAt(light.center + sun * distance, light.center, glm::vec3(0, 0, 1));
    // Deep enough to reach the ground beyond the objects, where their shadows fall.
    const glm::mat4 projection =
        glm::ortho(-light.radius, light.radius, -light.radius, light.radius, distance - light.radius * 1.5f, distance + light.radius * 4.0f);
    light.view_proj = projection * sun_view;
    light.enabled = true;

    if (near_framebuffer_ == 0 || !(view.focus > 0.0f)) return light;
    const glm::mat4 inverse = glm::inverse(view.projection * view.view);
    const float reach = view.focus * 2.5f;
    Bounds frustum;
    for (int c = 0; c < 4; ++c) {
        const glm::vec2 ndc((c & 1) ? 1.0f : -1.0f, (c & 2) ? 1.0f : -1.0f);
        const glm::vec4 a = inverse * glm::vec4(ndc, -1.0f, 1.0f), b = inverse * glm::vec4(ndc, 1.0f, 1.0f);
        if (std::abs(a.w) < 1e-12f || std::abs(b.w) < 1e-12f) return light;
        const glm::vec3 near_point = glm::vec3(a) / a.w, far_point = glm::vec3(b) / b.w;
        const glm::vec3 along = far_point - near_point;
        const float length = glm::length(along);
        frustum.expand(near_point);
        frustum.expand(length > reach ? near_point + along * (reach / length) : far_point);
    }
    const glm::vec3 low = glm::max(bounds.min, frustum.min), high = glm::min(bounds.max, frustum.max);
    if (!glm::all(glm::lessThan(low, high))) return light;
    Bounds seen;
    seen.expand(low);
    seen.expand(high);
    const float radius = std::max(0.5f * glm::length(seen.size()), 0.05f) * 1.05f;
    if (radius > 0.4f * light.radius) return light;  // little to gain: the whole-scene map is sharp enough
    light.near_center = seen.center();
    light.near_radius = radius;
    // Deep enough for the whole scene along the sun, so whatever stands between the sun and that
    // part casts, and no deeper: the depth bias below is a share of this depth.
    float lowest = 0.0f, highest = 0.0f;
    for (int c = 0; c < 8; ++c) {
        const glm::vec3 corner((c & 1) ? bounds.max.x : bounds.min.x, (c & 2) ? bounds.max.y : bounds.min.y, (c & 4) ? bounds.max.z : bounds.min.z);
        const float along = glm::dot(corner - light.near_center, sun);
        lowest = std::min(lowest, along);
        highest = std::max(highest, along);
    }
    const float margin = 0.05f * (highest - lowest) + 0.1f;
    const float back = highest + margin;
    const glm::mat4 near_view = glm::lookAt(light.near_center + sun * back, light.near_center, glm::vec3(0, 0, 1));
    light.near_depth = (back - lowest + margin) - 0.01f;
    light.near_view_proj = glm::ortho(-radius, radius, -radius, radius, 0.01f, back - lowest + margin) * near_view;
    light.near_enabled = true;
    return light;
}

void Renderer::draw_shadow_maps(const Scene& scene, const SunShadow& light) {
    if (!sun_drawn_) {
        gl::BindFramebuffer(gl::FRAMEBUFFER, shadow_framebuffer_);
        gl::Viewport(0, 0, kShadowSize, kShadowSize);
        gl::Clear(gl::DEPTH_BUFFER_BIT);
        draw_casters(scene, light.view_proj, false);
        sun_drawn_ = true;
    }
    if (light.near_enabled && near_drawn_ != light.near_view_proj) {
        near_drawn_ = light.near_view_proj;
        gl::BindFramebuffer(gl::FRAMEBUFFER, near_framebuffer_);
        gl::Viewport(0, 0, kShadowSize, kShadowSize);
        gl::Clear(gl::DEPTH_BUFFER_BIT);
        draw_casters(scene, light.near_view_proj, false);
    }
}

// Everything that casts a shadow, as depth seen from a light. A lamp is not shadowed by a glowing
// surface (its bulb or a lit shade around it).
void Renderer::draw_casters(const Scene& scene, const glm::mat4& view_proj, bool for_lamps) {
    gl::Enable(gl::DEPTH_TEST);
    gl::Enable(gl::POLYGON_OFFSET_FILL);
    // Only a little: a slope-scaled offset pushes faces the light grazes (a fence's slats seen
    // edge-on) behind what they should shadow; the receivers' normal offset keeps off the acne.
    gl::PolygonOffset(0.0f, 4.0f);
    gl::UseProgram(shadow_program_);
    gl::UniformMatrix4fv(shadow_light_view_proj_, 1, 0, glm::value_ptr(view_proj));
    gl::Uniform1i(shadow_image_, 0);
    gl::ActiveTexture(gl::TEXTURE0);
    for (const Object& object : scene.objects()) {
        const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
        if (!object.visible || !mesh || mesh->indices.empty() || object.material.transmission > 0.5f) continue;
        if (for_lamps && object.material.emits()) continue;
        if (object.recipe_part == "fur") continue;  // the skin under it casts; each strand on the next one would only darken the coat
        if (object.material.volume_only()) {  // as a see-through surface: a shadow where it hides half or more
            float density = 0.0f;
            if (volume_opacity(scene, object, density) < 0.5f) continue;
        }
        const GpuMesh& gpu = gpu_mesh_for(mesh);
        const glm::mat4 model = scene.world_matrix(object);
        if (out_of_view(gpu.bounds, view_proj * model)) continue;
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
                const Bounds& local = gpu.bounds;
                const glm::vec3 a = local.min * object.transform.scale, b = local.max * object.transform.scale;
                const glm::vec3 low = glm::min(a, b), size = glm::max(a, b) - low;
                gl::Uniform3fv(shadow_bounds_min_, 1, glm::value_ptr(low));
                gl::Uniform3fv(shadow_bounds_size_, 1, glm::value_ptr(size));
            }
            gl::Uniform1i(shadow_image_mode_, mode);
            gl::Uniform1i(shadow_second_uv_, mode == 3 && mesh->uvs2.size() == mesh->positions.size() ? m.second_uv_maps : 0);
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
            // The edge softens over blend of the cosines inside the cone, as in Blender.
            const float cos_outer = std::cos(outer);
            cones[count] = glm::vec2(cos_outer, std::max(cos_outer + (1.0f - cos_outer) * std::clamp(l.spot_blend, 0.0f, 1.0f), cos_outer + 1e-4f));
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
    } else if (environment.sky == SkyMode::Sky || environment.sky == SkyMode::Dusk) {
        const glm::vec3 d = environment.sun_direction, c = environment.sun_color;
        std::snprintf(key, sizeof key, "%s %.4f %.4f %.4f %.4f %.4f %.4f", to_string(environment.sky), d.x, d.y, d.z, c.r, c.g, c.b);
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

void Renderer::draw_marks(const std::vector<Mark>& marks, const RenderView& view, const glm::mat4& view_proj) {
    std::vector<glm::vec3> data;  // position, color, position, color, ...
    const glm::vec3 color(1.0f, 0.35f, 0.02f);
    const auto line = [&](glm::vec3 from, glm::vec3 to) { data.insert(data.end(), {from, color, to, color}); };
    for (const Mark& mark : marks) {
        // The cross keeps its size on the screen.
        const float size = 0.02f * std::max(glm::length(mark.point - view.eye), 1e-3f);
        for (int axis = 0; axis < 3; ++axis) {
            glm::vec3 d(0.0f);
            d[axis] = size;
            line(mark.point - d, mark.point + d);
        }
        if (!mark.box) continue;
        for (int corner = 0; corner < 8; ++corner) {
            for (int bit = 1; bit < 8; bit <<= 1) {
                if ((corner & bit) == 0) line((*mark.box)[static_cast<std::size_t>(corner)], (*mark.box)[static_cast<std::size_t>(corner | bit)]);
            }
        }
    }
    if (data.empty()) return;
    gl::UseProgram(line_program_);
    gl::UniformMatrix4fv(line_view_proj_, 1, 0, glm::value_ptr(view_proj));
    gl::Uniform1f(line_depth_push_, 0.0f);
    gl::BindVertexArray(helper_vao_);
    gl::BindBuffer(gl::ARRAY_BUFFER, helper_buffer_);
    gl::BufferData(gl::ARRAY_BUFFER, byte_size(data), data.data(), gl::DYNAMIC_DRAW);
    gl::Disable(gl::DEPTH_TEST);
    gl::DrawArrays(gl::LINES, 0, static_cast<gl::GLsizei>(data.size() / 2));
    gl::Enable(gl::DEPTH_TEST);
    gl::BindVertexArray(0);
}

void Renderer::draw(const Scene& scene, const RenderView& view, int width, int height, const RenderOptions& options) {
    gl::GLint target = 0;
    gl::GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &target);
    for (auto& [key, entry] : cache_) entry.used = false;
    for (auto& [key, entry] : textures_) entry.used = false;
    for (auto& [key, entry] : images_) entry.used = false;
    for (auto& [key, entry] : maps_) entry.used = false;
    for (auto& [key, entry] : graph_textures_) entry.used = false;

    scene_bounds_ = {};
    for (const Object& object : scene.objects()) {
        const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
        if (!object.visible || !mesh || mesh->positions.empty()) continue;
        const Bounds local = mesh->indices.empty() ? mesh->bounds() : gpu_mesh_for(mesh).bounds;
        scene_bounds_.expand(local.transformed(scene.world_matrix(object)));
    }

    const bool solid = options.shading == Shading::Solid;
    const SunShadow light = solid ? fit_light(scene, view) : SunShadow{};
    if (options.scene_version == 0 || options.scene_version != shadows_version_) {
        shadows_version_ = options.scene_version;
        sun_drawn_ = lamps_drawn_ = false;
        near_drawn_.reset();
    }
    if (light.enabled) draw_shadow_maps(scene, light);
    const LampShadows lamps = solid ? plan_lamp_shadows(scene) : LampShadows{};
    if (lamps.count > 0 && !lamps_drawn_) {
        draw_lamp_shadows(scene, lamps);
        lamps_drawn_ = true;
    }
    const bool occlusion = solid && options.corner_shading && draw_ambient_occlusion(scene, view, width, height);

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
    gl::Uniform1i(mesh_graph_, 12);
    gl::Uniform1i(mesh_graph_patterns_, 13);
    for (int i = 0; i < 5; ++i) gl::Uniform1i(mesh_map_[i], 4 + i);  // texture units 4-8
    gl::Uniform1i(mesh_shadow_map_, 1);
    gl::Uniform1i(mesh_use_shadow_, light.enabled ? 1 : 0);
    gl::UniformMatrix4fv(mesh_light_view_proj_, 1, 0, glm::value_ptr(light.view_proj));
    gl::Uniform1f(mesh_shadow_texel_, 1.0f / static_cast<float>(kShadowSize));
    gl::Uniform1f(mesh_normal_offset_, 2.0f * light.radius / static_cast<float>(kShadowSize));
    gl::Uniform1i(mesh_use_ao_, occlusion ? 1 : 0);
    gl::Uniform1i(mesh_ao_, 11);
    gl::Uniform2f(mesh_screen_texel_, 1.0f / static_cast<float>(std::max(width, 1)), 1.0f / static_cast<float>(std::max(height, 1)));
    gl::ActiveTexture(gl::TEXTURE11);
    gl::BindTexture(gl::TEXTURE_2D, occlusion ? ao_texture_[1] : 0);
    gl::ActiveTexture(gl::TEXTURE0);
    gl::Uniform1i(mesh_use_near_, light.near_enabled ? 1 : 0);
    gl::UniformMatrix4fv(mesh_near_view_proj_, 1, 0, glm::value_ptr(light.near_view_proj));
    gl::Uniform1f(mesh_near_offset_, 2.0f * light.near_radius / static_cast<float>(kShadowSize));
    // Two texels' width in meters, or 2 mm at least, as a share of the cascade's depth.
    const float near_texel = 2.0f * light.near_radius / static_cast<float>(kShadowSize);
    gl::Uniform1f(mesh_near_bias_, light.near_enabled ? std::max(2.0f * near_texel, 0.002f) / std::max(light.near_depth, 1e-3f) : 0.0f);
    gl::Uniform1i(mesh_near_shadow_map_, 10);
    gl::ActiveTexture(gl::TEXTURE0 + 10);
    gl::BindTexture(gl::TEXTURE_2D, near_texture_ != 0 ? near_texture_ : shadow_texture_);
    gl::ActiveTexture(gl::TEXTURE0);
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
        Bounds box = scene_bounds_;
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
    gl::Uniform1iv(mesh_lamp_slot_, 8, lamps.slot);
    gl::Uniform1i(mesh_lamp_shadows_, 9);
    gl::Uniform1f(mesh_lamp_texel_, 1.0f / static_cast<float>(kLampTile));
    if (lamps.count > 0) gl::UniformMatrix4fv(mesh_lamp_faces_, lamps.count * 6, 0, glm::value_ptr(lamps.faces[0]));
    gl::ActiveTexture(gl::TEXTURE0 + 9);
    gl::BindTexture(gl::TEXTURE_2D, lamp_texture_);  // a depth texture even when no lamp uses it
    gl::ActiveTexture(gl::TEXTURE1);
    gl::BindTexture(gl::TEXTURE_2D, shadow_texture_);
    gl::ActiveTexture(gl::TEXTURE0);
    std::vector<const Object*> glass;  // drawn last, see-through
    const auto draw_object = [&](const Object& object) {
        const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
        const GpuMesh& gpu = gpu_mesh_for(mesh);
        const glm::mat4 model = scene.world_matrix(object);
        if (out_of_view(gpu.bounds, view_proj * model)) return;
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
            const gl::GLenum own = material.image_wrap == ImageWrap::Clamp    ? gl::CLAMP_TO_EDGE
                                   : material.image_wrap == ImageWrap::Mirror ? gl::MIRRORED_REPEAT
                                                                              : gl::REPEAT;
            const auto wrap = static_cast<gl::GLint>(image_mode == 2 ? gl::CLAMP_TO_EDGE : image_mode == 3 ? own : gl::REPEAT);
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
            const Bounds& local = gpu.bounds;
            const glm::vec3 a = local.min * object.transform.scale, b = local.max * object.transform.scale;
            const glm::vec3 low = glm::min(a, b), size = glm::max(a, b) - low;
            gl::Uniform3fv(mesh_bounds_min_, 1, glm::value_ptr(low));
            gl::Uniform3fv(mesh_bounds_size_, 1, glm::value_ptr(size));
        }
        gl::Uniform1i(mesh_image_mode_, image_mode);
        gl::Uniform1i(mesh_second_uv_, image_mode == 3 && mesh->uvs2.size() == mesh->positions.size() ? material.second_uv_maps : 0);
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
            Pattern pattern = object.material.pattern;
            if (pattern == Pattern::Timber) pattern = ops::shown_pattern(pattern, pieces_of(mesh), object.transform.scale);
            if (pattern == object.material.pattern) {
                gl::BindTexture(gl::TEXTURE_2D, texture_for(object.material));
            } else {
                Material shown = object.material;
                shown.pattern = pattern;
                gl::BindTexture(gl::TEXTURE_2D, texture_for(shown));
            }
            gl::Uniform1f(mesh_pattern_scale_, std::max(object.material.pattern_scale, 0.001f));
            const glm::vec3 extent = gpu.bounds.size() * glm::abs(object.transform.scale);
            gl::Uniform1i(mesh_swap_xy_, pattern == Pattern::Timber ? 3 : pattern == Pattern::Wood && extent.x > extent.y ? 1 : 0);
            // One piece: the same size for every vertex, as no buffer gives another.
            if (pattern == Pattern::Timber) {
                const glm::vec3 piece = gpu.bounds.size();
                gl::VertexAttrib3f(4, piece.x, piece.y, piece.z);
            }
        }
        const MaterialGraph* graph = object.material.graph.get();
        gl::Uniform1i(mesh_has_graph_, graph != nullptr ? 1 : 0);
        if (graph != nullptr) {
            gl::ActiveTexture(gl::TEXTURE12);
            gl::BindTexture(gl::TEXTURE_2D, graph_texture_for(object.material.graph));
            gl::ActiveTexture(gl::TEXTURE13);
            gl::BindTexture(gl::TEXTURE_2D_ARRAY, pattern_weights_texture());
            gl::ActiveTexture(gl::TEXTURE0);
            gl::Uniform1i(mesh_graph_steps_, static_cast<gl::GLint>(graph->steps.size()));
            gl::Uniform1i(mesh_graph_data_, static_cast<gl::GLint>(4 * graph->steps.size()));
            gl::Uniform1i(mesh_graph_mode_, static_cast<gl::GLint>(graph->coordinates));
            gl::Uniform1f(mesh_graph_scale_, std::max(graph->scale, 1e-4f));
            gl::Uniform3i(mesh_graph_out0_, graph->base_color, graph->roughness, graph->metallic);
            gl::Uniform3i(mesh_graph_out1_, graph->height, graph->emission, graph->alpha);
            const glm::vec3 extent = gpu.bounds.size() * glm::abs(object.transform.scale);
            gl::Uniform1i(mesh_swap_xy_, ops::graph_swap_xy(*graph, extent) ? 1 : 0);
        }
        gl::Uniform1f(mesh_bump_, patterned || graph != nullptr ? object.material.bump : 0.0f);
        gl::BindVertexArray(gpu.vao);
        gl::DrawElements(gl::TRIANGLES, gpu.index_count, gl::UNSIGNED_INT, nullptr);
    };
    // The ground shadow first: it writes no depth, so any object drawn over it hides it. It then
    // shows only where nothing else is, and never over terrain or a floor that dips below z = 0.
    if (light.enabled && eye.z > 0.0f) {
        draw_ground_shadow(view_proj, light);
        gl::UseProgram(mesh_program_);
    }
    if (options.shading == Shading::Wireframe) {
        // Only the depth of the surfaces, so the edges they hide can be drawn faint.
        gl::ColorMask(0, 0, 0, 0);
        for (const Object& object : scene.objects()) {
            const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
            if (object.visible && mesh && !mesh->indices.empty()) draw_object(object);
        }
        gl::ColorMask(1, 1, 1, 1);
    } else if (options.shading == Shading::XRay) {
        // Every surface a third opaque, farthest first, hiding nothing.
        std::vector<std::pair<float, const Object*>> order;
        for (const Object& object : scene.objects()) {
            const std::shared_ptr<const Mesh>& mesh = object.shown_mesh();
            if (object.visible && mesh && !mesh->indices.empty()) order.emplace_back(glm::length(scene.world_bounds(object).center() - eye), &object);
        }
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        gl::Enable(gl::BLEND);
        gl::BlendFunc(gl::CONSTANT_ALPHA, gl::ONE_MINUS_CONSTANT_ALPHA);
        gl::BlendColor(0.0f, 0.0f, 0.0f, 0.35f);
        gl::DepthMask(0);
        for (const auto& [distance, object] : order) draw_object(*object);
        gl::DepthMask(1);
        gl::BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
        gl::Disable(gl::BLEND);
    }
    for (const Object& object : scene.objects()) {
        if (!solid) break;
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
                // Its far side first, then its near side over it, so a see-through shape shows its
                // front in front whatever order its triangles come in.
                gl::Enable(gl::CULL_FACE);
                gl::CullFace(gl::FRONT);
                draw_object(*object);
                gl::CullFace(gl::BACK);
                draw_object(*object);
                gl::Disable(gl::CULL_FACE);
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

    if (!solid) draw_wires(scene, view_proj, options);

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
        const Bounds bounds = scene_bounds_;
        draw_helpers(scene, view_proj, bounds.empty ? 5.0f : 0.5f * glm::length(bounds.size()));
    }
    if (!options.marks.empty()) draw_marks(options.marks, view, view_proj);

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
    for (auto it = graph_textures_.begin(); it != graph_textures_.end();) {
        if (!it->second.used) {
            gl::DeleteTextures(1, &it->second.texture);
            it = graph_textures_.erase(it);
        } else {
            ++it;
        }
    }
}

}  // namespace shapeword::detail

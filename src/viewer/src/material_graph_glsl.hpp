#pragma once

// The node materials' steps (ops::run_material_graph, src/ops/src/material_graph.cpp) in GLSL, for
// the viewer's mesh shader: the same functions line for line, so the viewer shows what renders do.
// The program is a row of RGBA32F texels, four per step (op, out, in0, in1 | in2..in5 | mode0,
// mode1, value0, value1 | value2..value5), then the color ramps' stops. Change both together,
// and the graphics card's copy in src/render/shaders/trace.comp.

namespace shapeword::detail {

inline constexpr const char* kMaterialGraphGlsl = R"(
uniform int u_has_graph;             // a node material
uniform int u_graph_steps;
uniform sampler2D u_graph;           // the program
uniform int u_graph_data;            // where the stops start, in texels
uniform int u_graph_mode;            // 0 box, 1 object, 2 world, 3 uv
uniform float u_graph_scale;         // box: meters per repeat
uniform ivec3 u_graph_out0;          // registers of base color, roughness, metallic (-1 none)
uniform ivec3 u_graph_out1;          // height, emission, alpha
uniform sampler2DArray u_graph_patterns;  // the patterns' color shares and height, one layer each

const int kGraphRegisters = 128;
vec3 g_r[kGraphRegisters];
float g_lod;  // the pattern pictures' mipmap level for one unit of the coordinates

uint hash4(uint x, uint y, uint z, uint seed) {
    uint h = x * 0x8da6b343u ^ y * 0xd8163841u ^ z * 0xcb1ab31fu ^ seed * 0x165667b1u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return h;
}
float to01(uint h) { return float(h & 0xffffffu) / 16777215.0; }
int wrap_cell(int c, int period) {
    if (period <= 0) return c;
    return c - period * int(floor(float(c) / float(period)));
}
float gradient_dot(uint h, vec3 f) {
    uint k = h & 15u;
    float u = k < 8u ? f.x : f.y;
    float v = k < 4u ? f.y : (k == 12u || k == 14u ? f.x : f.z);
    return ((k & 1u) != 0u ? -u : u) + ((k & 2u) != 0u ? -v : v);
}
float perlin(vec3 p, ivec3 period, uint seed) {
    vec3 i = floor(p);
    vec3 f = p - i;
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    ivec3 c = ivec3(i);
    float corner[8];
    for (int k = 0; k < 8; ++k) {
        int dx = k & 1, dy = (k >> 1) & 1, dz = (k >> 2) & 1;
        uint h = hash4(uint(wrap_cell(c.x + dx, period.x)), uint(wrap_cell(c.y + dy, period.y)), uint(wrap_cell(c.z + dz, period.z)), seed);
        corner[k] = gradient_dot(h, f - vec3(float(dx), float(dy), float(dz)));
    }
    float x0 = mix(corner[0], corner[1], u.x), x1 = mix(corner[2], corner[3], u.x);
    float x2 = mix(corner[4], corner[5], u.x), x3 = mix(corner[6], corner[7], u.x);
    return mix(mix(x0, x1, u.y), mix(x2, x3, u.y), u.z);
}
float fractal(vec3 p, float detail, float roughness, ivec3 period, uint seed) {
    float d = clamp(detail, 0.0, 15.0);
    int n = int(floor(d));
    float rest = d - float(n);
    float sum = 0.0, amplitude = 1.0, total = 0.0, scale = 1.0;
    ivec3 per = period;
    for (int o = 0; o <= n; ++o) {
        sum += amplitude * perlin(p * scale, per, seed + uint(o));
        total += amplitude;
        amplitude *= clamp(roughness, 0.0, 1.0);
        scale *= 2.0;
        per *= 2;
    }
    float value = sum / total;
    if (rest > 0.0) {
        float next = amplitude * perlin(p * scale, per, seed + uint(n + 1));
        value = mix(value, (sum + next) / (total + amplitude), rest);
    }
    return 0.5 + 0.5 * value;
}
vec3 random3(ivec3 c, uint seed) {
    uint x = uint(c.x), y = uint(c.y), z = uint(c.z);
    return vec3(to01(hash4(x, y, z, seed)), to01(hash4(x, y, z, seed + 1u)), to01(hash4(x, y, z, seed + 2u)));
}
float graph_luminance(vec3 c) { return 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b; }
vec3 rgb_to_hsv(vec3 c) {
    float mx = max(max(c.r, c.g), c.b), mn = min(min(c.r, c.g), c.b);
    float delta = mx - mn;
    float h = 0.0;
    float s = mx > 0.0 ? delta / mx : 0.0;
    if (delta > 0.0) {
        if (mx == c.r) h = (c.g - c.b) / delta;
        else if (mx == c.g) h = 2.0 + (c.b - c.r) / delta;
        else h = 4.0 + (c.r - c.g) / delta;
        h /= 6.0;
        if (h < 0.0) h += 1.0;
    }
    return vec3(h, s, mx);
}
vec3 hsv_to_rgb(vec3 hsv) {
    float h = (hsv.x - floor(hsv.x)) * 6.0;
    vec3 k = clamp(abs(mod(vec3(h) + vec3(0.0, 4.0, 2.0), 6.0) - 3.0) - 1.0, 0.0, 1.0);
    return hsv.z * mix(vec3(1.0), k, hsv.y);
}
float safe_power(float a, float b) {
    if (a >= 0.0) return pow(a, b);
    if (b == floor(b)) return (mod(b, 2.0) == 0.0 ? 1.0 : -1.0) * pow(-a, b);
    return 0.0;
}
float math1(int op, float a, float b, float c) {
    if (op == 0) return a + b;
    if (op == 1) return a - b;
    if (op == 2) return a * b;
    if (op == 3) return b != 0.0 ? a / b : 0.0;
    if (op == 4) return a * b + c;
    if (op == 5) return safe_power(a, b);
    if (op == 6) return a > 0.0 && b > 0.0 && b != 1.0 ? log(a) / log(b) : 0.0;
    if (op == 7) return a > 0.0 ? sqrt(a) : 0.0;
    if (op == 8) return abs(a);
    if (op == 9) return min(a, b);
    if (op == 10) return max(a, b);
    if (op == 11) return a < b ? 1.0 : 0.0;
    if (op == 12) return a > b ? 1.0 : 0.0;
    if (op == 13) return sign(a);
    if (op == 14) return floor(a + 0.5);
    if (op == 15) return floor(a);
    if (op == 16) return ceil(a);
    if (op == 17) return a - floor(a);
    if (op == 18) return b != 0.0 ? a - b * floor(a / b) : 0.0;
    if (op == 19) return b != 0.0 ? floor(a / b) * b : 0.0;
    if (op == 20) return sin(a);
    if (op == 21) return cos(a);
    if (op == 22) return smoothstep(b, c, a);
    return 0.0;
}
vec3 graph_blend(int mode, float f, vec3 a, vec3 b) {
    if (mode == 0) return mix(a, b, f);
    if (mode == 1) return mix(a, a * b, f);
    if (mode == 2) return a + b * f;
    if (mode == 3) return a - b * f;
    if (mode == 4) return vec3(1.0) - (vec3(1.0 - f) + f * (vec3(1.0) - b)) * (vec3(1.0) - a);
    if (mode == 5) {
        vec3 r;
        for (int k = 0; k < 3; ++k) r[k] = a[k] < 0.5 ? a[k] * (1.0 - f + 2.0 * f * b[k]) : 1.0 - (1.0 - f + 2.0 * f * (1.0 - b[k])) * (1.0 - a[k]);
        return r;
    }
    if (mode == 6) return mix(a, min(a, b), f);
    if (mode == 7) return mix(a, max(a, b), f);
    if (mode == 8) return mix(a, abs(a - b), f);
    if (mode == 9) {
        vec3 r;
        for (int k = 0; k < 3; ++k) r[k] = b[k] != 0.0 ? mix(a[k], a[k] / b[k], f) : a[k];
        return r;
    }
    return a;
}
mat3 euler_degrees(vec3 degrees) {
    vec3 r = radians(degrees);
    float cx = cos(r.x), sx = sin(r.x), cy = cos(r.y), sy = sin(r.y), cz = cos(r.z), sz = sin(r.z);
    mat3 rx = mat3(1, 0, 0, 0, cx, sx, 0, -sx, cx);
    mat3 ry = mat3(cy, 0, -sy, 0, 1, 0, sy, 0, cy);
    mat3 rz = mat3(cz, sz, 0, -sz, cz, 0, 0, 0, 1);
    return rz * ry * rx;
}
)"  // split: MSVC limits one string literal to 16 KB
R"(vec4 graph_texel(int i) { return texelFetch(u_graph, ivec2(i, 0), 0); }

void graph_run() {
    for (int i = 0; i < u_graph_steps; ++i) {
        vec4 t0 = graph_texel(4 * i), t1 = graph_texel(4 * i + 1), t2 = graph_texel(4 * i + 2), t3 = graph_texel(4 * i + 3);
        int op = int(t0.x), out_reg = int(t0.y);
        vec3 a = g_r[int(t0.z)], b = g_r[int(t0.w)], c = g_r[int(t1.x)], d = g_r[int(t1.y)];
        int mode0 = int(t2.x), mode1 = int(t2.y);
        if (op == 0) {
            g_r[out_reg] = vec3(t2.z, t2.w, t3.x);
        } else if (op == 1) {
            g_r[out_reg] = vec3(mode0 == 0 ? graph_luminance(a) : (a.x + a.y + a.z) / 3.0);
        } else if (op == 2) {  // noise
            bool periodic = (mode1 & 1) != 0;
            float scale = periodic ? max(1.0, floor(b.x + 0.5)) : b.x;
            ivec3 per = periodic ? ivec3(int(scale), int(scale), 0) : ivec3(0);
            vec3 p = a * scale;
            uint seed = uint(mode0);
            float distortion = g_r[int(t1.z)].x;
            if (distortion != 0.0) p += distortion * vec3(perlin(p, per, seed + 101u), perlin(p, per, seed + 102u), perlin(p, per, seed + 103u));
            float fac = fractal(p, c.x, d.x, per, seed);
            g_r[out_reg] = vec3(fac);
            g_r[out_reg + 1] = (mode1 & 2) != 0 ? vec3(fac, fractal(p, c.x, d.x, per, seed + 1000u), fractal(p, c.x, d.x, per, seed + 2000u)) : vec3(fac);
        } else if (op == 3) {  // voronoi
            bool periodic = (mode1 & 1) != 0;
            int feature = (mode1 >> 1) & 3;
            float scale = periodic ? max(1.0, floor(b.x + 0.5)) : b.x;
            ivec3 per = periodic ? ivec3(int(scale), int(scale), 0) : ivec3(0);
            vec3 p = a * scale;
            vec3 cell = floor(p);
            vec3 f = p - cell;
            ivec3 ci = ivec3(cell);
            uint seed = uint(mode0);
            float randomness = clamp(c.x, 0.0, 1.0);
            float f1 = 1e9, f2 = 1e9;
            ivec3 nearest = ivec3(0);
            for (int dz = -1; dz <= 1; ++dz) {
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        ivec3 w = ivec3(wrap_cell(ci.x + dx, per.x), wrap_cell(ci.y + dy, per.y), wrap_cell(ci.z + dz, per.z));
                        vec3 point = vec3(float(dx), float(dy), float(dz)) + randomness * random3(w, seed);
                        float dist = length(point - f);
                        if (dist < f1) { f2 = f1; f1 = dist; nearest = w; }
                        else if (dist < f2) { f2 = dist; }
                    }
                }
            }
            g_r[out_reg] = vec3(feature == 0 ? f1 : feature == 1 ? f2 : f2 - f1);
            g_r[out_reg + 1] = random3(nearest, seed + 7u);
        } else if (op == 4) {  // wave
            vec3 p = a * b.x;
            int axis = mode1 & 3, profile = (mode1 >> 4) & 3;
            float n = mode0 == 0 ? (axis == 3 ? (p.x + p.y + p.z) / 3.0 : p[axis]) : length(p);
            if (c.x != 0.0) n += c.x * (fractal(p, d.x, 0.5, ivec3(0), 9u) * 2.0 - 1.0);
            float fac;
            if (profile == 0) fac = 0.5 + 0.5 * sin(6.28318530718 * n - 1.57079632679);
            else if (profile == 1) fac = n - floor(n);
            else fac = 1.0 - abs((n - floor(n)) * 2.0 - 1.0);
            g_r[out_reg] = vec3(fac);
        } else if (op == 5) {  // gradient
            int axis = mode1;
            float x = a[axis], y = a[(axis + 1) % 3];
            float t = 0.0;
            if (mode0 == 0) t = x;
            else if (mode0 == 1) t = max(x, 0.0) * max(x, 0.0);
            else if (mode0 == 2) { float q = clamp(x, 0.0, 1.0); t = q * q * (3.0 - 2.0 * q); }
            else if (mode0 == 3) t = (x + y) * 0.5;
            else if (mode0 == 4) t = max(1.0 - length(a), 0.0);
            else if (mode0 == 5) t = atan(y, x) / 6.28318530718 + 0.5;
            g_r[out_reg] = vec3(clamp(t, 0.0, 1.0));
        } else if (op == 6) {  // checker
            vec3 p = floor(a * b.x);
            int sum = int(p.x) + int(p.y) + int(p.z);
            bool first = (sum & 1) == 0;
            g_r[out_reg] = first ? c : d;
            g_r[out_reg + 1] = vec3(first ? 1.0 : 0.0);
        } else if (op == 7) {  // pattern
            vec3 p = a * b.x;
            vec4 w = textureLod(u_graph_patterns, vec3(p.xy, float(mode0 - 1)), g_lod + log2(max(abs(b.x), 1e-6)));
            g_r[out_reg] = clamp(w.x * c + w.y * d, 0.0, 1.0);
            g_r[out_reg + 1] = vec3(w.z);
)"  // split: MSVC limits one string literal to 16 KB
R"(        } else if (op == 8) {  // color ramp
            int first = u_graph_data + mode0, count = mode1 & 255, interpolation = mode1 >> 8;
            float t = a.x;
            vec4 s0 = graph_texel(first);
            vec4 sl = graph_texel(first + count - 1);
            vec3 color = s0.yzw;
            if (t >= sl.x) {
                color = sl.yzw;
            } else if (t > s0.x) {
                for (int k = 1; k < count; ++k) {
                    vec4 s = graph_texel(first + k);
                    if (t > s.x) continue;
                    vec4 p = graph_texel(first + k - 1);
                    float span = s.x - p.x;
                    float f = span > 0.0 ? (t - p.x) / span : 1.0;
                    if (interpolation == 1) f = 0.0;
                    if (interpolation == 2) f = f * f * (3.0 - 2.0 * f);
                    color = mix(p.yzw, s.yzw, f);
                    break;
                }
            }
            g_r[out_reg] = color;
        } else if (op == 9) {  // mix
            vec3 v = graph_blend(mode0, clamp(a.x, 0.0, 1.0), b, c);
            if (mode1 != 0) v = clamp(v, 0.0, 1.0);
            g_r[out_reg] = v;
        } else if (op == 10) {  // math
            vec3 v;
            if (mode0 == 100) v = vec3(dot(a, b));
            else if (mode0 == 101) v = cross(a, b);
            else if (mode0 == 102) v = vec3(length(a));
            else if (mode0 == 103) v = vec3(distance(a, b));
            else if (mode0 == 104) { float l = length(a); v = l > 0.0 ? a / l : vec3(0.0); }
            else v = vec3(math1(mode0, a.x, b.x, c.x), math1(mode0, a.y, b.y, c.y), math1(mode0, a.z, b.z, c.z));
            if (mode1 != 0) v = clamp(v, 0.0, 1.0);
            g_r[out_reg] = v;
        } else if (op == 11) {  // map range
            vec3 to_min = g_r[int(t1.y)], to_max = g_r[int(t1.z)];
            float steps = g_r[int(t1.w)].x;
            vec3 v;
            for (int k = 0; k < 3; ++k) {
                float span = c[k] - b[k];
                float f = span != 0.0 ? (a[k] - b[k]) / span : 0.0;
                if (mode0 == 1) f = steps > 0.0 ? floor(f * (steps + 1.0)) / steps : f;
                else if (mode0 == 2) { f = clamp(f, 0.0, 1.0); f = f * f * (3.0 - 2.0 * f); }
                else if (mode0 == 3) { f = clamp(f, 0.0, 1.0); f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0); }
                v[k] = to_min[k] + f * (to_max[k] - to_min[k]);
                if (mode1 != 0) v[k] = clamp(v[k], min(to_min[k], to_max[k]), max(to_min[k], to_max[k]));
            }
            g_r[out_reg] = v;
        } else if (op == 12) {  // separate
            g_r[out_reg] = vec3(a.x);
            g_r[out_reg + 1] = vec3(a.y);
            g_r[out_reg + 2] = vec3(a.z);
        } else if (op == 13) {  // combine
            g_r[out_reg] = vec3(a.x, b.x, c.x);
        } else if (op == 14) {  // hsv
            vec3 hsv = rgb_to_hsv(a);
            hsv.x += b.x - 0.5;
            hsv.y = clamp(hsv.y * c.x, 0.0, 1.0);
            hsv.z *= d.x;
            g_r[out_reg] = mix(a, hsv_to_rgb(hsv), clamp(g_r[int(t1.z)].x, 0.0, 1.0));
        } else if (op == 15) {  // invert
            g_r[out_reg] = mix(a, vec3(1.0) - a, clamp(b.x, 0.0, 1.0));
        } else if (op == 16) {  // mapping
            g_r[out_reg] = euler_degrees(c) * (a * d) + b;
        }
    }
}

)"  // split: MSVC limits one string literal to 16 KB
R"(struct GraphOut {
    vec3 base_color;
    float roughness, metallic;
    vec3 emission;
    float alpha, height;
};

void graph_inputs(vec3 coordinates, vec3 sized, vec3 world) {
    g_r[0] = coordinates;
    g_r[1] = sized;
    g_r[2] = world;
    g_r[3] = normalize(v_normal);
    g_r[4] = vec3(v_uv, 0.0);
}

GraphOut graph_outputs() {
    GraphOut o;
    o.base_color = u_graph_out0.x >= 0 ? g_r[u_graph_out0.x] : u_color;
    o.roughness = u_graph_out0.y >= 0 ? g_r[u_graph_out0.y].x : u_roughness;
    o.metallic = u_graph_out0.z >= 0 ? g_r[u_graph_out0.z].x : u_metallic;
    o.height = u_graph_out1.x >= 0 ? g_r[u_graph_out1.x].x : 1.0;
    o.emission = u_graph_out1.y >= 0 ? g_r[u_graph_out1.y] : vec3(1.0);
    o.alpha = u_graph_out1.z >= 0 ? g_r[u_graph_out1.z].x : 1.0;
    return o;
}

float graph_height(vec3 coordinates, vec3 sized, vec3 world) {
    graph_inputs(coordinates, sized, world);
    graph_run();
    return g_r[u_graph_out1.x].x;
}

// The node material at this pixel, and in `slope` the slope of its relief per world meter (as
// ops::shade_material_graph works them out).
GraphOut graph_shade(out vec3 slope) {
    slope = vec3(0.0);
    bool relief = u_graph_out1.x >= 0 && u_bump > 0.0;
    GraphOut o;
    if (u_graph_mode == 0) {
        vec3 p = turned(v_sized);
        float footprint = max(length(dFdx(v_sized)), length(dFdy(v_sized))) / u_graph_scale;
        g_lod = log2(max(footprint * 512.0, 1e-6));
        vec3 w = pattern_weights();
        GraphOut sum = GraphOut(vec3(0.0), 0.0, 0.0, vec3(0.0), 0.0, 0.0);
        for (int side = 0; side < 3; ++side) {
            if (w[side] <= 0.0) continue;
            vec2 uv;
            vec3 tu, tv;
            if (side == 0) { uv = p.zy; tu = vec3(0, 0, 1); tv = vec3(0, 1, 0); }
            else if (side == 1) { uv = p.xz; tu = vec3(1, 0, 0); tv = vec3(0, 0, 1); }
            else { uv = p.xy; tu = vec3(1, 0, 0); tv = vec3(0, 1, 0); }
            tu = turned(tu);
            tv = turned(tv);
            uv /= u_graph_scale;
            graph_inputs(vec3(uv, 0.0), v_sized, v_world);
            graph_run();
            GraphOut one = graph_outputs();
            sum.base_color += w[side] * one.base_color;
            sum.roughness += w[side] * one.roughness;
            sum.metallic += w[side] * one.metallic;
            sum.emission += w[side] * one.emission;
            sum.alpha += w[side] * one.alpha;
            sum.height += w[side] * one.height;
            if (relief) {
                const float e = 0.0015;
                float du = (graph_height(vec3(uv + vec2(e, 0.0), 0.0), v_sized, v_world) - graph_height(vec3(uv - vec2(e, 0.0), 0.0), v_sized, v_world)) / (2.0 * e);
                float dv = (graph_height(vec3(uv + vec2(0.0, e), 0.0), v_sized, v_world) - graph_height(vec3(uv - vec2(0.0, e), 0.0), v_sized, v_world)) / (2.0 * e);
                vec3 wu = mat3(u_model) * (tu / u_object_scale), wv = mat3(u_model) * (tv / u_object_scale);
                slope += w[side] * (u_bump / u_graph_scale) * (du * wu / dot(wu, wu) + dv * wv / dot(wv, wv));
            }
        }
        o = sum;
    } else {
        vec3 coordinates = u_graph_mode == 1 ? v_sized : u_graph_mode == 2 ? v_world : vec3(v_uv, 0.0);
        float footprint = max(length(dFdx(coordinates)), length(dFdy(coordinates)));
        g_lod = log2(max(footprint * 512.0, 1e-6));
        // The uv layout's directions on the surface, from how both run across the screen.
        vec3 dp1 = dFdx(v_world), dp2 = dFdy(v_world);
        vec2 duv1 = dFdx(v_uv), duv2 = dFdy(v_uv);
        graph_inputs(coordinates, v_sized, v_world);
        graph_run();
        o = graph_outputs();
        if (relief) {
            if (u_graph_mode == 3) {
                float det = duv1.x * duv2.y - duv2.x * duv1.y;
                if (abs(det) > 1e-12) {
                    vec3 along_u = (dp1 * duv2.y - dp2 * duv1.y) / det, along_v = (dp2 * duv1.x - dp1 * duv2.x) / det;
                    const float e = 0.0005;
                    float du = (graph_height(coordinates + vec3(e, 0, 0), v_sized, v_world) - graph_height(coordinates - vec3(e, 0, 0), v_sized, v_world)) / (2.0 * e);
                    float dv = (graph_height(coordinates + vec3(0, e, 0), v_sized, v_world) - graph_height(coordinates - vec3(0, e, 0), v_sized, v_world)) / (2.0 * e);
                    float lu = dot(along_u, along_u), lv = dot(along_v, along_v);
                    if (lu > 0.0 && lv > 0.0) slope = u_bump * (du * along_u / lu + dv * along_v / lv);
                }
            } else {
                float e = min(0.0005, 0.001 * u_graph_scale);  // ops::graph_relief_step
                vec3 grad;
                for (int axis = 0; axis < 3; ++axis) {
                    vec3 d = vec3(0.0);
                    d[axis] = e;
                    vec3 sp = v_sized, sm = v_sized, wp = v_world, wm = v_world;
                    if (u_graph_mode == 1) { sp += d; sm -= d; } else { wp += d; wm -= d; }
                    grad[axis] = (graph_height(coordinates + d, sp, wp) - graph_height(coordinates - d, sm, wm)) / (2.0 * e);
                }
                if (u_graph_mode == 1) {
                    mat3 to_world = mat3(u_model) * mat3(1.0 / u_object_scale.x, 0, 0, 0, 1.0 / u_object_scale.y, 0, 0, 0, 1.0 / u_object_scale.z);
                    grad = transpose(inverse(to_world)) * grad;
                }
                slope = u_bump * grad;
                // Fine relief (a 3D print's layers) fades where a pixel covers more than its steps, or it would shimmer.
                // It is softer than in renders, where light comes from more sides and evens it out.
                if (e < 0.0005) slope *= 0.4 * (1.0 - smoothstep(3.0, 9.0, footprint / e));
            }
        }
    }
    o.base_color = clamp(o.base_color, 0.0, 1.0);
    o.roughness = clamp(o.roughness, 0.0, 1.0);
    o.metallic = clamp(o.metallic, 0.0, 1.0);
    o.emission = max(o.emission, vec3(0.0));
    o.alpha = clamp(o.alpha, 0.0, 1.0);
    if (any(isnan(slope)) || any(isinf(slope))) slope = vec3(0.0);
    return o;
}
)";

}  // namespace shapeword::detail

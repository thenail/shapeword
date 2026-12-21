#include "shapeword/ops/text.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <manifold/cross_section.h>
#include <manifold/manifold.h>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include "rounded_extrude.hpp"
#include "shapeword/ops/mesh_tools.hpp"

namespace shapeword::ops {
namespace {

constexpr std::size_t kMaxCharacters = 2000;

// Decodes UTF-8, turning malformed bytes into U+FFFD.
std::vector<char32_t> decode_utf8(const std::string& text) {
    std::vector<char32_t> out;
    std::size_t i = 0;
    while (i < text.size()) {
        const auto byte = static_cast<unsigned char>(text[i]);
        int extra = 0;
        char32_t cp = 0;
        if (byte < 0x80) {
            cp = byte;
        } else if ((byte & 0xE0) == 0xC0) {
            cp = byte & 0x1Fu;
            extra = 1;
        } else if ((byte & 0xF0) == 0xE0) {
            cp = byte & 0x0Fu;
            extra = 2;
        } else if ((byte & 0xF8) == 0xF0) {
            cp = byte & 0x07u;
            extra = 3;
        } else {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        bool ok = i + static_cast<std::size_t>(extra) < text.size();
        for (int k = 1; ok && k <= extra; ++k) {
            const auto next = static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]);
            if ((next & 0xC0) != 0x80) {
                ok = false;
            } else {
                cp = (cp << 6) | (next & 0x3Fu);
            }
        }
        if (!ok) {
            out.push_back(0xFFFD);
            ++i;
            continue;
        }
        out.push_back(cp);
        i += static_cast<std::size_t>(extra) + 1;
    }
    return out;
}

std::string encode_utf8(char32_t cp) {
    std::string s;
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return s;
}

// Number of straight pieces for a curve of roughly `length` meters.
int curve_steps(float length, float size) {
    return std::clamp(static_cast<int>(length / (size * 0.02f)) + 2, 2, 16);
}

// Appends the outline of one glyph, in meters, with its origin at `origin`.
void add_glyph(const stbtt_fontinfo& font, int glyph, float scale, float size, glm::vec2 origin,
               manifold::Polygons& contours) {
    stbtt_vertex* vertices = nullptr;
    const int count = stbtt_GetGlyphShape(&font, glyph, &vertices);
    manifold::SimplePolygon contour;
    glm::vec2 pen(0.0f);
    const auto at = [&](float x, float y) { return origin + glm::vec2(x, y) * scale; };
    const auto push = [&contour](glm::vec2 p) {
        if (!contour.empty() && contour.back().x == p.x && contour.back().y == p.y) return;
        contour.push_back({p.x, p.y});
    };
    const auto finish = [&] {
        if (contour.size() >= 3) contours.push_back(std::move(contour));
        contour.clear();
    };
    for (int i = 0; i < count; ++i) {
        const stbtt_vertex& v = vertices[i];
        const glm::vec2 to = at(v.x, v.y);
        switch (v.type) {
            case STBTT_vmove:
                finish();
                push(to);
                break;
            case STBTT_vline:
                push(to);
                break;
            case STBTT_vcurve: {
                const glm::vec2 c = at(v.cx, v.cy);
                const int steps = curve_steps(glm::distance(pen, c) + glm::distance(c, to), size);
                for (int s = 1; s <= steps; ++s) {
                    const float t = static_cast<float>(s) / static_cast<float>(steps);
                    push((1 - t) * (1 - t) * pen + 2 * (1 - t) * t * c + t * t * to);
                }
                break;
            }
            case STBTT_vcubic: {
                const glm::vec2 c0 = at(v.cx, v.cy), c1 = at(v.cx1, v.cy1);
                const int steps =
                    curve_steps(glm::distance(pen, c0) + glm::distance(c0, c1) + glm::distance(c1, to), size);
                for (int s = 1; s <= steps; ++s) {
                    const float t = static_cast<float>(s) / static_cast<float>(steps), u = 1 - t;
                    push(u * u * u * pen + 3 * u * u * t * c0 + 3 * u * t * t * c1 + t * t * t * to);
                }
                break;
            }
            default:
                break;
        }
        pen = to;
    }
    finish();
    stbtt_FreeShape(&font, vertices);
}

}  // namespace

TextResult make_text(std::span<const std::uint8_t> font_file, int face, const TextOptions& options) {
    if (!(options.size > 0.0f) || options.size > 1000.0f) throw std::invalid_argument("'size' must be between 0 and 1000 meters");
    if (!(options.depth >= 0.0001f) || options.depth > 1000.0f) {
        throw std::invalid_argument("'depth' must be between 0.0001 and 1000 meters");
    }
    if (!(options.line_spacing > 0.0f) || options.line_spacing > 10.0f) throw std::invalid_argument("'line_spacing' must be between 0 and 10");
    if (!(options.bevel >= 0.0f) || options.bevel > 1000.0f) throw std::invalid_argument("'bevel' must be between 0 and 1000 meters");
    if (options.bevel_segments < 1 || options.bevel_segments > 16) throw std::invalid_argument("'bevel_segments' must be between 1 and 16");
    if (!(options.letter_spacing > -1.0f) || options.letter_spacing > 10.0f) {
        throw std::invalid_argument("'letter_spacing' must be between -1 and 10");
    }
    const std::vector<char32_t> characters = decode_utf8(options.text);
    if (characters.size() > kMaxCharacters) throw std::invalid_argument("'text' is longer than 2000 characters");

    if (font_file.size() < 12) throw std::invalid_argument("the font file is not a font");
    const int offset = stbtt_GetFontOffsetForIndex(font_file.data(), face);
    stbtt_fontinfo font{};
    if (offset < 0 || static_cast<std::size_t>(offset) >= font_file.size() || !stbtt_InitFont(&font, font_file.data(), offset)) {
        throw std::invalid_argument("the font file could not be read");
    }

    const float scale = stbtt_ScaleForMappingEmToPixels(&font, options.size);
    int ascent = 0, descent = 0, line_gap = 0;
    stbtt_GetFontVMetrics(&font, &ascent, &descent, &line_gap);
    const float line_height = static_cast<float>(ascent - descent + line_gap) * scale * options.line_spacing;
    const float extra_advance = options.letter_spacing * options.size;

    TextResult result;
    manifold::Polygons contours;
    float baseline = 0.0f;
    std::size_t line_start = 0;  // first contour of the current line
    float pen = 0.0f;
    float width = 0.0f;  // up to the end of the last letter: trailing spaces do not count
    int previous = 0;
    const auto end_line = [&] {
        const float shift = options.align == TextAlign::Left ? 0.0f : (options.align == TextAlign::Center ? -width * 0.5f : -width);
        for (std::size_t c = line_start; c < contours.size(); ++c) {
            for (auto& p : contours[c]) p.x += shift;
        }
        line_start = contours.size();
        pen = 0.0f;
        width = 0.0f;
        previous = 0;
        baseline -= line_height;
    };
    for (char32_t cp : characters) {
        if (cp == U'\n') {
            end_line();
            continue;
        }
        if (cp == U'\r') continue;
        const int repeat = cp == U'\t' ? 4 : 1;
        if (cp == U'\t') cp = U' ';
        const int glyph = stbtt_FindGlyphIndex(&font, static_cast<int>(cp));
        if (glyph == 0) {
            const std::string missing = encode_utf8(cp);
            if (std::find(result.missing.begin(), result.missing.end(), missing) == result.missing.end()) {
                result.missing.push_back(missing);
            }
            continue;
        }
        for (int r = 0; r < repeat; ++r) {
            if (previous != 0) pen += static_cast<float>(stbtt_GetGlyphKernAdvance(&font, previous, glyph)) * scale;
            add_glyph(font, glyph, scale, options.size, glm::vec2(pen, baseline), contours);
            int advance = 0, bearing = 0;
            stbtt_GetGlyphHMetrics(&font, glyph, &advance, &bearing);
            pen += static_cast<float>(advance) * scale + extra_advance;
            if (cp != U' ') width = pen - extra_advance;
            previous = glyph;
        }
    }
    end_line();

    // NonZero merges overlapping contours and keeps counters (the holes in o, a, e) open, whichever
    // way round the font winds its outlines.
    const manifold::CrossSection section(contours, manifold::CrossSection::FillRule::NonZero);
    if (section.IsEmpty()) throw std::invalid_argument("the text has no visible letters in this font");
    if (options.bevel > 0.0f) {
        detail::RoundedExtrusion rounded = detail::rounded_extrude(section, options.depth, options.bevel, options.bevel_segments, 35.0f);
        result.mesh = std::move(rounded.mesh);
        result.bevel = rounded.bevel;
        const manifold::Rect box = section.Bounds();
        float shift = 0.0f;
        switch (options.vertical_align) {
            case TextVerticalAlign::Baseline: break;
            case TextVerticalAlign::Bottom: shift = static_cast<float>(-box.min.y); break;
            case TextVerticalAlign::Center: shift = static_cast<float>(-box.Center().y); break;
            case TextVerticalAlign::Top: shift = static_cast<float>(-box.max.y); break;
        }
        for (glm::vec3& p : result.mesh.positions) p.y += shift;
        return result;
    }
    const manifold::MeshGL out = manifold::Manifold::Extrude(section.ToPolygons(), options.depth).GetMeshGL();
    if (out.NumTri() == 0) throw std::invalid_argument("the text has no visible letters in this font");

    SharedVertexMesh solid;
    const std::size_t stride = out.numProp;
    Bounds bounds;
    for (std::size_t v = 0; v < out.NumVert(); ++v) {
        solid.positions.emplace_back(out.vertProperties[v * stride], out.vertProperties[v * stride + 1],
                                     out.vertProperties[v * stride + 2]);
        bounds.expand(solid.positions.back());
    }
    solid.indices = out.triVerts;

    float shift_y = 0.0f;
    switch (options.vertical_align) {
        case TextVerticalAlign::Baseline: break;
        case TextVerticalAlign::Bottom: shift_y = -bounds.min.y; break;
        case TextVerticalAlign::Center: shift_y = -bounds.center().y; break;
        case TextVerticalAlign::Top: shift_y = -bounds.max.y; break;
    }
    for (glm::vec3& p : solid.positions) p.y += shift_y;

    result.mesh = with_auto_smooth_normals(solid, 35.0f);
    return result;
}

}  // namespace shapeword::ops

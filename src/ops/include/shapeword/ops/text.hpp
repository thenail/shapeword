#pragma once

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "shapeword/core/mesh.hpp"

namespace shapeword::ops {

enum class TextAlign { Left, Center, Right };
enum class TextVerticalAlign { Baseline, Bottom, Center, Top };

struct TextOptions {
    std::string text;              // UTF-8; '\n' starts a new line
    float size = 1.0f;             // em size in meters (capital letters are about 0.7 of it)
    float depth = 0.1f;            // extrusion along +Z in meters
    TextAlign align = TextAlign::Center;
    TextVerticalAlign vertical_align = TextVerticalAlign::Baseline;
    float line_spacing = 1.0f;     // multiple of the font's normal line height
    float letter_spacing = 0.0f;   // extra space between letters, in multiples of the size
};

struct TextResult {
    Mesh mesh;
    std::vector<std::string> missing;  // characters the font has no glyph for (left out)
};

// Solid text from a TrueType or OpenType font file (`face` selects one font in a .ttc collection).
// The text lies in the XY plane reading along +X with +Y up, extruded from z = 0 to `depth`; x = 0
// is the left edge, center or right edge of the lines depending on `align`. Overlapping glyph
// contours are merged. Only use installed fonts: the font parser is not hardened against hostile
// files. Throws std::invalid_argument for bad options, an unreadable font, or text with no visible
// letters.
TextResult make_text(std::span<const std::uint8_t> font_file, int face, const TextOptions& options);

}  // namespace shapeword::ops

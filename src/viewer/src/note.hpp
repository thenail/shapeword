#pragma once

// A few lines of text in the window's lower left corner, over the picture.

#include <cstdint>
#include <string>
#include <vector>

#include "gl.hpp"

namespace shapeword::detail {

struct NoteImage {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;  // top row first
};

// Light text on a dark, see-through panel, in the system's plain font, `pixels` high. Lines wider than
// `most_width` end in an ellipsis. Empty without a font or lines.
NoteImage draw_note(const std::vector<std::string>& lines, float pixels, int most_width);

// Needs a current OpenGL 3.3 context for its whole lifetime.
class Note {
public:
    Note() = default;
    ~Note();
    Note(const Note&) = delete;
    Note& operator=(const Note&) = delete;

    void set(std::vector<std::string> lines);
    // Into the bound framebuffer. `scale`: the framebuffer's pixels per point of the screen.
    void draw(int width, int height, float scale);

private:
    std::vector<std::string> lines_;
    bool changed_ = false;
    float drawn_scale_ = 0.0f;
    int drawn_width_ = 0;
    int width_ = 0;
    int height_ = 0;
    gl::GLuint texture_ = 0;
    gl::GLuint program_ = 0;
    gl::GLuint vao_ = 0;
};

}  // namespace shapeword::detail

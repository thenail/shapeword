#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

namespace shapeword::io {

// Writes an endlessly looping animated GIF frame by frame, so long animations never sit in memory.
// Colors use one fixed palette with ordered dithering, which stays still from frame to frame (no
// shimmering). Frames larger than `max_side` pixels are shrunk by a whole factor. The file is written
// next to `path` and moved into place by finish(), so a failed render leaves no half-written file.
class GifWriter {
public:
    GifWriter(const std::filesystem::path& path, int width, int height, double fps, int max_side = 800);
    ~GifWriter();
    GifWriter(const GifWriter&) = delete;
    GifWriter& operator=(const GifWriter&) = delete;

    // 8-bit sRGB pixels, top row first, at the size given to the constructor.
    void add_frame(const std::uint8_t* rgb);
    void finish();

    int width() const { return out_width_; }
    int height() const { return out_height_; }

private:
    std::filesystem::path path_, temporary_;
    std::ofstream file_;
    int width_, height_, factor_, out_width_, out_height_, delay_;
    bool finished_ = false;
};

// One frame's palette indices as LZW-compressed GIF image data (sub-blocks and terminator included,
// after the minimum code size byte). Exposed for tests.
std::vector<std::uint8_t> gif_lzw(const std::vector<std::uint8_t>& indices);

}  // namespace shapeword::io

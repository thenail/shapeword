#pragma once

// Helpers for commands that turn an animation into frames: render_image's frames and capture_view's
// quick previews.

#include <cstdint>
#include <filesystem>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

struct FrameRange {
    int first = 0;
    int last = 0;
    float fps = 24.0f;
    int count() const { return last - first + 1; }
    float time(int k) const { return static_cast<float>(first + k) / fps; }  // of the k-th frame of the range
};

constexpr int kMaxFrames = 1000;  // in one call

// frame_start (default 0), frame_end (default: the last frame of the animation) and fps (default 24)
// from a command's arguments. Throws std::invalid_argument.
FrameRange frame_range(const Scene& scene, const nlohmann::json& args);

// "walk_####.png" gives "walk.gif" with extension ".gif": the frame number and the separator before
// it are dropped. A name without # just takes the extension.
std::filesystem::path movie_path(const std::filesystem::path& pattern, const char* extension);

// Which of `count` frames a contact sheet shows: up to 16, evenly spread, always the first and last.
std::vector<int> sheet_frames(int count);

// Small copies of the frames (8-bit RGB, each width x height) side by side, in rows, so a sequence can
// be checked at a glance.
std::vector<std::uint8_t> contact_sheet(const std::vector<std::vector<std::uint8_t>>& frames, int width, int height, int& out_w, int& out_h);

// An image made `factor` times smaller by averaging.
std::vector<std::uint8_t> shrink_rgb(const std::vector<std::uint8_t>& rgb, int width, int height, int factor, int& out_w, int& out_h);

}  // namespace shapeword

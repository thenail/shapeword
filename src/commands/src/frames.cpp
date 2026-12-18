#include "shapeword/commands/frames.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "args.hpp"

namespace shapeword {

namespace {

int integer_in(const nlohmann::json& args, const char* key, int fallback, int low, int high) {
    const int value = detail::optional_integer(args, key).value_or(fallback);
    if (value < low || value > high) {
        throw std::invalid_argument(std::string("'") + key + "' must be between " + std::to_string(low) + " and " + std::to_string(high));
    }
    return value;
}

}  // namespace

FrameRange frame_range(const Scene& scene, const nlohmann::json& args) {
    using detail::optional_number;
    FrameRange range;
    range.fps = optional_number(args, "fps").value_or(24.0f);
    if (!(range.fps >= 1.0f && range.fps <= 240.0f)) throw std::invalid_argument("'fps' must be between 1 and 240");
    range.first = integer_in(args, "frame_start", 0, 0, 1000000);
    if (args.contains("frame_end")) {
        range.last = integer_in(args, "frame_end", 0, 0, 1000000);
    } else {
        const float end = scene.animation_end();
        if (!(end > 0.0f)) throw std::invalid_argument("the scene has no animation to run to: give 'frame_end'");
        range.last = std::max(range.first, static_cast<int>(std::ceil(end * range.fps - 1e-3f)));
    }
    if (range.last < range.first) throw std::invalid_argument("'frame_end' must not be before 'frame_start'");
    if (range.count() > kMaxFrames) {
        throw std::invalid_argument("at most 1000 frames at a time (frames " + std::to_string(range.first) + " to " + std::to_string(range.last) +
                                    " are " + std::to_string(range.count()) + ")");
    }
    if (static_cast<float>(range.last) / range.fps > 3600.0f) throw std::invalid_argument("the last frame is more than an hour into the animation");
    return range;
}

std::filesystem::path movie_path(const std::filesystem::path& pattern, const char* extension) {
    const std::u8string text = pattern.filename().u8string();
    std::string name(text.begin(), text.end());
    const std::size_t dot = name.rfind('.');
    if (dot != std::string::npos) name.erase(dot);
    name.erase(std::remove(name.begin(), name.end(), '#'), name.end());
    while (!name.empty() && (name.back() == '_' || name.back() == '-' || name.back() == '.' || name.back() == ' ')) name.pop_back();
    if (name.empty()) name = "animation";
    name += extension;
    return pattern.parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end()));
}

std::vector<int> sheet_frames(int count) {
    const int shown = std::min(count, 16);
    std::vector<int> frames;
    for (int slot = 0; slot < shown; ++slot) {
        frames.push_back(shown == 1 ? 0 : static_cast<int>(std::lround(static_cast<double>(slot) * (count - 1) / (shown - 1))));
    }
    return frames;
}

std::vector<std::uint8_t> shrink_rgb(const std::vector<std::uint8_t>& rgb, int width, int height, int factor, int& out_w, int& out_h) {
    out_w = width / factor;
    out_h = height / factor;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 3);
    for (int y = 0; y < out_h; ++y) {
        for (int x = 0; x < out_w; ++x) {
            for (int c = 0; c < 3; ++c) {
                int total = 0;
                for (int dy = 0; dy < factor; ++dy) {
                    for (int dx = 0; dx < factor; ++dx) {
                        total += rgb[((static_cast<std::size_t>(y * factor + dy) * static_cast<std::size_t>(width)) +
                                      static_cast<std::size_t>(x * factor + dx)) * 3 + static_cast<std::size_t>(c)];
                    }
                }
                out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(out_w) + static_cast<std::size_t>(x)) * 3 +
                    static_cast<std::size_t>(c)] = static_cast<std::uint8_t>((total + factor * factor / 2) / (factor * factor));
            }
        }
    }
    return out;
}

std::vector<std::uint8_t> contact_sheet(const std::vector<std::vector<std::uint8_t>>& frames, int width, int height, int& out_w, int& out_h) {
    const int columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(frames.size()))));
    const int rows = (static_cast<int>(frames.size()) + columns - 1) / columns;
    int factor = 1;
    while (width / factor > 384 || height / factor > 384) ++factor;
    const int tw = width / factor, th = height / factor, gap = 4;
    out_w = columns * tw + (columns - 1) * gap;
    out_h = rows * th + (rows - 1) * gap;
    std::vector<std::uint8_t> sheet(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 3, 255);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        int w = 0, h = 0;
        const std::vector<std::uint8_t> small = shrink_rgb(frames[i], width, height, factor, w, h);
        const int ox = static_cast<int>(i) % columns * (tw + gap), oy = static_cast<int>(i) / columns * (th + gap);
        for (int y = 0; y < std::min(h, th); ++y) {
            for (int x = 0; x < std::min(w, tw); ++x) {
                for (int c = 0; c < 3; ++c) {
                    sheet[(static_cast<std::size_t>(oy + y) * static_cast<std::size_t>(out_w) + static_cast<std::size_t>(ox + x)) * 3 + static_cast<std::size_t>(c)] =
                        small[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 3 + static_cast<std::size_t>(c)];
                }
            }
        }
    }
    return sheet;
}

}  // namespace shapeword

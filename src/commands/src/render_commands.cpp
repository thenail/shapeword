#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "args.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/io/gif.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

namespace shapeword::detail {
namespace {

constexpr int kMaxReturnedSide = 2048;  // larger renders are saved to a file and returned smaller
constexpr int kMaxSide = 4096;

// What to say when a render stopped short of its samples: how long all of them would take, and what to do.
std::string out_of_time_warning(int done, int asked, double seconds, double max_seconds, bool frames) {
    const double per_sample = seconds / std::max(done, 1);
    const long needed = std::lround(std::ceil(per_sample * asked / 10.0) * 10.0);  // rounded up to 10 s
    std::string text = std::string(frames ? "some frames stopped" : "stopped") + " after " + std::to_string(done) + " of " +
                       std::to_string(asked) + " samples to stay within max_seconds (" + std::to_string(std::lround(max_seconds)) + " s)";
    text += frames ? ": each frame would need about " : ": all of them would take about ";
    text += std::to_string(needed) + " s. ";
    if (done * 2 >= asked) {
        text += "The denoised image is usually fine at this count. ";
    } else {
        text += "So few samples may leave soft blotches on walls and in shadows. ";
    }
    if (needed <= 600) {
        text += "For all of them raise max_seconds to about " + std::to_string(needed) + ", or render a smaller image.";
    } else {
        text += "That is over the 600 s limit: render a smaller image or ask for fewer samples.";
    }
    return text;
}

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

int integer_in(const json& args, const char* key, int fallback, int low, int high) {
    const int value = optional_integer(args, key).value_or(fallback);
    if (value < low || value > high) {
        throw std::invalid_argument(std::string("'") + key + "' must be between " + std::to_string(low) + " and " + std::to_string(high));
    }
    return value;
}

// Averages blocks of factor x factor pixels.
std::vector<std::uint8_t> shrink(const std::vector<std::uint8_t>& rgb, int width, int height, int factor, int& out_w, int& out_h) {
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

void write_png(const std::filesystem::path& path, const render::RenderResult& image) {
    const std::vector<std::uint8_t> png = io::encode_png_rgb(image.width, image.height, image.rgb.data());
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!out) throw std::runtime_error("could not write '" + utf8(path) + "'");
}

// "walk_####.png" with frame 12 gives "walk_0012.png"; a name without # gets "_####" added.
std::filesystem::path frame_path(const std::filesystem::path& pattern, int frame) {
    std::string name = utf8(pattern.filename());
    std::size_t first = name.find('#');
    if (first == std::string::npos) {
        const std::size_t dot = name.rfind('.');
        name.insert(dot, "_####");
        first = dot + 1;
    }
    std::size_t count = 0;
    while (first + count < name.size() && name[first + count] == '#') ++count;
    std::string number = std::to_string(frame);
    if (number.size() < count) number.insert(0, count - number.size(), '0');
    name.replace(first, count, number);
    return pattern.parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end()));
}

// "walk_####.png" gives "walk.gif": the frame number and the separator before it are dropped.
std::filesystem::path gif_path(const std::filesystem::path& pattern) {
    std::string name = utf8(pattern.filename());
    const std::size_t dot = name.rfind('.');
    if (dot != std::string::npos) name.erase(dot);
    name.erase(std::remove(name.begin(), name.end(), '#'), name.end());
    while (!name.empty() && (name.back() == '_' || name.back() == '-' || name.back() == '.' || name.back() == ' ')) name.pop_back();
    if (name.empty()) name = "animation";
    name += ".gif";
    return pattern.parent_path() / std::filesystem::path(std::u8string(name.begin(), name.end()));
}

// Small copies of the frames side by side, in rows, so a sequence can be checked at a glance.
std::vector<std::uint8_t> contact_sheet(const std::vector<render::RenderResult>& frames, int& out_w, int& out_h) {
    const int columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(frames.size()))));
    const int rows = (static_cast<int>(frames.size()) + columns - 1) / columns;
    int factor = 1;
    while (frames[0].width / factor > 384 || frames[0].height / factor > 384) ++factor;
    const int tw = frames[0].width / factor, th = frames[0].height / factor, gap = 4;
    out_w = columns * tw + (columns - 1) * gap;
    out_h = rows * th + (rows - 1) * gap;
    std::vector<std::uint8_t> sheet(static_cast<std::size_t>(out_w) * static_cast<std::size_t>(out_h) * 3, 255);
    for (std::size_t i = 0; i < frames.size(); ++i) {
        int w = 0, h = 0;
        const std::vector<std::uint8_t> small = shrink(frames[i].rgb, frames[i].width, frames[i].height, factor, w, h);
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

constexpr int kMaxFrames = 1000;
constexpr int kSheetFrames = 16;  // frames shown in the returned contact sheet

}  // namespace

void register_render_commands(CommandProcessor& processor) {
    CommandSpec c;
    c.name = "render_image";
    c.description =
        "Render a final, photographic image through a camera by path tracing: soft shadows from the sun and "
        "every lamp, light bouncing between surfaces (color bleeding, lit shadows), real reflections "
        "of other objects, glowing materials that light their surroundings, and glass that bends light and "
        "casts tinted, lighter shadows. The remaining grain is filtered away (denoise, on by default) while "
        "edges and textures stay sharp. Slower than capture_view (seconds to minutes); use capture_view while building and render_image for the result. Uses the active camera "
        "unless 'camera' names one. The camera's fstop and focus (set_camera) blur what is out of focus. Give "
        "'path' to also save a PNG; renders larger than 2048 pixels must be saved and come back shrunk. "
        "Animation: frame_start and frame_end (with fps, default 24) render every frame to numbered PNG files "
        "('path' such as \"renders/walk_####.png\", # marking the frame number) and return a contact sheet "
        "of up to 16 of them; each frame takes up to max_seconds, so lower samples or size for long sequences.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "camera": {"type": "string", "description": "Camera to render through. Default: the active camera."},
            "width": {"type": "integer", "minimum": 16, "maximum": 4096, "description": "Image width in pixels. Default 1024."},
            "height": {"type": "integer", "minimum": 16, "maximum": 4096, "description": "Image height in pixels. Default 768."},
            "samples": {"type": "integer", "minimum": 1, "maximum": 4096, "description": "Samples per pixel at most: 16 for a quick look, 64 (default) for a good image, 256+ for a clean final one. Smooth parts of the picture (walls, sky) stop early, so the time goes where the noise is."},
            "max_seconds": {"type": "number", "minimum": 1, "maximum": 600, "description": "Stop early, with fewer samples, after this long. Default 60."},
            "time": {"type": "number", "minimum": 0, "description": "Seconds into the animation. Default: the scene's time."},
            "denoise": {"type": "boolean", "description": "Smooth away the remaining noise, keeping edges. Default true; turn off to see the raw samples."},
            "path": {"type": "string", "description": "Also save the image here, as a .png file. With frames: the file name pattern, # marking the frame number (\"walk_####.png\"); without #, \"_####\" is added before .png."},
            "frame_start": {"type": "integer", "minimum": 0, "description": "Render an animation from this frame (time = frame / fps). Needs frame_end and path."},
            "frame_end": {"type": "integer", "minimum": 0, "description": "The last frame to render, inclusive. At most 1000 frames at a time."},
            "fps": {"type": "number", "minimum": 1, "maximum": 240, "description": "Frames per second of the animation. Default 24."},
            "overwrite": {"type": "boolean", "description": "Replace existing files at 'path'. Default false."},
            "gif": {"type": "boolean", "description": "Frames: also save the animation as one looping GIF next to them (\"renders/walk_####.png\" gives \"renders/walk.gif\"), at most 800 pixels wide, to watch or share it. Default false."}
        },
        "additionalProperties": false
    })");
    c.read_only = true;
    c.run = [&processor](Scene& scene, const json& args) {
        render::RenderSettings settings;
        if (auto name = optional_string(args, "camera")) {
            const Object& camera = require_object(scene, *name);
            if (camera.type != ObjectType::Camera) throw std::invalid_argument("'" + *name + "' is not a camera");
            settings.camera = camera.id;
        } else if (scene.active_camera() == nullptr) {
            throw std::invalid_argument("the scene has no camera; add one with create_camera (aim it with look_at)");
        }
        settings.width = integer_in(args, "width", 1024, 16, kMaxSide);
        settings.height = integer_in(args, "height", 768, 16, kMaxSide);
        settings.samples = integer_in(args, "samples", 64, 1, 4096);
        settings.max_seconds = optional_number(args, "max_seconds").value_or(60.0f);
        if (!(settings.max_seconds >= 1.0 && settings.max_seconds <= 600.0)) throw std::invalid_argument("'max_seconds' must be between 1 and 600");
        settings.time = optional_number(args, "time").value_or(scene.time());
        if (args.contains("denoise")) {
            if (!args.at("denoise").is_boolean()) throw std::invalid_argument("'denoise' must be true or false");
            settings.denoise = args.at("denoise").get<bool>();
        }
        if (!(settings.time >= 0.0f && settings.time <= 3600.0f)) throw std::invalid_argument("'time' must be between 0 and 3600 seconds");

        std::filesystem::path path;
        if (auto text = optional_string(args, "path")) {
            if (text->empty()) throw std::invalid_argument("'path' must not be empty");
            path = std::filesystem::path(std::u8string(text->begin(), text->end()));
            std::string extension = utf8(path.extension());
            for (char& ch : extension) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            if (extension != ".png") throw std::invalid_argument("'path' must end in .png");
            if (path.is_relative()) path = processor.export_directory() / path;
            path = path.lexically_normal();
            bool overwrite = false;
            if (args.contains("overwrite")) {
                if (!args.at("overwrite").is_boolean()) throw std::invalid_argument("'overwrite' must be true or false");
                overwrite = args.at("overwrite").get<bool>();
            }
            std::error_code error;
            if (!overwrite && std::filesystem::exists(path, error)) {
                throw std::invalid_argument("'" + utf8(path) + "' already exists; pass overwrite: true to replace it");
            }
            if (!std::filesystem::is_directory(path.parent_path(), error)) {
                throw std::invalid_argument("the folder '" + utf8(path.parent_path()) + "' does not exist");
            }
        } else if (settings.width > kMaxReturnedSide || settings.height > kMaxReturnedSide) {
            throw std::invalid_argument("renders larger than 2048 pixels must be saved: give a 'path' ending in .png");
        }

        const bool sequence = args.contains("frame_start") || args.contains("frame_end");
        if (sequence) {
            if (!args.contains("frame_start") || !args.contains("frame_end")) throw std::invalid_argument("give both 'frame_start' and 'frame_end'");
            if (path.empty()) throw std::invalid_argument("rendering frames needs a 'path' for the files, such as \"frames/shot_####.png\"");
            if (args.contains("time")) throw std::invalid_argument("give either 'time' or frames, not both");
            const int first = integer_in(args, "frame_start", 0, 0, 1000000);
            const int last = integer_in(args, "frame_end", 0, 0, 1000000);
            if (last < first) throw std::invalid_argument("'frame_end' must not be before 'frame_start'");
            if (last - first + 1 > kMaxFrames) throw std::invalid_argument("render at most 1000 frames at a time");
            const float fps = optional_number(args, "fps").value_or(24.0f);
            if (!(fps >= 1.0f && fps <= 240.0f)) throw std::invalid_argument("'fps' must be between 1 and 240");
            if (static_cast<float>(last) / fps > 3600.0f) throw std::invalid_argument("the last frame is more than an hour into the animation");
            bool overwrite = args.contains("overwrite") && args.at("overwrite").get<bool>();
            std::vector<std::filesystem::path> paths;
            std::error_code error;
            for (int frame = first; frame <= last; ++frame) {
                paths.push_back(frame_path(path, frame));
                if (!overwrite && std::filesystem::exists(paths.back(), error)) {
                    throw std::invalid_argument("'" + utf8(paths.back()) + "' already exists; pass overwrite: true to replace the frames");
                }
            }
            std::unique_ptr<io::GifWriter> gif;
            std::filesystem::path gif_file;
            if (args.contains("gif")) {
                if (!args.at("gif").is_boolean()) throw std::invalid_argument("'gif' must be true or false");
                if (args.at("gif").get<bool>()) {
                    gif_file = gif_path(path);
                    if (!overwrite && std::filesystem::exists(gif_file, error)) {
                        throw std::invalid_argument("'" + utf8(gif_file) + "' already exists; pass overwrite: true to replace it");
                    }
                }
            }
            ops::evaluate_modifiers(scene);
            if (!gif_file.empty()) gif = std::make_unique<io::GifWriter>(gif_file, settings.width, settings.height, fps);
            const int count = last - first + 1;
            const int shown = std::min(count, kSheetFrames);
            std::vector<render::RenderResult> sheet_frames;
            json files = json::array();
            double seconds = 0.0;
            int fewest_samples = settings.samples;
            for (int k = 0; k < count; ++k) {
                settings.time = static_cast<float>(first + k) / fps;
                render::RenderResult image = render::render(scene, settings);
                write_png(paths[static_cast<std::size_t>(k)], image);
                if (gif) gif->add_frame(image.rgb.data());
                seconds += image.seconds;
                if (image.out_of_time) fewest_samples = std::min(fewest_samples, image.samples);
                if (count <= 24 || k == 0 || k == count - 1) files.push_back(utf8(paths[static_cast<std::size_t>(k)]));
                // Evenly spread frames for the sheet, always the first and the last.
                const int slot = static_cast<int>(sheet_frames.size());
                if (slot < shown && (shown == 1 ? k == 0 : k == static_cast<int>(std::lround(static_cast<double>(slot) * (count - 1) / (shown - 1))))) {
                    sheet_frames.push_back(std::move(image));
                }
            }
            json result = {{"camera", settings.camera ? scene.find(*settings.camera)->name : scene.active_camera()->name},
                           {"frames", count},
                           {"frame_start", first},
                           {"frame_end", last},
                           {"fps", fps},
                           {"width", settings.width},
                           {"height", settings.height},
                           {"seconds", std::round(seconds * 10.0) / 10.0},
                           {"files", files}};
            if (gif) {
                gif->finish();
                result["gif"] = {{"file", utf8(gif_file)}, {"width", gif->width()}, {"height", gif->height()}};
            }
            if (count > 24) result["files_note"] = "showing the first and last of " + std::to_string(count) + " files";
            if (fewest_samples < settings.samples) {
                result["warnings"] = json::array({out_of_time_warning(fewest_samples, settings.samples, settings.max_seconds,
                                                                      settings.max_seconds, true)});
            }
            int w = 0, h = 0;
            const std::vector<std::uint8_t> sheet = contact_sheet(sheet_frames, w, h);
            json shown_frames = json::array();
            for (int slot = 0; slot < shown; ++slot) {
                shown_frames.push_back(first + (shown == 1 ? 0 : static_cast<int>(std::lround(static_cast<double>(slot) * (count - 1) / (shown - 1)))));
            }
            result["contact_sheet"] = {{"frames", shown_frames}, {"layout", "left to right, top to bottom"}};
            CommandResult command = CommandResult::success(result);
            command.images.push_back({"image/png", io::encode_png_rgb(w, h, sheet.data())});
            return command;
        }

        if (args.contains("gif") && args.at("gif") == true) throw std::invalid_argument("'gif' needs frames: give frame_start and frame_end");
        ops::evaluate_modifiers(scene);
        const render::RenderResult image = render::render(scene, settings);
        json result = {{"camera", settings.camera ? scene.find(*settings.camera)->name : scene.active_camera()->name},
                       {"width", image.width},
                       {"height", image.height},
                       {"samples", image.samples},
                       {"average_samples", std::round(image.average_samples * 10.0) / 10.0},
                       {"denoised", image.denoised},
                       {"seconds", std::round(image.seconds * 10.0) / 10.0},
                       {"triangles", image.triangles},
                       {"time", settings.time}};
        if (image.focus_distance > 0.0f) result["focus_distance"] = std::round(image.focus_distance * 1000.0f) / 1000.0f;
        if (image.out_of_time) {
            result["warnings"] = json::array({out_of_time_warning(image.samples, settings.samples, image.seconds, settings.max_seconds, false)});
        }
        if (auto warning = exposure_warning(image.rgb.data(), image.rgb.size() / 3)) {
            if (!result.contains("warnings")) result["warnings"] = json::array();
            result["warnings"].push_back(*warning);
        }
        if (!path.empty()) {
            write_png(path, image);
            result["path"] = utf8(path);
        }
        int factor = 1;
        while (image.width / factor > kMaxReturnedSide || image.height / factor > kMaxReturnedSide) ++factor;
        CommandResult command = CommandResult::success(result);
        if (factor == 1) {
            command.images.push_back({"image/png", io::encode_png_rgb(image.width, image.height, image.rgb.data())});
        } else {
            int w = 0, h = 0;
            const std::vector<std::uint8_t> small = shrink(image.rgb, image.width, image.height, factor, w, h);
            command.images.push_back({"image/png", io::encode_png_rgb(w, h, small.data())});
            command.data["returned_size"] = json::array({w, h});
        }
        return command;
    };
    processor.add(std::move(c));
}

}  // namespace shapeword::detail

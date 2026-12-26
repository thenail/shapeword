#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "args.hpp"
#include "scene_commands.hpp"
#include "second_look.hpp"
#include "shapeword/core/job.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/commands/frames.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/io/gif.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/video.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

namespace shapeword::detail {
namespace {

constexpr int kMaxReturnedSide = 2048;  // larger renders are saved to a file and returned smaller
constexpr int kMaxSide = 4096;

// What to say when a render stopped short of its samples: how long all of them would take, and what to do.
std::string out_of_time_warning(int done, int asked, double seconds, double max_seconds, double most_seconds, bool frames) {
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
    if (static_cast<double>(needed) <= most_seconds) {
        text += "For all of them raise max_seconds to about " + std::to_string(needed) + ", or render a smaller image.";
    } else {
        text += "That is over the " + std::to_string(std::lround(most_seconds)) + " s limit: render a smaller image or ask for fewer samples.";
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

// A frame saved earlier, if it is a picture of this size.
render::RenderResult read_frame(const std::filesystem::path& file, int width, int height) {
    render::RenderResult image;
    std::ifstream in(file, std::ios::binary);
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::shared_ptr<const Image> decoded;
    try {
        decoded = io::decode_image(std::move(bytes), utf8(file));
    } catch (const std::exception&) {
        return image;
    }
    if (!decoded || decoded->width != width || decoded->height != height) return image;
    image.width = width;
    image.height = height;
    image.rgb.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
    for (std::size_t i = 0; i < image.rgb.size() / 3; ++i) {
        for (std::size_t c = 0; c < 3; ++c) image.rgb[3 * i + c] = decoded->rgba[4 * i + c];
    }
    return image;
}

json motion_json(const render::RenderSettings& settings, int moments, std::size_t moving, bool camera_moves) {
    json j = {{"shutter", settings.shutter}, {"moments", moments}, {"moving_objects", moving}};
    if (camera_moves) j["camera_moves"] = true;
    if (moving == 0 && !camera_moves) j["note"] = "nothing moves while the shutter is open, so nothing is blurred";
    return j;
}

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
        "of up to 16 of them; each frame takes up to max_seconds, so lower samples or size for long sequences. "
        "Ask for the picture or animation you will hand over with purpose \"final\": the first time in a scene that "
        "saves nothing yet, but returns a small picture with what Shapeword finds wrong and questions to look at it "
        "with. Correct what you find, then make the same call again to render and save it.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "purpose": {"type": "string", "enum": ["draft", "review", "final"], "description": "final: the finished picture; the first time in a scene it is a second look first, and nothing is saved. review: that second look by itself, whenever you want it (a scene opened from a file counts as looked at). draft: a quick one, 640 x 480 with 32 samples unless you give others. Without it the picture is rendered as asked."},
            "corrected": {"type": "array", "items": {"type": "string"}, "description": "With purpose final, after a second look: the list you made of all that was wrong, one line each, most visible first, saying what you did about it."},
            "camera": {"type": "string", "description": "Camera to render through. Default: the active camera."},
            "width": {"type": "integer", "minimum": 16, "maximum": 4096, "description": "Image width in pixels. Default 1024."},
            "height": {"type": "integer", "minimum": 16, "maximum": 4096, "description": "Image height in pixels. Default 768."},
            "samples": {"type": "integer", "minimum": 1, "maximum": 4096, "description": "Samples per pixel at most: 16 for a quick look, 64 (default) for a clean image, 128-256 for the finest shadows, glass and textures. Smooth parts (walls, sky) stop early."},
            "max_seconds": {"type": "number", "minimum": 1, "maximum": 600, "description": "Stop early, with fewer samples, after this long. Default 60."},
            "time": {"type": "number", "minimum": 0, "description": "Seconds into the animation. Default: the scene's time."},
            "denoise": {"type": "boolean", "description": "Smooth away the remaining noise, keeping edges. Default true; turn off to see the raw samples."},
            "device": {"type": "string", "enum": ["cpu", "gpu", "auto"], "description": "Where to render: cpu (default), or gpu for the graphics card through Vulkan (any card with a Vulkan driver, built-in graphics too), which leaves the processor free. The card gives the same picture, give or take the grain, for plain and node materials, patterns, pictures and texture maps, see-through and cut-out surfaces, subsurface scattering, glass, fog, volumes, every light, the skies, depth of field and motion blur; what it cannot take (volumes folded very often, very detailed moving meshes) is rendered on the processor, and the result's gpu_note says why. auto: the card when it can."},
            "bounces": {"type": "integer", "minimum": 1, "maximum": 32, "description": "Light bounces after the first surface: more brightens deep interiors and lights things through several glass panes, and takes longer. Default 6."},
            "clamp": {"type": "number", "minimum": 0, "maximum": 1000, "description": "Brightest light one sample may add after bouncing off a rough surface (as Cycles' clamp indirect): lower removes rare bright speckles but dims strongly bounced light. Default 10; 0 for no limit."},
            "path": {"type": "string", "description": "Also save the image here, as a .png file. With frames: the file name pattern, # marking the frame number (\"walk_####.png\"); without #, \"_####\" is added before .png."},
            "frame_start": {"type": "integer", "minimum": 0, "description": "Render an animation from this frame (time = frame / fps). Needs frame_end and path."},
            "frame_end": {"type": "integer", "minimum": 0, "description": "The last frame to render, inclusive. At most 1000 frames at a time."},
            "fps": {"type": "number", "minimum": 1, "maximum": 240, "description": "Frames per second of the animation. Default 24."},
            "motion_blur": {"type": "number", "minimum": 0, "maximum": 1, "description": "Smear what moves during the shot, as a real camera does: how long the shutter stays open, as a share of one frame at fps (0.5 as in Blender and film; 1 smears the whole frame). Objects, bones, shape keys and the camera itself blur along their motion. Default 0: sharp."},
            "overwrite": {"type": "boolean", "description": "Replace existing files at 'path'. Default false."},
            "gif": {"type": "boolean", "description": "Frames: also save the animation as one looping GIF next to them (\"renders/walk_####.png\" gives \"renders/walk.gif\"), at most 800 pixels wide, to watch or share it. Default false."},
            "video": {"type": "boolean", "description": "Frames: also save the animation as an H.264 .mp4 video next to them (\"renders/walk_####.png\" gives \"renders/walk.mp4\"), full size, which plays in any player, browser or video editor. Default false."},
            "skip_existing": {"type": "boolean", "description": "Frames: keep frames already saved at 'path' instead of rendering them again, to finish a long sequence over several calls (render 0-99, then 0-199 with skip_existing...). The GIF and video still get every frame. Default false."}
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
        const std::string purpose = optional_string(args, "purpose").value_or("");
        if (!purpose.empty() && purpose != "draft" && purpose != "review" && purpose != "final") throw std::invalid_argument("'purpose' must be draft, review or final");
        const bool draft = purpose == "draft";
        settings.width = integer_in(args, "width", draft ? 640 : 1024, 16, kMaxSide);
        settings.height = integer_in(args, "height", draft ? 480 : 768, 16, kMaxSide);
        settings.samples = integer_in(args, "samples", draft ? 32 : 64, 1, 4096);
        settings.max_bounces = integer_in(args, "bounces", 6, 1, 32);
        settings.clamp = optional_number(args, "clamp").value_or(10.0f);
        if (!(settings.clamp >= 0.0f && settings.clamp <= 1000.0f)) throw std::invalid_argument("'clamp' must be between 0 and 1000");
        settings.max_seconds = optional_number(args, "max_seconds").value_or(60.0f);
        const double most_seconds = processor.rendering() == CommandProcessor::Rendering::Attended ? CommandProcessor::kMaxRenderSeconds
                                                                                                     : CommandProcessor::kMaxUnattendedSeconds;
        if (!(settings.max_seconds >= 1.0 && settings.max_seconds <= most_seconds)) {
            throw std::invalid_argument("'max_seconds' must be between 1 and " + std::to_string(std::lround(most_seconds)));
        }
        const bool only_check = processor.rendering() == CommandProcessor::Rendering::Check;
        settings.time = optional_number(args, "time").value_or(scene.time());
        if (args.contains("denoise")) {
            if (!args.at("denoise").is_boolean()) throw std::invalid_argument("'denoise' must be true or false");
            settings.denoise = args.at("denoise").get<bool>();
        }
        if (!(settings.time >= 0.0f && settings.time <= 3600.0f)) throw std::invalid_argument("'time' must be between 0 and 3600 seconds");
        if (auto device = optional_string(args, "device")) {
            if (*device == "cpu") settings.device = render::RenderDevice::Cpu;
            else if (*device == "gpu") settings.device = render::RenderDevice::Gpu;
            else if (*device == "auto") settings.device = render::RenderDevice::Auto;
            else throw std::invalid_argument("'device' must be cpu, gpu or auto");
        }
        settings.fps = optional_number(args, "fps").value_or(24.0f);
        if (!(settings.fps >= 1.0f && settings.fps <= 240.0f)) throw std::invalid_argument("'fps' must be between 1 and 240");
        settings.shutter = optional_number(args, "motion_blur").value_or(0.0f);
        if (!(settings.shutter >= 0.0f && settings.shutter <= 1.0f)) throw std::invalid_argument("'motion_blur' must be from 0 to 1 (a share of one frame)");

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
        const auto flag = [&](const char* key) {
            if (!args.contains(key)) return false;
            if (!args.at(key).is_boolean()) throw std::invalid_argument(std::string("'") + key + "' must be true or false");
            return args.at(key).get<bool>();
        };
        // Nobody is there to look when it only checks or renders for the queue.
        const bool look_first = processor.rendering() == CommandProcessor::Rendering::Attended && (purpose == "review" || (purpose == "final" && processor.second_look_due()));
        const auto look = [&]() {
            ops::evaluate_modifiers(scene);
            CommandResult looked = second_look(scene, settings);
            processor.note_second_look();
            processor.set_corrections_due(true);
            return looked;
        };
        const json corrected = args.value("corrected", json::array());
        if (!corrected.is_array() || !std::all_of(corrected.begin(), corrected.end(), [](const json& line) { return line.is_string(); })) {
            throw std::invalid_argument("'corrected' must be a list of texts");
        }
        if (purpose == "final" && !look_first && processor.rendering() == CommandProcessor::Rendering::Attended && processor.corrections_due()) {
            if (corrected.empty()) {
                throw std::invalid_argument("the second look is not answered yet: list all that is wrong with that picture, correct it, and give the list as 'corrected', "
                                            "one line each with what you did about it (or why it stays)");
            }
            processor.set_corrections_due(false);
        }
        const auto plan = [&](const std::vector<std::filesystem::path>& written, int frames, bool overwrite) {
            json files = json::array();
            for (const std::filesystem::path& file : written) files.push_back(utf8(file.filename()));
            return CommandResult::success({{"camera", settings.camera ? scene.find(*settings.camera)->name : scene.active_camera()->name},
                                           {"width", settings.width},
                                           {"height", settings.height},
                                           {"samples", settings.samples},
                                           {"frames", frames},
                                           {"folder", utf8(path.parent_path())},
                                           {"files", files},
                                           {"overwrite", overwrite}});
        };
        if (sequence) {
            if (path.empty()) throw std::invalid_argument("rendering frames needs a 'path' for the files, such as \"frames/shot_####.png\"");
            if (args.contains("time")) throw std::invalid_argument("give either 'time' or frames, not both");
            const FrameRange range = frame_range(scene, args);
            const float fps = range.fps;
            const int first = range.first, last = range.last;
            const bool overwrite = flag("overwrite");
            const bool skip_existing = flag("skip_existing");
            if (overwrite && skip_existing) throw std::invalid_argument("give 'overwrite' or 'skip_existing', not both");
            std::vector<std::filesystem::path> paths;
            std::vector<std::uint8_t> kept;  // per frame: already saved, read back instead of rendered
            std::error_code error;
            for (int frame = first; frame <= last; ++frame) {
                paths.push_back(frame_path(path, frame));
                const bool exists = std::filesystem::exists(paths.back(), error);
                if (exists && !overwrite && !skip_existing) {
                    throw std::invalid_argument("'" + utf8(paths.back()) + "' already exists; pass overwrite: true to replace the frames, or skip_existing: true to keep them");
                }
                kept.push_back(exists && skip_existing ? 1 : 0);
            }
            const bool video_wanted = flag("video");
            std::filesystem::path video_file;
            if (video_wanted) {
                video_file = movie_path(path, ".mp4");
                if (!overwrite && !skip_existing && std::filesystem::exists(video_file, error)) {
                    throw std::invalid_argument("'" + utf8(video_file) + "' already exists; pass overwrite: true to replace it");
                }
            }
            std::unique_ptr<io::GifWriter> gif;
            std::filesystem::path gif_file;
            if (args.contains("gif")) {
                if (!args.at("gif").is_boolean()) throw std::invalid_argument("'gif' must be true or false");
                if (args.at("gif").get<bool>()) {
                    gif_file = movie_path(path, ".gif");
                    if (!overwrite && !skip_existing && std::filesystem::exists(gif_file, error)) {
                        throw std::invalid_argument("'" + utf8(gif_file) + "' already exists; pass overwrite: true to replace it");
                    }
                }
            }
            if (only_check) {
                std::vector<std::filesystem::path> written = paths;
                if (!gif_file.empty()) written.push_back(gif_file);
                if (!video_file.empty()) {
                    if (!io::video_supported()) throw std::invalid_argument("'video': .mp4 cannot be written here (on Linux and macOS it needs the ffmpeg program)");
                    written.push_back(video_file);
                }
                return plan(written, last - first + 1, overwrite);
            }
            if (look_first) {
                settings.time = static_cast<float>(first + (last - first) / 2) / fps;
                return look();
            }
            ops::evaluate_modifiers(scene);
            if (!gif_file.empty()) gif = std::make_unique<io::GifWriter>(gif_file, settings.width, settings.height, fps);
            std::unique_ptr<io::VideoWriter> video;
            if (!video_file.empty()) {
                try {
                    video = std::make_unique<io::VideoWriter>(video_file, settings.width, settings.height, fps);
                } catch (const std::runtime_error& e) {
                    throw std::invalid_argument(e.what());
                }
            }
            int rendered = 0;
            std::vector<std::string> skipped;  // kept frames of the wrong size, rendered again
            const int count = last - first + 1;
            const int shown = std::min(count, kSheetFrames);
            std::vector<render::RenderResult> sheet_frames;
            json files = json::array();
            double seconds = 0.0;
            int fewest_samples = settings.samples;
            int moments = 0;          // for the motion blur report
            std::size_t moving = 0;   // the most objects moving in one frame
            bool camera_moved = false;
            std::string denoiser, denoiser_note;
            std::string device, gpu_note;  // where the frames were rendered; the processor when any were
            for (int k = 0; k < count; ++k) {
                settings.time = static_cast<float>(first + k) / fps;
                render::RenderResult image;
                if (kept[static_cast<std::size_t>(k)]) image = read_frame(paths[static_cast<std::size_t>(k)], settings.width, settings.height);
                if (image.rgb.empty()) {
                    if (kept[static_cast<std::size_t>(k)]) skipped.push_back(utf8(paths[static_cast<std::size_t>(k)].filename()));
                    const job::Part part(static_cast<double>(k) / count, static_cast<double>(k + 1) / count);
                    image = render::render(scene, settings);
                    write_png(paths[static_cast<std::size_t>(k)], image);
                    ++rendered;
                    if (device.empty() || image.device == "cpu") device = image.device;
                    if (gpu_note.empty()) gpu_note = image.gpu_note;
                    denoiser = image.denoiser;
                    denoiser_note = image.denoiser_note;
                }
                if (gif) gif->add_frame(image.rgb.data());
                if (video) video->add_frame(image.rgb.data());
                seconds += image.seconds;
                moments = image.motion_steps;
                moving = std::max(moving, image.moving_objects);
                camera_moved = camera_moved || image.camera_moves;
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
            if (!device.empty()) result["device"] = device;
            if (!gpu_note.empty()) result["gpu_note"] = gpu_note;
            if (!denoiser.empty()) result["denoiser"] = denoiser;
            if (!denoiser_note.empty()) result["denoiser_note"] = denoiser_note;
            if (settings.shutter > 0.0f && rendered > 0) result["motion_blur"] = motion_json(settings, moments, moving, camera_moved);
            if (skip_existing) {
                result["rendered"] = rendered;
                result["kept"] = count - rendered;
            }
            if (!skipped.empty()) {
                result["warnings"] = json::array({"kept frames of another size were rendered again: " + skipped.front() +
                                                  (skipped.size() > 1 ? " and " + std::to_string(skipped.size() - 1) + " more" : std::string())});
            }
            if (video) {
                video->finish();
                result["video"] = {{"file", utf8(video_file)}, {"width", video->width()}, {"height", video->height()}, {"frames", video->frames()},
                                   {"seconds", std::round(video->frames() / static_cast<double>(fps) * 100.0) / 100.0}};
            }
            if (gif) {
                gif->finish();
                result["gif"] = {{"file", utf8(gif_file)}, {"width", gif->width()}, {"height", gif->height()}};
            }
            if (count > 24) result["files_note"] = "showing the first and last of " + std::to_string(count) + " files";
            if (fewest_samples < settings.samples) {
                if (!result.contains("warnings")) result["warnings"] = json::array();
                result["warnings"].push_back(out_of_time_warning(fewest_samples, settings.samples, settings.max_seconds, settings.max_seconds, most_seconds, true));
            }
            int w = 0, h = 0;
            std::vector<std::vector<std::uint8_t>> sheet_rgb;
            for (render::RenderResult& frame : sheet_frames) sheet_rgb.push_back(std::move(frame.rgb));
            const std::vector<std::uint8_t> sheet = contact_sheet(sheet_rgb, settings.width, settings.height, w, h);
            json shown_frames = json::array();
            for (int slot = 0; slot < shown; ++slot) {
                shown_frames.push_back(first + (shown == 1 ? 0 : static_cast<int>(std::lround(static_cast<double>(slot) * (count - 1) / (shown - 1)))));
            }
            result["contact_sheet"] = {{"frames", shown_frames}, {"layout", "left to right, top to bottom"}};
            CommandResult command = CommandResult::success(result);
            command.images.push_back({"image/png", io::encode_png_rgb(w, h, sheet.data())});
            return command;
        }

        if (flag("gif") || flag("video") || flag("skip_existing")) throw std::invalid_argument("'gif', 'video' and 'skip_existing' need frames: give frame_start (and frame_end)");
        if (only_check) {
            if (path.empty()) throw std::invalid_argument("give a 'path' for the picture, such as \"renders/final.png\"");
            return plan({path}, 1, flag("overwrite"));
        }
        if (look_first) return look();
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
                       {"time", settings.time},
                       {"device", image.device}};
        if (!image.gpu_note.empty()) result["gpu_note"] = image.gpu_note;
        if (!image.denoiser.empty()) result["denoiser"] = image.denoiser;
        if (!image.denoiser_note.empty()) result["denoiser_note"] = image.denoiser_note;
        if (settings.shutter > 0.0f) result["motion_blur"] = motion_json(settings, image.motion_steps, image.moving_objects, image.camera_moves);
        if (image.focus_distance > 0.0f) result["focus_distance"] = std::round(image.focus_distance * 1000.0f) / 1000.0f;
        if (image.out_of_time) {
            result["warnings"] = json::array({out_of_time_warning(image.samples, settings.samples, image.seconds, settings.max_seconds, most_seconds, false)});
        }
        if (auto warning = exposure_warning(image.rgb.data(), image.rgb.size() / 3)) {
            if (!result.contains("warnings")) result["warnings"] = json::array();
            result["warnings"].push_back(*warning);
        }
        if (purpose == "final") {
            const Object* through = settings.camera ? scene.find(*settings.camera) : scene.active_camera();
            if (auto cut = cut_subject(scene, *through, static_cast<float>(image.width) / static_cast<float>(image.height))) {
                if (!result.contains("warnings")) result["warnings"] = json::array();
                result["warnings"].push_back(*cut);
            }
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
            const std::vector<std::uint8_t> small = shrink_rgb(image.rgb, image.width, image.height, factor, w, h);
            command.images.push_back({"image/png", io::encode_png_rgb(w, h, small.data())});
            command.data["returned_size"] = json::array({w, h});
        }
        return command;
    };
    processor.add(std::move(c));
}

}  // namespace shapeword::detail

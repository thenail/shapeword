// Phase 36: rendering animation: H.264 video, motion blur, resuming long sequences and quick previews.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/video.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

std::filesystem::path work_folder() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p36";
    std::filesystem::create_directories(dir);
    return dir;
}

void print_failure(const CommandResult& r) {
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
}

// A grey picture with a red square, `size` pixels, whose left edge is at `x`.
std::vector<std::uint8_t> square_frame(int width, int height, int x, int size) {
    std::vector<std::uint8_t> rgb(static_cast<std::size_t>(width) * height * 3, 128);
    for (int y = height / 2 - size / 2; y < height / 2 + size / 2; ++y) {
        for (int i = x; i < x + size; ++i) {
            std::uint8_t* p = &rgb[(static_cast<std::size_t>(y) * width + i) * 3];
            p[0] = 220;
            p[1] = 30;
            p[2] = 30;
        }
    }
    return rgb;
}

void test_video() {
    test::context = "H.264 video";
    if (!io::video_supported()) {
        CHECK(std::getenv("SHAPEWORD_REQUIRE_VIDEO") == nullptr);  // set on GitHub, where ffmpeg is installed
        // Not in a browser, and not without ffmpeg: a clear error instead of a file.
        bool refused = false;
        try {
            io::VideoWriter video(work_folder() / "square.mp4", 64, 64, 10.0);
        } catch (const std::runtime_error& e) {
            refused = std::string(e.what()).find("not supported on this platform") != std::string::npos || std::string(e.what()).find("needs the ffmpeg program") != std::string::npos;
        }
        CHECK(refused);
        std::printf("    skipped: no MP4 video here\n");
        return;
    }
    const std::filesystem::path file = work_folder() / "square.mp4";
    std::error_code error;
    std::filesystem::remove(file, error);
    const int width = 129, height = 97, frames = 10;  // odd: the video gets one more column and row
    {
        io::VideoWriter video(file, width, height, 10.0);
        CHECK(video.width() == 130 && video.height() == 98);
        for (int k = 0; k < frames; ++k) video.add_frame(square_frame(width, height, 4 + 4 * k, 12).data());
        CHECK(!std::filesystem::exists(file));  // written beside it until finished
        video.finish();
        CHECK(video.frames() == frames);
    }
    CHECK(std::filesystem::exists(file) && !std::filesystem::exists(work_folder() / "square.partial.mp4"));
    const io::DecodedVideo decoded = io::read_video(file);
    std::printf("    %d frames of %d x %d, %.2f s, %zu bytes\n", static_cast<int>(decoded.frames.size()), decoded.width, decoded.height,
                decoded.seconds, static_cast<std::size_t>(std::filesystem::file_size(file)));
    CHECK(decoded.frames.size() == static_cast<std::size_t>(frames));
    CHECK(decoded.width == 130 && decoded.height == 98);
    CHECK(std::abs(decoded.seconds - 1.0) < 0.05);
    float worst_shift = 0.0f, worst_grey = 0.0f;
    for (std::size_t k = 0; k < decoded.frames.size(); ++k) {
        const std::vector<std::uint8_t>& f = decoded.frames[k];
        // Where the red is: its middle, against where it was drawn (top row first: not upside down).
        double sum = 0.0, count = 0.0, top = 1e9;
        for (int y = 0; y < decoded.height; ++y) {
            for (int x = 0; x < decoded.width; ++x) {
                const std::uint8_t* p = &f[(static_cast<std::size_t>(y) * decoded.width + x) * 3];
                if (p[0] > 170 && p[1] < 90) {
                    sum += x;
                    count += 1.0;
                    top = std::min(top, static_cast<double>(y));
                }
            }
        }
        const double expected = 4 + 4 * static_cast<double>(k) + 5.5;
        worst_shift = std::max(worst_shift, count > 0.0 ? static_cast<float>(std::abs(sum / count - expected)) : 99.0f);
        CHECK(count > 80.0 && std::abs(top - (height / 2 - 6)) <= 1.5);
        const std::uint8_t* corner = &f[(5 * static_cast<std::size_t>(decoded.width) + 60) * 3];
        worst_grey = std::max(worst_grey, static_cast<float>(std::abs(corner[0] - 128) + std::abs(corner[1] - 128) + std::abs(corner[2] - 128)));
    }
    std::printf("    the square within %.2f px of where it was drawn; grey off by %.0f\n", worst_shift, worst_grey);
    CHECK(worst_shift < 1.0f && worst_grey < 24.0f);

    // Abandoned: nothing is left behind.
    const std::filesystem::path dropped = work_folder() / "dropped.mp4";
    std::filesystem::remove(dropped, error);
    {
        io::VideoWriter video(dropped, 20, 12, 24.0);  // tiny: scaled up 6 times for the encoder
        CHECK(video.width() == 120 && video.height() == 72);
        video.add_frame(square_frame(20, 12, 2, 8).data());
    }
    CHECK(!std::filesystem::exists(dropped) && !std::filesystem::exists(work_folder() / "dropped.partial.mp4"));
}

// The red pixels along the middle row: how many are touched at all, and how much red there is.
struct Smear {
    int touched = 0;
    double amount = 0.0;
};

Smear smear(const render::RenderResult& image) {
    Smear s;
    const int y = image.height / 2;
    for (int x = 0; x < image.width; ++x) {
        const std::uint8_t* p = &image.rgb[(static_cast<std::size_t>(y) * image.width + x) * 3];
        const double red = std::max(0, static_cast<int>(p[0]) - static_cast<int>(p[2]));
        if (red > 12.0) ++s.touched;
        s.amount += red;
    }
    return s;
}

// A red box 0.5 m wide crossing the view at 6 m/s, in front of a plain grey studio.
void crossing(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"size", 0.5}, {"color", "#e02020"}, {"roughness", 1}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {-3, 0, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 1}, {"location", {3, 0, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -6, 0}}, {"look_at", {0, 0, 0}}}).ok);
    ops::evaluate_modifiers(p.scene());
}

render::RenderSettings small(float shutter) {
    render::RenderSettings s;
    s.width = 240;
    s.height = 60;
    s.samples = 32;
    s.denoise = false;
    s.time = 0.5f;
    s.shutter = shutter;
    s.fps = 24.0f;
    return s;
}

void test_motion_blur() {
    test::context = "motion blur";
    CommandProcessor p;
    crossing(p);
    const render::RenderResult sharp = render::render(p.scene(), small(0.0f));
    const render::RenderResult blurred = render::render(p.scene(), small(0.5f));
    const Smear a = smear(sharp), b = smear(blurred);
    CHECK(sharp.motion_steps == 0 && blurred.motion_steps == 16 && blurred.moving_objects == 1 && !blurred.camera_moves);
    // The box moves 6 m/s * 0.5 / 24 s = 0.125 m while the shutter is open: a quarter of its width.
    const double per_meter = a.touched / 0.5;
    const double expected = 0.125 * per_meter;
    std::printf("    sharp %d px across, blurred %d px (%.1f more expected); red %.0f vs %.0f\n", a.touched, b.touched, expected, a.amount, b.amount);
    CHECK(b.touched - a.touched > 0.6 * expected && b.touched - a.touched < 1.4 * expected + 2.0);
    CHECK(std::abs(b.amount - a.amount) < 0.08 * a.amount);  // smeared, not brighter or darker

    // Fewer samples than moments: one moment per sample.
    render::RenderSettings few = small(0.5f);
    few.samples = 4;
    CHECK(render::render(p.scene(), few).motion_steps == 4);

    // Nothing moving: the same picture as without.
    CHECK(p.execute("delete_keyframes", {{"name", "Box"}}).ok);
    const render::RenderResult still = render::render(p.scene(), small(0.0f));
    const render::RenderResult still_blur = render::render(p.scene(), small(0.5f));
    CHECK(still_blur.moving_objects == 0 && !still_blur.camera_moves && still_blur.rgb == still.rgb);

    // The camera moving smears everything, though nothing else moves.
    CHECK(p.execute("set_keyframe", {{"name", "Cam"}, {"time", 0}, {"location", {3, -6, 0}}, {"interpolation", "linear"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Cam"}, {"time", 1}, {"location", {-3, -6, 0}}, {"interpolation", "linear"}}).ok);
    const render::RenderResult panned = render::render(p.scene(), small(0.5f));
    CHECK(panned.camera_moves && panned.moving_objects == 0);
    CHECK(smear(panned).touched > a.touched + 0.6 * expected);

    // A shape that changes: the key's weight moving while the shutter is open counts as motion.
    CommandProcessor q;
    CHECK(q.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.4}, {"color", "#e02020"}}).ok);
    CHECK(q.execute("create_shape_key", {{"name", "Ball"}, {"key", "Long"}, {"pull", {{"at", {0.4, 0, 0}}, {"radius", 0.5}, {"by", {1.5, 0, 0}}}}}).ok);
    CHECK(q.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Long", 0}}}, {"time", 0}, {"interpolation", "linear"}}).ok);
    CHECK(q.execute("set_shape_key", {{"name", "Ball"}, {"values", {{"Long", 1}}}, {"time", 1}, {"interpolation", "linear"}}).ok);
    CHECK(q.execute("create_camera", {{"name", "Cam"}, {"location", {0, -6, 0}}, {"look_at", {0, 0, 0}}}).ok);
    ops::evaluate_modifiers(q.scene());
    const render::RenderResult stretching = render::render(q.scene(), small(1.0f));
    CHECK(stretching.moving_objects == 1);
    CHECK(stretching.rgb != render::render(q.scene(), small(0.0f)).rgb);
}

std::filesystem::path fresh_folder(const char* name) {
    const std::filesystem::path dir = work_folder() / name;
    std::error_code error;
    std::filesystem::remove_all(dir, error);
    std::filesystem::create_directories(dir);
    return dir;
}

void test_frames() {
    test::context = "animation frames";
    CommandProcessor p;
    p.set_export_directory(fresh_folder("frames"));
    crossing(p);
    const json base = {{"width", 48}, {"height", 32}, {"samples", 2}, {"denoise", false}, {"path", "shot_####.png"}};
    json args = base;
    args["frame_start"] = 0;
    args["frame_end"] = 5;
    args["motion_blur"] = 0.5;
    // Without MP4 support (a browser, or no ffmpeg), asking for a video is refused with a clear message.
    const bool video = io::video_supported();
    if (!video) {
        json refused = args;
        refused["video"] = true;
        const CommandResult no = p.execute("render_image", refused);
        const std::string why = no.data.value("error", std::string());
        CHECK(!no.ok && (why.find("not supported on this platform") != std::string::npos || why.find("needs the ffmpeg program") != std::string::npos));
        std::printf("    no MP4 video here: frames only\n");
    }
    if (video) args["video"] = true;
    CommandResult r = p.execute("render_image", args);
    print_failure(r);
    CHECK(r.ok && r.data["frames"] == 6 && r.data["motion_blur"]["moving_objects"] == 1);
    CHECK(!video || r.data["video"]["frames"] == 6);
    CHECK(!r.images.empty());
    const std::filesystem::path movie = p.export_directory() / "shot.mp4";
    CHECK(!video || (std::filesystem::exists(movie) && io::read_video(movie).frames.size() == 6));

    // Again: refused without overwrite or skip_existing.
    CHECK(!p.execute("render_image", args).ok);
    args["overwrite"] = true;
    args["skip_existing"] = true;
    CHECK(!p.execute("render_image", args).ok);  // not both

    // Resume: frame 3 is gone, and the sequence now runs to frame 8 (and the end of the animation is 24).
    std::filesystem::remove(p.export_directory() / "shot_0003.png");
    args = base;
    args["frame_start"] = 0;
    args["frame_end"] = 8;
    if (video) args["video"] = true;
    args["skip_existing"] = true;
    r = p.execute("render_image", args);
    print_failure(r);
    CHECK(r.ok && r.data["rendered"] == 4 && r.data["kept"] == 5);
    CHECK(!video || (r.data["video"]["frames"] == 9 && io::read_video(movie).frames.size() == 9));

    // Without frame_end: to the end of the animation (1 s at 12 fps: frames 0 to 12).
    args = base;
    args["path"] = "all_####.png";
    args["frame_start"] = 0;
    args["fps"] = 12;
    r = p.execute("render_image", args);
    CHECK(r.ok && r.data["frame_end"] == 12 && r.data["frames"] == 13);

    // Mistakes.
    json still = base;
    still.erase("path");
    still["video"] = true;
    CHECK(!p.execute("render_image", still).ok);  // a video needs frames
    still = base;
    still.erase("path");
    still["motion_blur"] = 2;
    CHECK(!p.execute("render_image", still).ok);
    CommandProcessor empty;
    empty.set_export_directory(fresh_folder("empty"));
    CHECK(empty.execute("create_camera", {{"name", "Cam"}, {"location", {0, -6, 0}}}).ok);
    args = base;
    args["frame_start"] = 0;
    CHECK(!empty.execute("render_image", args).ok);  // no animation to run to
    args["frame_end"] = 1500;
    CHECK(!empty.execute("render_image", args).ok);  // too many frames
}

}  // namespace

void run_phase36_tests() {
    test_video();
    test_motion_blur();
    test_frames();
}

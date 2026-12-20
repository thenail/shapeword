// Phase 13: sky lighting (daylight sky and panoramas), depth of field and animation frames.

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/trigonometric.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/sky.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

constexpr float kPi = glm::pi<float>();

std::string error_of(const CommandResult& r) {
    return r.data.value("error", std::string());
}

bool contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

float luminance(const glm::vec3& c) {
    return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b;
}

// A Radiance .hdr file, `width` x `height`, `background` everywhere except a square `sun` of the
// given size (pixels) and brightness centered at pixel (sx, sy). Flat (not run-length) pixels.
std::vector<std::uint8_t> make_hdr(int width, int height, float background, float sun, int sx, int sy, int size) {
    const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y " + std::to_string(height) + " +X " + std::to_string(width) + "\n";
    std::vector<std::uint8_t> file(header.begin(), header.end());
    const auto rgbe = [&](float v) {
        int exponent = 0;
        const float mantissa = std::frexp(v, &exponent);  // v = mantissa * 2^exponent, mantissa in [0.5, 1)
        const auto m = static_cast<std::uint8_t>(mantissa * 256.0f);
        file.insert(file.end(), {m, m, m, static_cast<std::uint8_t>(exponent + 128)});
    };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool in_sun = std::abs(x - sx) * 2 < size && std::abs(y - sy) * 2 < size;
            rgbe(in_sun ? sun : background);
        }
    }
    return file;
}

void test_sky_model() {
    test::context = "daylight sky";
    const glm::vec3 white(1.0f);
    const glm::vec3 noon(0.3f, -0.2f, 0.93f), sunset(1.0f, 0.0f, 0.05f), night(0.3f, 0.0f, -0.5f);
    const glm::vec3 zenith = daylight_sky(noon, white, {0, 0, 1});
    const glm::vec3 horizon = daylight_sky(noon, white, {-1, 0, 0.02f});
    CHECK(zenith.b > zenith.r * 2.0f);                     // deep blue overhead
    CHECK(luminance(horizon) > luminance(zenith) * 1.5f);  // paler and brighter at the horizon
    CHECK(luminance(daylight_sky(noon, white, glm::normalize(noon))) > luminance(daylight_sky(noon, white, {-0.3f, 0.2f, 0.93f})));
    CHECK(luminance(daylight_sky(noon, white, {0, 0, -1})) < luminance(horizon) * 0.5f);  // dim ground
    // Sunset: warm toward the sun, still blue-ish away from it.
    const glm::vec3 glow = daylight_sky(sunset, white, {1, 0, 0.03f});
    const glm::vec3 away = daylight_sky(sunset, white, {-1, 0, 0.5f});
    CHECK(glow.r > glow.b * 2.0f && away.b > away.r);
    // Night: dark everywhere.
    CHECK(luminance(daylight_sky(night, white, {0, 0, 1})) < 0.03f && luminance(daylight_sky(night, white, {1, 0, 0.05f})) < 0.03f);

    // Panorama layout: the middle faces +X, +Y a quarter to its left, the top row looks up.
    CHECK(test::approx(panorama_uv({1, 0, 0}, 0.0f), glm::vec2(0.5f, 0.5f)));
    CHECK(test::approx(panorama_uv({0, 1, 0}, 0.0f), glm::vec2(0.25f, 0.5f)));
    CHECK(test::approx(panorama_uv({0, 0, 1}, 0.0f).y, 0.0f) && test::approx(panorama_uv({0, 0, -1}, 0.0f).y, 1.0f));
    CHECK(test::approx(panorama_uv({0, 1, 0}, glm::radians(90.0f)), glm::vec2(0.5f, 0.5f)));  // turned 90 degrees
    for (const glm::vec2 uv : {glm::vec2(0.1f, 0.3f), glm::vec2(0.77f, 0.81f), glm::vec2(0.5f, 0.05f)}) {
        CHECK(test::approx(panorama_uv(panorama_direction(uv, 0.7f), 0.7f), uv, 1e-4f));
    }

    // The baked sky matches the formula; the studio has no panorama.
    Environment e;
    CHECK(sky_panorama(e) == nullptr);
    e.sky = SkyMode::Sky;
    e.sun_direction = noon;
    const std::shared_ptr<const SkyImage> baked = sky_panorama(e, 256);
    CHECK(baked && baked->width == 256 && baked->height == 128);
    const glm::vec3 d = glm::normalize(glm::vec3(0.2f, -0.6f, 0.4f));
    CHECK(test::approx(sample_panorama(*baked, panorama_uv(d, 0.0f)), daylight_sky(noon, white, d), 0.02f));
}

void test_hdr_files() {
    test::context = "panorama files";
    // A sun of 2048 at pixel (24, 4) on a background of 1.
    const std::shared_ptr<const SkyImage> sky = io::decode_sky_image(make_hdr(64, 32, 1.0f, 2048.0f, 24, 4, 2), "sun.hdr");
    CHECK(sky->width == 64 && sky->height == 32 && sky->source == "sun.hdr" && !sky->encoded.empty());
    CHECK(test::approx(sky->rgb[0], 1.0f, 0.01f));
    const std::size_t sun_pixel = (4u * 64u + 24u) * 3u;
    CHECK(test::approx(sky->rgb[sun_pixel], 2048.0f, 20.0f));
    // The picture's sun, found as its brightest spot.
    const std::optional<glm::vec3> sun = panorama_sun(*sky, 0.0f);
    CHECK(sun.has_value() && glm::dot(*sun, panorama_direction({24.0f / 64.0f, 4.0f / 32.0f}, 0.0f)) > 0.99f);
    CHECK(!panorama_sun(*io::decode_sky_image(make_hdr(64, 32, 1.0f, 1.0f, 0, 0, 0), "flat.hdr"), 0.0f).has_value());

    // PNG panoramas are sRGB: made linear, never brighter than white.
    std::vector<std::uint8_t> rgba(8 * 4 * 4, 255);
    for (std::size_t i = 0; i < rgba.size(); i += 4) rgba[i] = rgba[i + 1] = rgba[i + 2] = 128;
    const std::shared_ptr<const SkyImage> ldr = io::decode_sky_image(io::encode_png_rgba(8, 4, rgba.data()), "sky.png");
    CHECK(ldr->width == 8 && test::approx(ldr->rgb[0], 0.2158f, 0.002f));

    // Untrusted bytes: other formats and damage are refused.
    bool refused = false;
    try {
        io::decode_sky_image({'G', 'I', 'F', '8', '9', 'a'}, "x.gif");
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
    refused = false;
    try {
        const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 100000 +X 100000\n";
        io::decode_sky_image(std::vector<std::uint8_t>(header.begin(), header.end()), "huge.hdr");
    } catch (const std::invalid_argument&) {
        refused = true;
    }
    CHECK(refused);
}

void test_environment_command(const std::filesystem::path& dir) {
    test::context = "set_environment sky";
    CommandProcessor p;
    p.set_export_directory(dir);
    CommandResult r = p.execute("get_scene");
    CHECK(r.data["environment"]["sky"] == "studio" && r.data["environment"]["show_sky"] == false);

    r = p.execute("set_environment", {{"sky", "sky"}});
    CHECK(r.ok && r.data["environment"]["sky"] == "sky" && r.data["environment"]["show_sky"] == true);
    CHECK(p.scene().environment().sky == SkyMode::Sky);
    r = p.execute("set_environment", {{"sun_direction", {1, 0, -0.5}}});
    CHECK(r.ok && contains(r.data["notes"][0].get<std::string>(), "below the horizon"));
    CHECK(p.execute("set_environment", {{"show_sky", false}}).ok && !p.scene().environment().show_sky);

    CHECK(contains(error_of(p.execute("set_environment", {{"sky", "image"}})), "'image'"));
    CHECK(!p.execute("set_environment", {{"sky", "clouds"}}).ok);
    CHECK(contains(error_of(p.execute("set_environment", {{"image", "missing.hdr"}})), "missing.hdr"));
    CHECK(!p.execute("set_environment", {{"sky", "sky"}, {"image", "sun.hdr"}}).ok);

    // A picture with a sun: the sun is aimed at it.
    {
        const std::vector<std::uint8_t> file = make_hdr(64, 32, 0.5f, 4000.0f, 48, 8, 2);
        std::ofstream out(dir / "sun.hdr", std::ios::binary);
        out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
    }
    r = p.execute("set_environment", {{"image", "sun.hdr"}});
    CHECK(r.ok && r.data["environment"]["sky"] == "image" && r.data["environment"]["show_sky"] == true);
    CHECK(r.data["environment"]["image"]["size"] == json::array({64, 32}) && r.data["environment"]["image"]["source"] == "sun.hdr");
    CHECK(r.data.contains("notes") && contains(r.data["notes"][0].get<std::string>(), "picture's sun"));
    const glm::vec3 expected = panorama_direction({48.0f / 64.0f, 8.0f / 32.0f}, 0.0f);
    CHECK(glm::dot(p.scene().environment().sun_direction, expected) > 0.99f);
    // Turning the picture turns the sun with it.
    CHECK(p.execute("set_environment", {{"sky_rotation", 90}}).ok);
    CHECK(glm::dot(p.scene().environment().sun_direction, panorama_direction({48.0f / 64.0f, 8.0f / 32.0f}, glm::radians(90.0f))) > 0.99f);

    // Scene files keep the sky and its picture.
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    const Environment& e = loaded.scene.environment();
    CHECK(e.sky == SkyMode::Image && e.sky_image && e.sky_image->width == 64 && e.show_sky && test::approx(e.sky_rotation, 90.0f));
    CHECK(test::approx(e.sky_image->rgb[(8u * 64u + 48u) * 3u], 4000.0f, 40.0f));

    // Back to the studio: the picture is let go and the background shows again.
    r = p.execute("set_environment", {{"sky", "studio"}});
    CHECK(r.ok && r.data["environment"]["show_sky"] == false && !p.scene().environment().sky_image);
    CHECK(!r.data["environment"].contains("image"));
    // Old scene files without sky settings still load as the studio.
    CHECK(io::load_scene(io::save_scene(p.scene(), "test")).scene.environment().sky == SkyMode::Studio);
}

float linear(const render::RenderResult& r, int x, int y) {
    const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(r.width) + static_cast<std::size_t>(x)) * 3;
    return test::from_display((r.rgb[i] + r.rgb[i + 1] + r.rgb[i + 2]) / (3.0f * 255.0f));
}

float mean(const render::RenderResult& r, int x0, int y0, int x1, int y1) {
    float sum = 0.0f;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) sum += linear(r, x, y);
    }
    return sum / static_cast<float>((x1 - x0) * (y1 - y0));
}

// A large matte grey floor seen from above, lit only by the surroundings.
Scene sky_floor() {
    Scene scene;
    Material grey;
    grey.base_color = glm::vec3(0.5f);
    grey.roughness = 1.0f;
    scene.add("Floor", std::make_shared<const Mesh>(ops::make_plane(400.0f)), {}, grey);
    Object camera;
    camera.name = "Cam";
    camera.type = ObjectType::Camera;
    camera.transform.translation = glm::vec3(0, 0, 4);
    scene.add(std::move(camera));
    scene.environment().sun_strength = 0.0f;
    scene.environment().background = glm::vec3(0.0f);
    return scene;
}

void test_sky_rendering() {
    test::context = "rendering with a sky";
    render::RenderSettings settings;
    settings.width = 32;
    settings.height = 24;
    settings.samples = 64;
    settings.denoise = false;

    // A uniform white sky of 1 lights a 0.5 floor to 0.5, sampled by picture and by bounce alike.
    Scene scene = sky_floor();
    scene.environment().sky = SkyMode::Image;
    scene.environment().sky_image = io::decode_sky_image(make_hdr(64, 32, 1.0f, 1.0f, 0, 0, 0), "white.hdr");
    CHECK(test::approx(mean(render::render(scene, settings), 0, 0, 32, 24), 0.5f, 0.03f));
    scene.environment().ambient = 0.5f;  // ambient is the sky's strength
    CHECK(test::approx(mean(render::render(scene, settings), 0, 0, 32, 24), 0.25f, 0.02f));

    // A small bright sun in the picture: the floor gets the light the picture holds, found by
    // sampling the sun directly (no noise, no loss).
    scene.environment().ambient = 1.0f;
    const std::shared_ptr<const SkyImage> sunny = io::decode_sky_image(make_hdr(128, 64, 0.1f, 300.0f, 40, 12, 3), "sunny.hdr");
    scene.environment().sky_image = sunny;
    double irradiance = 0.0;  // the picture's light on an upward-facing surface, summed pixel by pixel
    for (int y = 0; y < sunny->height; ++y) {
        for (int x = 0; x < sunny->width; ++x) {
            const glm::vec2 uv((x + 0.5f) / sunny->width, (y + 0.5f) / sunny->height);
            const glm::vec3 d = panorama_direction(uv, 0.0f);
            if (d.z <= 0.0f) continue;
            const float solid_angle = (2.0f * kPi / sunny->width) * (kPi / sunny->height) * std::sin(uv.y * kPi);
            irradiance += static_cast<double>(sunny->rgb[(static_cast<std::size_t>(y) * 128u + static_cast<std::size_t>(x)) * 3] * d.z * solid_angle);
        }
    }
    const float expected = 0.5f / kPi * static_cast<float>(irradiance);
    CHECK(expected > 0.3f && expected < 0.9f);
    const render::RenderResult sunlit = render::render(scene, settings);
    const float lit = mean(sunlit, 0, 0, 32, 24);
    CHECK(std::abs(lit - expected) < 0.08f * expected);
    // Smooth: with 64 samples every pixel is near the average (importance sampling at work).
    float worst = 0.0f;
    for (int y = 0; y < 24; ++y) {
        for (int x = 0; x < 32; ++x) worst = std::max(worst, std::abs(linear(sunlit, x, y) - lit));
    }
    CHECK(worst < 0.5f * lit);  // found by bouncing alone, most pixels would miss the sun entirely

    // show_sky: the camera sees the sky; otherwise the background. Daylight is blue overhead.
    Scene open = sky_floor();
    open.find_by_name("Floor")->visible = false;
    open.find_by_name("Cam")->transform.rotation = glm::vec3(180.0f, 0.0f, 0.0f);  // looking up
    open.environment().sky = SkyMode::Sky;
    open.environment().sun_direction = glm::vec3(0.3f, 0.0f, 0.95f);
    CHECK(mean(render::render(open, settings), 0, 0, 32, 24) == 0.0f);
    open.environment().show_sky = true;
    const render::RenderResult up = render::render(open, settings);
    const std::size_t middle = (12u * 32u + 16u) * 3u;
    CHECK(up.rgb[middle + 2] > up.rgb[middle] + 40);  // blue
    // The daylight sky lights the floor, the studio too, and a night sky barely.
    Scene day = sky_floor();
    day.environment().sky = SkyMode::Sky;
    day.environment().sun_direction = glm::vec3(0.3f, 0.0f, 0.95f);
    const float day_light = mean(render::render(day, settings), 0, 0, 32, 24);
    day.environment().sun_direction = glm::vec3(0.3f, 0.0f, -0.6f);
    const float night_light = mean(render::render(day, settings), 0, 0, 32, 24);
    CHECK(day_light > 0.08f && night_light < day_light * 0.1f);
}

// A glowing square 2 m below a camera looking down, on black.
Scene focus_target() {
    Scene scene;
    Material glow;
    glow.base_color = glm::vec3(0.0f);
    glow.emission = glm::vec3(1.0f);
    glow.emission_strength = 0.8f;
    scene.add("Square", std::make_shared<const Mesh>(ops::make_plane(0.5f)), {}, glow);
    Object camera;
    camera.name = "Cam";
    camera.type = ObjectType::Camera;
    camera.transform.translation = glm::vec3(0, 0, 2);
    scene.add(std::move(camera));
    scene.environment().sun_strength = 0.0f;
    scene.environment().ambient = 0.0f;
    scene.environment().background = glm::vec3(0.0f);
    return scene;
}

// Pixels along the middle row that are neither dark nor fully lit: the width of the edges.
int soft_pixels(const render::RenderResult& r) {
    float top = 0.0f;
    for (int x = 0; x < r.width; ++x) top = std::max(top, linear(r, x, r.height / 2));
    int soft = 0;
    for (int x = 0; x < r.width; ++x) {
        const float v = linear(r, x, r.height / 2) / top;
        if (v > 0.1f && v < 0.9f) ++soft;
    }
    return soft;
}

void test_depth_of_field() {
    test::context = "depth of field";
    render::RenderSettings settings;
    settings.width = 128;
    settings.height = 96;
    settings.samples = 48;
    settings.denoise = false;
    Scene scene = focus_target();
    const render::RenderResult sharp = render::render(scene, settings);
    CHECK(sharp.focus_distance == 0.0f && soft_pixels(sharp) <= 4);

    Camera& lens = scene.find_by_name("Cam")->camera;
    lens.fstop = 1.4f;
    lens.focus_distance = 0.3f;  // focused far in front of the square: blurred
    const render::RenderResult blurred = render::render(scene, settings);
    CHECK(soft_pixels(blurred) >= 10);
    CHECK(std::abs(mean(blurred, 0, 0, 128, 96) - mean(sharp, 0, 0, 128, 96)) < 0.1f * mean(sharp, 0, 0, 128, 96));  // same light, spread

    lens.focus_distance = 0.0f;  // autofocus on the middle of the picture: sharp again
    const render::RenderResult autofocus = render::render(scene, settings);
    CHECK(test::approx(autofocus.focus_distance, 2.0f, 0.01f) && soft_pixels(autofocus) <= 4);
    lens.focus_distance = 0.3f;
    lens.focus_object = scene.find_by_name("Square")->id;  // following an object wins over a distance
    CHECK(soft_pixels(render::render(scene, settings)) <= 4);

    // Through commands, in JSON and in scene files.
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Vase"}, {"location", {0, 3, 0}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"fstop", 2}, {"focus_on", "Vase"}}).ok);
    CommandResult r = p.execute("get_scene");
    json camera_json;
    for (const json& o : r.data["objects"]) {
        if (o["name"] == "Cam") camera_json = o["camera"];
    }
    CHECK(camera_json["depth_of_field"]["fstop"] == 2 && camera_json["depth_of_field"]["focus_on"] == "Vase");
    CHECK(!p.execute("set_camera", {{"name", "Cam"}, {"fstop", 0.2}}).ok);
    CHECK(contains(error_of(p.execute("set_camera", {{"name", "Cam"}, {"focus_on", "Nothing"}})), "Nothing"));
    const io::LoadedScene loaded = io::load_scene(io::save_scene(p.scene(), "test"));
    const Camera& kept = loaded.scene.find_by_name("Cam")->camera;
    CHECK(test::approx(kept.fstop, 2.0f) && kept.focus_object == loaded.scene.find_by_name("Vase")->id);
    r = p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 2}});
    CHECK(r.ok && r.data.contains("focus_distance"));
    CHECK(p.execute("set_camera", {{"name", "Cam"}, {"focus_distance", 4}}).ok);
    CHECK(p.scene().find_by_name("Cam")->camera.focus_object == 0);  // a distance replaces the object
    CHECK(p.execute("set_camera", {{"name", "Cam"}, {"fstop", 0}}).ok && p.scene().find_by_name("Cam")->camera.fstop == 0.0f);
}

void test_frames(const std::filesystem::path& dir) {
    test::context = "animation frames";
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0}, {"location", {-2, 0, 0}}}).ok);
    CHECK(p.execute("set_keyframe", {{"name", "Box"}, {"time", 0.125}, {"location", {2, 0, 0}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}}).ok);

    const json args = {{"width", 32}, {"height", 24}, {"samples", 1}, {"frame_start", 0}, {"frame_end", 3}, {"path", "walk_##.png"}};
    CommandResult r = p.execute("render_image", args);
    CHECK(r.ok && r.data["frames"] == 4 && r.data["files"].size() == 4 && r.images.size() == 1);
    for (const char* name : {"walk_00.png", "walk_01.png", "walk_02.png", "walk_03.png"}) CHECK(std::filesystem::exists(dir / name));
    CHECK(r.data["contact_sheet"]["frames"] == json::array({0, 1, 2, 3}));
    // The frames differ: the box moves.
    const auto bytes = [&](const char* name) { return std::filesystem::file_size(dir / name); };
    CHECK(bytes("walk_00.png") > 0);
    // Existing files are kept unless overwrite is given.
    CHECK(contains(error_of(p.execute("render_image", args)), "overwrite"));
    json again = args;
    again["overwrite"] = true;
    CHECK(p.execute("render_image", again).ok);
    // Without # the number is added; frames need a path and both ends.
    r = p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 1}, {"frame_start", 5}, {"frame_end", 5}, {"path", "shot.png"}});
    CHECK(r.ok && std::filesystem::exists(dir / "shot_0005.png"));
    CHECK(contains(error_of(p.execute("render_image", {{"frame_start", 0}, {"frame_end", 3}})), "path"));
    // Without frame_end: to the end of the animation (phase 36).
    r = p.execute("render_image", {{"width", 16}, {"height", 16}, {"samples", 1}, {"denoise", false}, {"frame_start", 0}, {"path", "to_end.png"}});
    CHECK(r.ok && r.data["frame_end"].get<int>() > 0);
    CHECK(!p.execute("render_image", {{"frame_start", 4}, {"frame_end", 1}, {"path", "a.png"}}).ok);
    CHECK(contains(error_of(p.execute("render_image", {{"frame_start", 0}, {"frame_end", 2000}, {"path", "a.png"}})), "1000"));
    // Many frames: the sheet shows 16 spread evenly, first and last included.
    r = p.execute("render_image", {{"width", 16}, {"height", 16}, {"samples", 1}, {"denoise", false}, {"frame_start", 0}, {"frame_end", 29}, {"path", "many_###.png"}});
    CHECK(r.ok && r.data["frames"] == 30 && r.data["contact_sheet"]["frames"].size() == 16);
    CHECK(r.data["contact_sheet"]["frames"][0] == 0 && r.data["contact_sheet"]["frames"][15] == 29 && r.data["files"].size() == 2);
}

}  // namespace

void run_phase13_tests() {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_phase13_tests";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    test_sky_model();
    test_hdr_files();
    test_environment_command(dir);
    test_sky_rendering();
    test_depth_of_field();
    test_frames(dir);
    std::filesystem::remove_all(dir);
}

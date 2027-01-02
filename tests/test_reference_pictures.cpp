// Old scenes look the same after a change to the renderer: the scenes in tests/reference are opened and rendered as they
// were when their pictures were made, and compared with those. The random numbers are seeded per pixel, so the grain
// repeats too, and only compilers differ a little: means of 8 x 8 blocks are compared, each color by itself.
//
// A picture that no longer fits is written to build/reference-failures, with the differences beside it. SHAPEWORD_UPDATE_REFERENCES=1 makes the pictures anew, which the commit has to give a reason for.
// See tests/reference/README.md.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <glm/common.hpp>
#include <glm/vec3.hpp>

#include "check.hpp"
#include "shapeword/io/image.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;

namespace {

constexpr int kWidth = 160, kHeight = 120, kBlock = 8, kSamples = 64;

// How far the picture may be off, in levels (0 to 255): the mean of a block, and that of the whole picture. Where light
// goes on through glass or fog or from wall to wall, the last digit of a number decides where a path ends, so that another
// compiler gives other grain there; then the whole picture says what a block cannot.
struct Kept {
    const char* name;
    double block, whole;
};
// Clang against MSVC, 2027-01-02: glass 4.9 and 0.06, volumes 2.0 and 0.05, room 2.1 and 0.16, all others below 0.02.
constexpr double kBlockOff = 0.9, kWholeOff = 0.15;
constexpr Kept kScenes[] = {{"shapes", kBlockOff, kWholeOff}, {"glass", 8.0, kWholeOff}, {"patterns", kBlockOff, kWholeOff}, {"nodes", kBlockOff, kWholeOff},
                            {"maps", kBlockOff, kWholeOff},   {"volumes", 4.0, kWholeOff}, {"room", 4.0, 0.22},            {"hair", kBlockOff, kWholeOff}};

struct Picture {
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgb;
};

struct Difference {
    double worst = 0.0;  // levels, of the blocks' means
    double whole = 0.0;  // of the whole picture's mean
    int x = 0, y = 0;    // of the worst block's upper left corner, in pixels
    bool within(const Kept& limits) const { return worst <= limits.block && whole <= limits.whole; }
};

bool updating() {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t length = 0;
    const bool set = _dupenv_s(&value, &length, "SHAPEWORD_UPDATE_REFERENCES") == 0 && value != nullptr && std::string(value) == "1";
    std::free(value);
    return set;
#else
    const char* value = std::getenv("SHAPEWORD_UPDATE_REFERENCES");
    return value != nullptr && std::string(value) == "1";
#endif
}

std::filesystem::path folder() {
    return std::filesystem::path(SHAPEWORD_SOURCE_DIR) / "tests" / "reference";
}

std::vector<std::uint8_t> read(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void write(const std::filesystem::path& path, const Picture& p) {
    const std::vector<std::uint8_t> png = io::encode_png_rgb(p.width, p.height, p.rgb.data());
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
}

Scene open(const std::string& name) {
    io::LoadedScene loaded = io::load_scene(read(folder() / (name + ".shapeword")));
    CHECK(loaded.warnings.empty());
    ops::evaluate_modifiers(loaded.scene);
    return std::move(loaded.scene);
}

Picture render_as_then(const Scene& scene) {
    render::RenderSettings s;
    s.width = kWidth;
    s.height = kHeight;
    s.samples = kSamples;
    s.adaptive = false;
    s.denoise = false;
    s.max_seconds = 3600.0;
    render::RenderResult r = render::render(scene, s);
    CHECK(r.samples == kSamples && !r.out_of_time);
    return {r.width, r.height, std::move(r.rgb)};
}

Difference compare(const Picture& a, const Picture& b) {
    Difference d;
    std::array<double, 3> sum{};
    int blocks = 0;
    for (int y = 0; y + kBlock <= a.height; y += kBlock) {
        for (int x = 0; x + kBlock <= a.width; x += kBlock) {
            std::array<double, 3> off{};
            for (int v = y; v < y + kBlock; ++v) {
                for (int u = x; u < x + kBlock; ++u) {
                    for (std::size_t c = 0; c < 3; ++c) {
                        const std::size_t i = 3 * (static_cast<std::size_t>(v) * static_cast<std::size_t>(a.width) + static_cast<std::size_t>(u)) + c;
                        off[c] += (static_cast<double>(a.rgb[i]) - static_cast<double>(b.rgb[i])) / (kBlock * kBlock);
                    }
                }
            }
            const double most = std::max({std::abs(off[0]), std::abs(off[1]), std::abs(off[2])});
            for (std::size_t c = 0; c < 3; ++c) sum[c] += off[c];
            ++blocks;
            if (most > d.worst) {
                d.worst = most;
                d.x = x;
                d.y = y;
            }
        }
    }
    d.whole = std::max({std::abs(sum[0]), std::abs(sum[1]), std::abs(sum[2])}) / std::max(blocks, 1);
    return d;
}

// Grey where they are alike, and eight times what the second has more or less than the first.
Picture differences(const Picture& a, const Picture& b) {
    Picture d = a;
    for (std::size_t i = 0; i < d.rgb.size(); ++i) {
        d.rgb[i] = static_cast<std::uint8_t>(std::clamp(128 + 8 * (static_cast<int>(b.rgb[i]) - static_cast<int>(a.rgb[i])), 0, 255));
    }
    return d;
}

// Gives back the pictures it made, by scene.
std::map<std::string, Picture> test_old_scenes() {
    std::map<std::string, Picture> made;
    const bool update = updating();
    const std::filesystem::path failures = std::filesystem::path(SHAPEWORD_SOURCE_DIR) / "build" / "reference-failures";
    for (const Kept& kept_scene : kScenes) {
        const char* const name = kept_scene.name;
        const Picture& now = made[name] = render_as_then(open(name));
        const std::filesystem::path kept = folder() / (std::string(name) + ".png");
        if (update) {
            write(kept, now);
            std::printf("  %s: picture made anew\n", name);
            continue;
        }
        const std::shared_ptr<const Image> image = io::decode_image(read(kept), name);
        CHECK(image->width == kWidth && image->height == kHeight);
        if (image->width != kWidth || image->height != kHeight) continue;
        Picture then{kWidth, kHeight, {}};
        for (std::size_t i = 0; i < image->rgba.size(); ++i) {
            if (i % 4 != 3) then.rgb.push_back(image->rgba[i]);
        }
        const Difference d = compare(then, now);
        std::printf("  %s: blocks %.3f levels apart at most, the whole %.3f\n", name, d.worst, d.whole);
        CHECK(d.within(kept_scene));
        if (d.within(kept_scene)) continue;
        std::filesystem::create_directories(failures);
        write(failures / (std::string(name) + "-now.png"), now);
        write(failures / (std::string(name) + "-difference.png"), differences(then, now));
        std::fprintf(stderr, "    the scene '%s' no longer looks as it did: worst at x %d to %d, y %d to %d, by %.2f levels (the whole picture by %.2f); see %s\n", name, d.x, d.x + kBlock - 1, d.y,
                     d.y + kBlock - 1, d.worst, d.whole, failures.string().c_str());
    }
    return made;
}

// It would see 2% more light from one material.
void test_small_change_is_seen(const std::map<std::string, Picture>& made) {
    for (const auto& [name, object] : {std::pair{"shapes", "Ball"}, std::pair{"shapes", "Ground"}, std::pair{"nodes", "Ground"}, std::pair{"glass", "Ground"},
                                       std::pair{"volumes", "Ground"}, std::pair{"volumes", "Wall"}, std::pair{"room", "Back wall"}, std::pair{"room", "Floor"}}) {
        Scene scene = open(name);
        scene.find(scene.find_by_name(object)->id)->material.base_color *= 1.02f;
        const Difference d = compare(made.at(name), render_as_then(scene));
        std::printf("  %s, '%s' 2%% brighter: blocks %.3f levels at most, the whole %.3f\n", name, object, d.worst, d.whole);
        const auto limits = std::find_if(std::begin(kScenes), std::end(kScenes), [&, scene_name = std::string(name)](const Kept& k) { return scene_name == k.name; });
        CHECK(!d.within(*limits));
    }
}

}  // namespace

void run_reference_picture_tests() {
    test_small_change_is_seen(test_old_scenes());
}

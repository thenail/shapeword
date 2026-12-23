// Render benchmark: shapeword_bench scene.shapeword [--samples N] [--width W] [--height H]
//                   [--fixed] [--raw] [--gpu] [--repeat N] [--threads N] [--out picture.png]
// Renders a saved scene through its active camera and prints the time, the samples taken and paths
// per second, so changes to the path tracer can be measured on real scenes. --fixed turns adaptive
// sampling off (every pixel gets every sample), --raw turns the denoiser off, --gpu renders on the
// graphics card (Vulkan).

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "shapeword/io/png.hpp"
#include "shapeword/io/scene_file.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: shapeword_bench scene.shapeword [--samples N] [--width W] [--height H] [--fixed] [--raw] [--gpu] [--repeat N] [--threads N] [--out file.png]\n");
        return 2;
    }
    render::RenderSettings settings;
    settings.width = 640;
    settings.height = 480;
    settings.max_seconds = 3600.0;
    int repeat = 1;
    std::string out;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const auto next = [&] { return i + 1 < argc ? std::atoi(argv[++i]) : 0; };
        if (a == "--samples") settings.samples = next();
        else if (a == "--width") settings.width = next();
        else if (a == "--height") settings.height = next();
        else if (a == "--fixed") settings.adaptive = false;
        else if (a == "--raw") settings.denoise = false;
        else if (a == "--gpu") settings.device = shapeword::render::RenderDevice::Gpu;
        else if (a == "--repeat") repeat = next();
        else if (a == "--threads") settings.threads = static_cast<unsigned>(next());
        else if (a == "--out" && i + 1 < argc) out = argv[++i];
    }
    std::ifstream in(argv[1], std::ios::binary);
    const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (bytes.empty()) {
        std::fprintf(stderr, "cannot read %s\n", argv[1]);
        return 1;
    }
    io::LoadedScene loaded = io::load_scene(bytes);
    ops::evaluate_modifiers(loaded.scene);
    render::RenderResult r;
    double best = 1e30;
    for (int k = 0; k < repeat; ++k) {
        r = render::render(loaded.scene, settings);
        best = std::min(best, r.seconds);
    }
    const double paths = r.average_samples * r.width * r.height;
    std::printf("%.2f s  %.1f avg samples  %.2f M paths/s  %zu triangles  on %s\n", best, r.average_samples, paths / best / 1e6, r.triangles,
                r.device.c_str());
    if (!r.gpu_note.empty()) std::printf("%s\n", r.gpu_note.c_str());
    if (!out.empty()) {
        const std::vector<std::uint8_t> png = io::encode_png_rgb(r.width, r.height, r.rgb.data());
        std::ofstream(out, std::ios::binary).write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    }
    return 0;
}

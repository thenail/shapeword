// The filter of Open Image Denoise 2 for HDR color with surface color and normal: a U-Net with five levels, 3 x 3
// convolutions and ReLU after each. The layers, the color curve and the exposure follow its published source, so the
// pictures match the library's.

#include "network.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <map>
#include <string>
#include <thread>

#ifdef SHAPEWORD_NETWORK_WEIGHTS

#include "network_weights.h"

#if defined(_M_X64) || defined(__x86_64__)
#define SHAPEWORD_AVX2 1
#include <immintrin.h>
#ifdef _MSC_VER
#include <intrin.h>
#define SHAPEWORD_TARGET_AVX2
#else
#define SHAPEWORD_TARGET_AVX2 __attribute__((target("avx2,fma")))
#endif
#endif

namespace shapeword::render::detail {
namespace {

constexpr int kLanes = 16;  // output channels worked out together

struct Conv {
    int in = 0, out = 0;
    std::vector<float> weights;  // per group of kLanes outputs: 3 rows, 3 columns, `in` inputs, kLanes outputs
    std::vector<float> bias;     // filled up to a multiple of kLanes
};

struct Network {
    std::map<std::string, Conv> layers;
};

float from_half(std::uint16_t h) {
    const int exponent = (h >> 10) & 31, fraction = h & 1023;
    float v = exponent == 0 ? std::ldexp(static_cast<float>(fraction), -24) : std::ldexp(static_cast<float>(fraction + 1024), exponent - 25);
    return (h & 0x8000) != 0 ? -v : v;
}

// Reads the weights out of the program: Intel's "tza" format, a table of named tensors of 16-bit floats.
Network read_network() {
    std::vector<std::uint8_t> file;
    file.reserve(sizeof kNetworkWeights);
    for (const std::uint64_t word : kNetworkWeights) {
        for (int shift = 56; shift >= 0; shift -= 8) file.push_back(static_cast<std::uint8_t>(word >> shift));
    }
    const auto number = [&](std::size_t at, int bytes) {
        std::uint64_t v = 0;
        for (int k = bytes - 1; k >= 0; --k) v = v << 8 | file.at(at + static_cast<std::size_t>(k));
        return static_cast<std::size_t>(v);
    };
    Network network;
    std::size_t at = number(4, 8);
    const std::size_t count = number(at, 4);
    at += 4;
    for (std::size_t t = 0; t < count; ++t) {
        const std::size_t length = number(at, 2);
        const std::string name(reinterpret_cast<const char*>(file.data() + at + 2), length);
        at += 2 + length;
        const std::size_t dimensions = file.at(at++);
        std::array<int, 4> size{1, 1, 1, 1};
        for (std::size_t d = 0; d < dimensions; ++d) size.at(d) = static_cast<int>(number(at + 4 * d, 4));
        at += 5 * dimensions + 1;  // the sizes, a letter for each, and one for the type
        const std::size_t data = number(at, 8);
        at += 8;
        const auto value = [&](std::size_t k) { return from_half(static_cast<std::uint16_t>(number(data + 2 * k, 2))); };
        const std::size_t dot = name.find('.');
        Conv& conv = network.layers[name.substr(0, dot)];
        const int groups = (size[0] + kLanes - 1) / kLanes;
        if (name.substr(dot) == ".bias") {
            conv.bias.assign(static_cast<std::size_t>(groups * kLanes), 0.0f);
            for (int o = 0; o < size[0]; ++o) conv.bias[static_cast<std::size_t>(o)] = value(static_cast<std::size_t>(o));
            continue;
        }
        conv.out = size[0];
        conv.in = size[1];
        conv.weights.assign(static_cast<std::size_t>(groups * 9 * conv.in * kLanes), 0.0f);
        for (int o = 0; o < conv.out; ++o) {
            for (int i = 0; i < conv.in; ++i) {
                for (int k = 0; k < 9; ++k) {
                    conv.weights[static_cast<std::size_t>(((o / kLanes * 9 + k) * conv.in + i) * kLanes + o % kLanes)] = value(static_cast<std::size_t>((o * conv.in + i) * 9 + k));
                }
            }
        }
    }
    return network;
}

const Network& network() {
    static const Network n = read_network();
    return n;
}

// Rows of pixels with all channels of a pixel side by side, and one pixel of zeros on either side.
struct Rows {
    int first = 0, count = 0, width = 0, channels = 0;
    std::vector<float> data;
    std::vector<float> zeros;
    Rows() = default;
    Rows(int first_, int count_, int width_, int channels_)
        : first(first_), count(count_), width(width_), channels(channels_),
          data(static_cast<std::size_t>(count_) * static_cast<std::size_t>((width_ + 2) * channels_), 0.0f),
          zeros(static_cast<std::size_t>((width_ + 2) * channels_), 0.0f) {}
    float* row(int y) { return data.data() + static_cast<std::ptrdiff_t>(y - first) * (width + 2) * channels + channels; }
    const float* row(int y) const {
        if (y < first || y >= first + count) return zeros.data() + channels;
        return data.data() + static_cast<std::ptrdiff_t>(y - first) * (width + 2) * channels + channels;
    }
};

// One group of outputs for `Pixels` neighboring pixels. `above`, `here`, `below` point at the pixel to the left of the first.
template <int Pixels>
void convolve_plain(const float* const source[3], int in, const float* weights, const float* bias, float* out, int out_step) {
    float sum[Pixels][kLanes];
    for (int p = 0; p < Pixels; ++p) std::memcpy(sum[p], bias, sizeof sum[p]);
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3 * in; ++k, weights += kLanes) {
            for (int p = 0; p < Pixels; ++p) {
                const float v = source[r][p * in + k];
                for (int l = 0; l < kLanes; ++l) sum[p][l] += v * weights[l];
            }
        }
    }
    for (int p = 0; p < Pixels; ++p) {
        for (int l = 0; l < kLanes; ++l) out[p * out_step + l] = std::max(sum[p][l], 0.0f);
    }
}

#ifdef SHAPEWORD_AVX2
bool has_avx2() {
#ifdef _MSC_VER
    int info[4];
    __cpuid(info, 0);
    if (info[0] < 7) return false;
    __cpuid(info, 1);
    const bool fma = (info[2] >> 12) & 1, saves = (info[2] >> 27) & 1;  // the system keeps the wide registers
    if (!fma || !saves || (_xgetbv(0) & 6) != 6) return false;
    __cpuidex(info, 7, 0);
    return (info[1] >> 5) & 1;
#else
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#endif
}

SHAPEWORD_TARGET_AVX2 void convolve_six(const float* const source[3], int in, const float* weights, const float* bias, float* out, int out_step) {
    const __m256 low = _mm256_loadu_ps(bias), high = _mm256_loadu_ps(bias + 8);
    __m256 a0 = low, a1 = low, a2 = low, a3 = low, a4 = low, a5 = low;
    __m256 b0 = high, b1 = high, b2 = high, b3 = high, b4 = high, b5 = high;
    const std::ptrdiff_t step = in;
    for (int r = 0; r < 3; ++r) {
        const float* s = source[r];
        const float* const end = s + 3 * step;
        for (; s != end; ++s, weights += kLanes) {
            const __m256 wl = _mm256_loadu_ps(weights), wh = _mm256_loadu_ps(weights + 8);
            __m256 v = _mm256_broadcast_ss(s);
            a0 = _mm256_fmadd_ps(v, wl, a0);
            b0 = _mm256_fmadd_ps(v, wh, b0);
            v = _mm256_broadcast_ss(s + step);
            a1 = _mm256_fmadd_ps(v, wl, a1);
            b1 = _mm256_fmadd_ps(v, wh, b1);
            v = _mm256_broadcast_ss(s + 2 * step);
            a2 = _mm256_fmadd_ps(v, wl, a2);
            b2 = _mm256_fmadd_ps(v, wh, b2);
            v = _mm256_broadcast_ss(s + 3 * step);
            a3 = _mm256_fmadd_ps(v, wl, a3);
            b3 = _mm256_fmadd_ps(v, wh, b3);
            v = _mm256_broadcast_ss(s + 4 * step);
            a4 = _mm256_fmadd_ps(v, wl, a4);
            b4 = _mm256_fmadd_ps(v, wh, b4);
            v = _mm256_broadcast_ss(s + 5 * step);
            a5 = _mm256_fmadd_ps(v, wl, a5);
            b5 = _mm256_fmadd_ps(v, wh, b5);
        }
    }
    const __m256 zero = _mm256_setzero_ps();
    const __m256 lows[6] = {a0, a1, a2, a3, a4, a5}, highs[6] = {b0, b1, b2, b3, b4, b5};
    for (int p = 0; p < 6; ++p) {
        _mm256_storeu_ps(out + p * out_step, _mm256_max_ps(lows[p], zero));
        _mm256_storeu_ps(out + p * out_step + 8, _mm256_max_ps(highs[p], zero));
    }
    _mm256_zeroupper();
}

SHAPEWORD_TARGET_AVX2 void convolve_one(const float* const source[3], int in, const float* weights, const float* bias, float* out, int /*out_step*/) {
    __m256 a = _mm256_loadu_ps(bias), b = _mm256_loadu_ps(bias + 8);
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3 * in; ++k, weights += kLanes) {
            const __m256 v = _mm256_broadcast_ss(source[r] + k);
            a = _mm256_fmadd_ps(v, _mm256_loadu_ps(weights), a);
            b = _mm256_fmadd_ps(v, _mm256_loadu_ps(weights + 8), b);
        }
    }
    _mm256_storeu_ps(out, _mm256_max_ps(a, _mm256_setzero_ps()));
    _mm256_storeu_ps(out + 8, _mm256_max_ps(b, _mm256_setzero_ps()));
    _mm256_zeroupper();
}
#endif

using Kernel = void (*)(const float* const[3], int, const float*, const float*, float*, int);

void convolve_row(const Conv& conv, const Rows& source, int y, float* out) {
    static const std::array<Kernel, 2> kernels = [] {
#ifdef SHAPEWORD_AVX2
        if (has_avx2()) return std::array<Kernel, 2>{convolve_six, convolve_one};
#endif
        return std::array<Kernel, 2>{convolve_plain<6>, convolve_plain<1>};
    }();
    const float* const rows[3] = {source.row(y - 1), source.row(y), source.row(y + 1)};
    for (int group = 0; group * kLanes < conv.out; ++group) {
        const float* const weights = conv.weights.data() + static_cast<std::ptrdiff_t>(group) * 9 * conv.in * kLanes;
        const float* const bias = conv.bias.data() + group * kLanes;
        const int here = std::min(kLanes, conv.out - group * kLanes);
        for (int x = 0; x < source.width;) {
            const int pixels = source.width - x >= 6 ? 6 : 1;
            const float* const from[3] = {rows[0] + (x - 1) * conv.in, rows[1] + (x - 1) * conv.in, rows[2] + (x - 1) * conv.in};
            const Kernel kernel = kernels[pixels == 6 ? 0 : 1];
            float* const to = out + x * conv.out + group * kLanes;
            if (here == kLanes) {
                kernel(from, conv.in, weights, bias, to, conv.out);
            } else {
                float whole[6 * kLanes];
                kernel(from, conv.in, weights, bias, whole, kLanes);
                for (int p = 0; p < pixels; ++p) std::copy_n(whole + p * kLanes, here, to + p * conv.out);
            }
            x += pixels;
        }
    }
}

// Runs `work` for bands of about `band` of `rows` rows, on all threads.
void in_bands(int rows, int band, int threads, const std::function<void(int, int)>& work) {
    const int bands = (rows + band - 1) / band;
    std::atomic<int> next{0};
    const auto run = [&] {
        for (int b = next++; b < bands; b = next++) work(b * band, std::min(rows, (b + 1) * band));
    };
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    threads = 1;  // a page without threads has just the one: starting a std::thread there throws
#endif
    std::vector<std::thread> others;
    for (int t = 1; t < std::min(threads, bands); ++t) others.emplace_back(run);
    run();
    for (std::thread& t : others) t.join();
}

// The convolutions one after another for the output rows `from` to `to` only: each layer works out the rows that the
// next one needs, so that the many channels at full size never have to be kept for the whole picture.
Rows through(const std::vector<const Conv*>& layers, int from, int to, int width, int height, const std::function<void(int, float*)>& fill) {
    const int n = static_cast<int>(layers.size());
    const auto range = [&](int layer) { return std::pair(std::max(from - (n - layer), 0), std::min(to + (n - layer), height)); };
    auto [a, b] = range(0);
    Rows source(a, b - a, width, layers.front()->in);
    for (int y = a; y < b; ++y) fill(y, source.row(y));
    for (int k = 0; k < n; ++k) {
        const auto [c, d] = range(k + 1);
        Rows next(c, d - c, width, layers[static_cast<std::size_t>(k)]->out);
        for (int y = c; y < d; ++y) convolve_row(*layers[static_cast<std::size_t>(k)], source, y, next.row(y));
        source = std::move(next);
    }
    return source;
}

// Open Image Denoise's curve from light to the values the network sees, and back.
float curve(float y) {
    if (y <= 1.57945760e-06f) return 1.41283765e+03f * y;
    if (y <= 3.22087631e-02f) return 1.64593172e+00f * std::pow(y, 4.31384981e-01f) - 2.94139609e-03f;
    return 1.92653254e-01f * std::log(y + 6.26026094e-03f) + 9.98620152e-01f;
}
float curve_back(float x) {
    if (x <= 2.23151711e-03f) return x / 1.41283765e+03f;
    if (x <= 3.70974749e-01f) return std::pow((x + 2.94139609e-03f) / 1.64593172e+00f, 1.0f / 4.31384981e-01f);
    return std::exp((x - 9.98620152e-01f) / 1.92653254e-01f) - 6.26026094e-03f;
}

float finite(float v, float low, float high) { return std::isnan(v) ? 0.0f : std::clamp(v, low, high); }

// What brings the picture to a middling brightness: from the mean of the logarithms of blocks of it.
float exposure_for(const DenoiseInput& in) {
    const std::int64_t w = in.width, h = in.height, across = (w + 15) / 16, down = (h + 15) / 16;
    double sum = 0.0;
    int count = 0;
    for (std::int64_t j = 0; j < down; ++j) {
        for (std::int64_t i = 0; i < across; ++i) {
            const std::int64_t y0 = j * h / down, y1 = (j + 1) * h / down, x0 = i * w / across, x1 = (i + 1) * w / across;
            double light = 0.0;
            for (std::int64_t y = y0; y < y1; ++y) {
                for (std::int64_t x = x0; x < x1; ++x) {
                    const glm::vec3& c = in.color[static_cast<std::size_t>(y * w + x)];
                    constexpr float most = std::numeric_limits<float>::max();
                    light += 0.212671 * static_cast<double>(finite(c.r, 0.0f, most)) + 0.715160 * static_cast<double>(finite(c.g, 0.0f, most)) + 0.072169 * static_cast<double>(finite(c.b, 0.0f, most));
                }
            }
            light /= static_cast<double>((y1 - y0) * (x1 - x0));
            if (light > 1e-8) {
                sum += std::log2(light);
                ++count;
            }
        }
    }
    return count > 0 ? static_cast<float>(0.18 / std::exp2(sum / count)) : 1.0f;
}

}  // namespace

std::vector<glm::vec3> denoise_with_network(const DenoiseInput& in) {
    const std::size_t pixels = static_cast<std::size_t>(std::max(in.width, 0)) * static_cast<std::size_t>(std::max(in.height, 0));
    if (pixels == 0 || in.color.size() != pixels || in.albedo.size() != pixels || in.normal.size() != pixels) return {};
    const auto layer = [](const char* name) { return &network().layers.at(name); };
    const int width = (in.width + 15) / 16 * 16, height = (in.height + 15) / 16 * 16;  // halved four times
    const float exposure = exposure_for(in), most = curve(65504.0f);

    // One row of what the network sees: light, surface color and normal; black beyond the picture.
    Rows seen(0, height, width, 9);
    in_bands(in.height, 16, in.threads, [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            float* p = seen.row(y);
            for (int x = 0; x < in.width; ++x, p += 9) {
                const std::size_t i = static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(x);
                for (int k = 0; k < 3; ++k) {
                    p[k] = curve(finite(in.color[i][k] * exposure, 0.0f, std::numeric_limits<float>::max())) / most;
                    p[3 + k] = finite(in.albedo[i][k], 0.0f, 1.0f);
                    p[6 + k] = finite(in.normal[i][k], -1.0f, 1.0f) * 0.5f + 0.5f;
                }
            }
        }
    });

    // Down: convolve, then keep the largest of each 2 x 2 pixels.
    const std::vector<std::vector<const Conv*>> down = {{layer("enc_conv0"), layer("enc_conv1")}, {layer("enc_conv2")}, {layer("enc_conv3")}, {layer("enc_conv4")}};
    std::vector<Rows> pools;
    for (std::size_t level = 0; level < down.size(); ++level) {
        const Rows& source = level == 0 ? seen : pools.back();
        const int w = source.width, h = source.count, channels = down[level].back()->out;
        Rows pool(0, h / 2, w / 2, channels);
        in_bands(h / 2, 12, in.threads, [&](int from, int to) {
            const Rows full = through(down[level], 2 * from, 2 * to, w, h, [&](int y, float* row) { std::copy_n(source.row(y), w * source.channels, row); });
            for (int y = from; y < to; ++y) {
                const float *a = full.row(2 * y), *b = full.row(2 * y + 1);
                float* out = pool.row(y);
                for (int x = 0; x < w / 2; ++x, a += 2 * channels, b += 2 * channels, out += channels) {
                    for (int c = 0; c < channels; ++c) out[c] = std::max(std::max(a[c], a[c + channels]), std::max(b[c], b[c + channels]));
                }
            }
        });
        pools.push_back(std::move(pool));
    }
    Rows small(0, pools[3].count, pools[3].width, 96);
    in_bands(small.count, 6, in.threads, [&](int from, int to) {
        const Rows done = through({layer("enc_conv5a"), layer("enc_conv5b")}, from, to, small.width, small.count, [&](int y, float* row) { std::copy_n(pools[3].row(y), small.width * 80, row); });
        for (int y = from; y < to; ++y) std::copy_n(done.row(y), small.width * 96, small.row(y));
    });

    // Up again: each pixel becomes 2 x 2, beside what the same size held on the way down.
    std::vector<glm::vec3> result(pixels);
    const std::vector<std::vector<const Conv*>> up = {{layer("dec_conv4a"), layer("dec_conv4b")}, {layer("dec_conv3a"), layer("dec_conv3b")},
                                                      {layer("dec_conv2a"), layer("dec_conv2b")}, {layer("dec_conv1a"), layer("dec_conv1b"), layer("dec_conv0")}};
    for (std::size_t level = 0; level < up.size(); ++level) {
        const bool last = level == 3;
        const Rows& beside = last ? seen : pools[2 - level];
        const int w = beside.width, h = beside.count, channels = small.channels;
        Rows next = last ? Rows() : Rows(0, h, w, up[level].back()->out);
        in_bands(h, 24, in.threads, [&](int from, int to) {
            const Rows done = through(up[level], from, to, w, h, [&](int y, float* row) {
                const float *a = small.row(y / 2), *b = beside.row(y);
                for (int x = 0; x < w; ++x, b += beside.channels) {
                    row = std::copy_n(a + x / 2 * channels, channels, row);
                    row = std::copy_n(b, beside.channels, row);
                }
            });
            for (int y = from; y < to; ++y) {
                const float* row = done.row(y);
                if (!last) {
                    std::copy_n(row, w * done.channels, next.row(y));
                } else if (y < in.height) {
                    for (int x = 0; x < in.width; ++x) {
                        glm::vec3& out = result[static_cast<std::size_t>(y) * static_cast<std::size_t>(in.width) + static_cast<std::size_t>(x)];
                        for (int k = 0; k < 3; ++k) out[k] = finite(curve_back(finite(row[3 * x + k], 0.0f, 1.0f) * most) / exposure, 0.0f, std::numeric_limits<float>::max());
                    }
                }
            }
        });
        if (!last) {
            small = std::move(next);
            pools.pop_back();
        }
    }
    return result;
}

}  // namespace shapeword::render::detail

#else

namespace shapeword::render::detail {

std::vector<glm::vec3> denoise_with_network(const DenoiseInput&) { return {}; }

}  // namespace shapeword::render::detail

#endif

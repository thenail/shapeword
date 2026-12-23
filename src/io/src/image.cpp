#include "shapeword/io/image.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>

#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_HDR
#define STBI_NO_STDIO
#define STBI_NO_FAILURE_STRINGS
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

namespace shapeword::io {

std::shared_ptr<const Image> decode_image(std::vector<std::uint8_t> file, std::string source) {
    static constexpr std::uint8_t kPng[] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    static constexpr std::uint8_t kJpeg[] = {0xFF, 0xD8, 0xFF};
    auto image = std::make_shared<Image>();
    if (file.size() >= sizeof kPng && std::memcmp(file.data(), kPng, sizeof kPng) == 0) {
        image->mime_type = "image/png";
    } else if (file.size() >= sizeof kJpeg && std::memcmp(file.data(), kJpeg, sizeof kJpeg) == 0) {
        image->mime_type = "image/jpeg";
    } else {
        throw std::invalid_argument("'" + source + "' is not a PNG or JPEG image");
    }
    if (file.size() > kMaxImageFileBytes) throw std::invalid_argument("'" + source + "' is larger than 64 MB");

    const int length = static_cast<int>(file.size());
    int width = 0, height = 0, channels = 0;
    if (!stbi_info_from_memory(file.data(), length, &width, &height, &channels)) {
        throw std::invalid_argument("'" + source + "' could not be read as an image");
    }
    if (width <= 0 || height <= 0 || width > kMaxImageSide || height > kMaxImageSide) {
        throw std::invalid_argument("'" + source + "' is " + std::to_string(width) + " x " + std::to_string(height) +
                                    " pixels; images may be at most 8192 on a side");
    }
    stbi_uc* pixels = stbi_load_from_memory(file.data(), length, &width, &height, &channels, 4);
    if (pixels == nullptr) throw std::invalid_argument("'" + source + "' is damaged and could not be decoded");
    image->width = width;
    image->height = height;
    image->rgba.assign(pixels, pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    stbi_image_free(pixels);
    image->encoded = std::move(file);
    image->source = std::move(source);
    return image;
}

namespace {

float srgb_to_linear(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

// Halves the picture until it is at most kMaxSkyWidth wide, averaging 2 x 2 pixels.
void shrink_sky(SkyImage& image) {
    while (image.width > kMaxSkyWidth && image.height >= 2) {
        const int w = image.width / 2, h = image.height / 2;
        std::vector<float> out(static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 3);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                for (int c = 0; c < 3; ++c) {
                    float sum = 0.0f;
                    for (int dy = 0; dy < 2; ++dy) {
                        for (int dx = 0; dx < 2; ++dx) {
                            sum += image.rgb[((static_cast<std::size_t>(2 * y + dy) * static_cast<std::size_t>(image.width)) +
                                              static_cast<std::size_t>(2 * x + dx)) * 3 + static_cast<std::size_t>(c)];
                        }
                    }
                    out[(static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 3 + static_cast<std::size_t>(c)] = sum * 0.25f;
                }
            }
        }
        image.rgb = std::move(out);
        image.width = w;
        image.height = h;
    }
}

}  // namespace

std::shared_ptr<const SkyImage> decode_sky_image(std::vector<std::uint8_t> file, std::string source) {
    static constexpr char kRadiance[] = "#?RADIANCE";
    static constexpr char kRgbe[] = "#?RGBE";
    const bool hdr = (file.size() >= 10 && std::memcmp(file.data(), kRadiance, 10) == 0) ||
                     (file.size() >= 6 && std::memcmp(file.data(), kRgbe, 6) == 0);
    auto sky = std::make_shared<SkyImage>();
    if (hdr) {
        if (file.size() > kMaxSkyFileBytes) throw std::invalid_argument("'" + source + "' is larger than 256 MB");
        const int length = static_cast<int>(file.size());
        int width = 0, height = 0, channels = 0;
        if (!stbi_info_from_memory(file.data(), length, &width, &height, &channels)) {
            throw std::invalid_argument("'" + source + "' could not be read as a Radiance HDR image");
        }
        if (width <= 0 || height <= 0 || width > 16384 || height > 8192 ||
            static_cast<long long>(width) * height > 8192LL * 4096LL) {
            throw std::invalid_argument("'" + source + "' is " + std::to_string(width) + " x " + std::to_string(height) +
                                        " pixels; panoramas may be at most 8192 x 4096");
        }
        float* pixels = stbi_loadf_from_memory(file.data(), length, &width, &height, &channels, 3);
        if (pixels == nullptr) throw std::invalid_argument("'" + source + "' is damaged and could not be decoded");
        sky->width = width;
        sky->height = height;
        sky->rgb.assign(pixels, pixels + static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3);
        stbi_image_free(pixels);
        for (float& v : sky->rgb) v = std::isfinite(v) ? std::clamp(v, 0.0f, 1e6f) : 0.0f;
    } else {
        // A PNG or JPEG panorama: sRGB colors, so no brighter than white.
        const std::shared_ptr<const Image> image = decode_image(file, source);
        sky->width = image->width;
        sky->height = image->height;
        sky->rgb.resize(static_cast<std::size_t>(image->width) * static_cast<std::size_t>(image->height) * 3);
        float table[256];
        for (int i = 0; i < 256; ++i) table[i] = srgb_to_linear(static_cast<float>(i) / 255.0f);
        for (std::size_t i = 0, n = sky->rgb.size() / 3; i < n; ++i) {
            for (std::size_t c = 0; c < 3; ++c) sky->rgb[i * 3 + c] = table[image->rgba[i * 4 + c]];
        }
    }
    shrink_sky(*sky);
    sky->encoded = std::move(file);
    sky->source = std::move(source);
    return sky;
}

std::vector<std::uint8_t> inflate_zlib(const std::uint8_t* data, std::size_t size, std::size_t expected) {
    if (size > static_cast<std::size_t>(INT32_MAX) || expected > static_cast<std::size_t>(INT32_MAX)) {
        throw std::invalid_argument("compressed data is too large");
    }
    std::vector<std::uint8_t> out(expected);
    const int written = stbi_zlib_decode_buffer(reinterpret_cast<char*>(out.data()), static_cast<int>(expected),
                                                reinterpret_cast<const char*>(data), static_cast<int>(size));
    if (written < 0 || static_cast<std::size_t>(written) != expected) throw std::invalid_argument("compressed data is damaged");
    return out;
}

std::vector<std::uint8_t> inflate_raw(const std::uint8_t* data, std::size_t size, std::size_t expected) {
    if (size > static_cast<std::size_t>(INT32_MAX) || expected > static_cast<std::size_t>(INT32_MAX)) {
        throw std::invalid_argument("compressed data is too large");
    }
    std::vector<std::uint8_t> out(expected);
    if (expected == 0) return out;
    const int written = stbi_zlib_decode_noheader_buffer(reinterpret_cast<char*>(out.data()), static_cast<int>(expected),
                                                         reinterpret_cast<const char*>(data), static_cast<int>(size));
    if (written < 0 || static_cast<std::size_t>(written) != expected) throw std::invalid_argument("compressed data is damaged");
    return out;
}

}  // namespace shapeword::io

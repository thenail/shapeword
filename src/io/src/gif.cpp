#include "shapeword/io/gif.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unordered_map>

namespace shapeword::io {
namespace {

// A 6x6x6 color cube (equal steps, so greys stay grey) and a 40-step grey ramp for the many
// near-grey pixels of renders (floors, walls, studio backgrounds): 256 colors.
constexpr int kRed = 6, kGreen = 6, kBlue = 6;
constexpr int kCube = kRed * kGreen * kBlue, kGreys = 40;
constexpr float kGreyChroma = 10.0f;  // pixels whose channels differ less than this use the grey ramp
constexpr int kMinCodeSize = 8;

// 4x4 Bayer thresholds in [0, 1).
constexpr float kBayer[4][4] = {{0.0f / 16, 8.0f / 16, 2.0f / 16, 10.0f / 16},
                                {12.0f / 16, 4.0f / 16, 14.0f / 16, 6.0f / 16},
                                {3.0f / 16, 11.0f / 16, 1.0f / 16, 9.0f / 16},
                                {15.0f / 16, 7.0f / 16, 13.0f / 16, 5.0f / 16}};

int quantize(float value, int levels, float threshold) {
    const float scaled = value / 255.0f * static_cast<float>(levels - 1) + threshold;
    return std::clamp(static_cast<int>(scaled), 0, levels - 1);
}

class BitWriter {
public:
    explicit BitWriter(std::vector<std::uint8_t>& out) : out_(out) {}
    void write(std::uint32_t code, int size) {
        bits_ |= code << count_;
        count_ += size;
        while (count_ >= 8) {
            put(static_cast<std::uint8_t>(bits_ & 0xffu));
            bits_ >>= 8;
            count_ -= 8;
        }
    }
    void finish() {
        if (count_ > 0) put(static_cast<std::uint8_t>(bits_ & 0xffu));
        bits_ = 0;
        count_ = 0;
        flush();
        out_.push_back(0);  // block terminator
    }

private:
    void put(std::uint8_t byte) {
        block_.push_back(byte);
        if (block_.size() == 255) flush();
    }
    void flush() {
        if (block_.empty()) return;
        out_.push_back(static_cast<std::uint8_t>(block_.size()));
        out_.insert(out_.end(), block_.begin(), block_.end());
        block_.clear();
    }
    std::vector<std::uint8_t>& out_;
    std::vector<std::uint8_t> block_;
    std::uint32_t bits_ = 0;
    int count_ = 0;
};

void put16(std::ofstream& f, int value) {
    f.put(static_cast<char>(value & 0xff));
    f.put(static_cast<char>((value >> 8) & 0xff));
}

}  // namespace

std::vector<std::uint8_t> gif_lzw(const std::vector<std::uint8_t>& indices) {
    std::vector<std::uint8_t> out;
    BitWriter bits(out);
    constexpr std::uint32_t clear = 1u << kMinCodeSize, end = clear + 1;
    std::unordered_map<std::uint32_t, std::uint32_t> table;
    table.reserve(8192);
    int size = kMinCodeSize + 1;
    std::uint32_t last = end;  // the highest code in use
    bits.write(clear, size);
    if (indices.empty()) {
        bits.write(end, size);
        bits.finish();
        return out;
    }
    std::uint32_t current = indices[0];
    for (std::size_t i = 1; i < indices.size(); ++i) {
        const std::uint32_t key = (current << 8) | indices[i];
        if (const auto it = table.find(key); it != table.end()) {
            current = it->second;
            continue;
        }
        bits.write(current, size);
        table.emplace(key, ++last);
        if (last >= (1u << size)) ++size;
        if (last == 4095) {  // the table is full: start over
            bits.write(clear, size);
            table.clear();
            size = kMinCodeSize + 1;
            last = end;
        }
        current = indices[i];
    }
    bits.write(current, size);
    bits.write(end, size);
    bits.finish();
    return out;
}

GifWriter::GifWriter(const std::filesystem::path& path, int width, int height, double fps, int max_side)
    : path_(path), width_(width), height_(height) {
    if (width < 1 || height < 1) throw std::invalid_argument("a GIF needs a size");
    factor_ = std::max(1, (std::max(width, height) + max_side - 1) / std::max(max_side, 1));
    out_width_ = std::max(1, width / factor_);
    out_height_ = std::max(1, height / factor_);
    // Hundredths of a second; viewers slow anything under 2 down to 10.
    delay_ = std::max(2, static_cast<int>(std::lround(100.0 / std::max(fps, 1.0))));
    temporary_ = path_;
    temporary_ += ".partial";
    file_.open(temporary_, std::ios::binary | std::ios::trunc);
    if (!file_) throw std::runtime_error("could not create the GIF file (is the folder there and writable?)");

    file_.write("GIF89a", 6);
    put16(file_, out_width_);
    put16(file_, out_height_);
    file_.put(static_cast<char>(0xF7));  // global color table of 256 entries, 8-bit color
    file_.put(0);                        // background color
    file_.put(0);                        // square pixels
    for (int i = 0; i < 256; ++i) {
        int r = 0, g = 0, b = 0;
        if (i < kCube) {
            r = (i / (kGreen * kBlue)) * 255 / (kRed - 1);
            g = (i / kBlue % kGreen) * 255 / (kGreen - 1);
            b = (i % kBlue) * 255 / (kBlue - 1);
        } else {
            r = g = b = (i - kCube) * 255 / (kGreys - 1);
        }
        file_.put(static_cast<char>(r));
        file_.put(static_cast<char>(g));
        file_.put(static_cast<char>(b));
    }
    // Loop forever.
    file_.write("\x21\xFF\x0BNETSCAPE2.0\x03\x01\x00\x00\x00", 19);
}

GifWriter::~GifWriter() {
    if (!finished_) {
        file_.close();
        std::error_code error;
        std::filesystem::remove(temporary_, error);
    }
}

void GifWriter::add_frame(const std::uint8_t* rgb) {
    if (finished_) throw std::logic_error("the GIF is finished");
    std::vector<std::uint8_t> indices(static_cast<std::size_t>(out_width_) * static_cast<std::size_t>(out_height_));
    const float area = static_cast<float>(factor_ * factor_);
    for (int y = 0; y < out_height_; ++y) {
        for (int x = 0; x < out_width_; ++x) {
            float sum[3] = {0.0f, 0.0f, 0.0f};
            for (int dy = 0; dy < factor_; ++dy) {
                for (int dx = 0; dx < factor_; ++dx) {
                    const std::uint8_t* p = rgb + (static_cast<std::size_t>(y * factor_ + dy) * static_cast<std::size_t>(width_) +
                                                   static_cast<std::size_t>(x * factor_ + dx)) * 3;
                    sum[0] += p[0];
                    sum[1] += p[1];
                    sum[2] += p[2];
                }
            }
            const float t = kBayer[y & 3][x & 3];
            const float red = sum[0] / area, green = sum[1] / area, blue = sum[2] / area;
            const float chroma = std::max({red, green, blue}) - std::min({red, green, blue});
            std::uint8_t index;
            if (chroma < kGreyChroma) {
                index = static_cast<std::uint8_t>(kCube + quantize((red + green + blue) / 3.0f, kGreys, t));
            } else {
                const int r = quantize(red, kRed, t), g = quantize(green, kGreen, t), b = quantize(blue, kBlue, t);
                index = static_cast<std::uint8_t>((r * kGreen + g) * kBlue + b);
            }
            indices[static_cast<std::size_t>(y) * static_cast<std::size_t>(out_width_) + static_cast<std::size_t>(x)] = index;
        }
    }
    file_.write("\x21\xF9\x04\x04", 4);  // graphic control: keep the frame (disposal 1)
    put16(file_, delay_);
    file_.put(0);  // no transparent color
    file_.put(0);
    file_.put(0x2C);  // image descriptor
    put16(file_, 0);
    put16(file_, 0);
    put16(file_, out_width_);
    put16(file_, out_height_);
    file_.put(0);
    file_.put(static_cast<char>(kMinCodeSize));
    const std::vector<std::uint8_t> data = gif_lzw(indices);
    file_.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
    if (!file_) throw std::runtime_error("could not write the GIF");
}

void GifWriter::finish() {
    if (finished_) return;
    file_.put(0x3B);
    file_.close();
    if (!file_) throw std::runtime_error("could not write the GIF");
    std::error_code error;
    std::filesystem::rename(temporary_, path_, error);
    if (error) {
        std::filesystem::remove(temporary_, error);
        throw std::runtime_error("could not save the GIF: " + error.message());
    }
    finished_ = true;
}

}  // namespace shapeword::io

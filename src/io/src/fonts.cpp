#include "shapeword/io/fonts.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <optional>
#include <system_error>
#include <tuple>

namespace shapeword::io {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t kMaxFiles = 20000;
constexpr std::uint32_t kMaxNameTable = 1u << 20;

// Reads big-endian numbers from a font file by offset, failing softly past the end.
class FontFile {
public:
    explicit FontFile(const fs::path& path) : in_(path, std::ios::binary) {
        if (in_) {
            in_.seekg(0, std::ios::end);
            size_ = static_cast<std::uint64_t>(in_.tellg());
        }
    }

    bool read(std::uint64_t offset, void* out, std::size_t count) {
        if (!in_ || offset + count > size_) return false;
        in_.seekg(static_cast<std::streamoff>(offset));
        in_.read(static_cast<char*>(out), static_cast<std::streamsize>(count));
        return static_cast<bool>(in_);
    }

    std::optional<std::uint32_t> u32(std::uint64_t offset) {
        std::uint8_t b[4];
        if (!read(offset, b, 4)) return std::nullopt;
        return (std::uint32_t{b[0]} << 24) | (std::uint32_t{b[1]} << 16) | (std::uint32_t{b[2]} << 8) | b[3];
    }

    std::optional<std::uint16_t> u16(std::uint64_t offset) {
        std::uint8_t b[2];
        if (!read(offset, b, 2)) return std::nullopt;
        return static_cast<std::uint16_t>((b[0] << 8) | b[1]);
    }

private:
    std::ifstream in_;
    std::uint64_t size_ = 0;
};

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

std::string utf16be_to_utf8(const std::vector<std::uint8_t>& bytes) {
    std::string out;
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        std::uint32_t unit = (std::uint32_t{bytes[i]} << 8) | bytes[i + 1];
        if (unit >= 0xD800 && unit < 0xDC00 && i + 3 < bytes.size()) {
            const std::uint32_t low = (std::uint32_t{bytes[i + 2]} << 8) | bytes[i + 3];
            if (low >= 0xDC00 && low < 0xE000) {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                i += 2;
            }
        }
        append_utf8(out, unit);
    }
    return out;
}

// Reads the family, style and full names of the face whose table directory starts at `face_offset`.
std::optional<FontFace> read_face(FontFile& file, std::uint64_t face_offset) {
    const auto tables = file.u16(face_offset + 4);
    if (!tables) return std::nullopt;
    std::uint64_t name_offset = 0;
    std::uint32_t name_length = 0;
    for (std::uint16_t t = 0; t < *tables; ++t) {
        const std::uint64_t record = face_offset + 12 + 16ull * t;
        char tag[4];
        if (!file.read(record, tag, 4)) return std::nullopt;
        if (std::string_view(tag, 4) == "name") {
            const auto offset = file.u32(record + 8), length = file.u32(record + 12);
            if (!offset || !length) return std::nullopt;
            name_offset = *offset;
            name_length = std::min(*length, kMaxNameTable);
            break;
        }
    }
    if (name_length < 6) return std::nullopt;

    const auto count = file.u16(name_offset + 2), strings = file.u16(name_offset + 4);
    if (!count || !strings) return std::nullopt;
    // Best string per name id: Windows Unicode English beats any Windows Unicode, which beats Mac Roman.
    std::string names[18];
    int rank[18] = {};
    for (std::uint16_t r = 0; r < *count; ++r) {
        const std::uint64_t record = name_offset + 6 + 12ull * r;
        if (record + 12 > name_offset + name_length) break;
        const auto platform = file.u16(record), encoding = file.u16(record + 2), language = file.u16(record + 4),
                   id = file.u16(record + 6), length = file.u16(record + 8), offset = file.u16(record + 10);
        if (!platform || !encoding || !language || !id || !length || !offset) return std::nullopt;
        if (*id >= 18 || (*id != 1 && *id != 2 && *id != 4 && *id != 16 && *id != 17)) continue;
        int score = 0;
        if (*platform == 3 && (*encoding == 1 || *encoding == 10)) score = *language == 0x409 ? 3 : 2;
        if (*platform == 1 && *encoding == 0 && *language == 0) score = 1;
        if (score <= rank[*id]) continue;
        std::vector<std::uint8_t> bytes(*length);
        if (!file.read(name_offset + *strings + *offset, bytes.data(), bytes.size())) continue;
        names[*id] = score >= 2 ? utf16be_to_utf8(bytes) : std::string(bytes.begin(), bytes.end());
        rank[*id] = score;
    }
    FontFace face;
    face.family = !names[16].empty() ? names[16] : names[1];
    face.style = !names[17].empty() ? names[17] : names[2];
    face.full_name = !names[4].empty() ? names[4] : face.family + " " + face.style;
    if (face.family.empty()) return std::nullopt;
    if (face.style.empty()) face.style = "Regular";
    return face;
}

void scan_file(const fs::path& path, std::vector<FontFace>& out) {
    FontFile file(path);
    char tag[4];
    if (!file.read(0, tag, 4)) return;
    std::vector<std::uint64_t> offsets;
    if (std::string_view(tag, 4) == "ttcf") {
        const auto faces = file.u32(8);
        if (!faces) return;
        for (std::uint32_t i = 0; i < std::min<std::uint32_t>(*faces, 64); ++i) {
            const auto offset = file.u32(12 + 4ull * i);
            if (offset) offsets.push_back(*offset);
        }
    } else {
        offsets.push_back(0);
    }
    for (std::size_t i = 0; i < offsets.size(); ++i) {
        if (std::optional<FontFace> face = read_face(file, offsets[i])) {
            face->file = path;
            face->index = static_cast<int>(i);
            out.push_back(std::move(*face));
        }
    }
}

std::string utf8_name(const fs::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

std::string normalized(std::string_view text) {
    std::string out;
    for (char c : text) {
        if (c == ' ' || c == '-' || c == '_') continue;
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool is_regular(const std::string& style) {
    const std::string s = normalized(style);
    return s == "regular" || s == "normal" || s == "book" || s == "roman" || s == "medium";
}

std::optional<fs::path> environment_path(const char* name) {
#ifdef _WIN32
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) return std::nullopt;
    fs::path path(value);
    std::free(value);
    return path;
#else
    const char* value = std::getenv(name);
    if (value == nullptr) return std::nullopt;
    return fs::path(value);
#endif
}

}  // namespace

std::vector<fs::path> system_font_directories() {
    std::vector<fs::path> dirs;
#ifdef _WIN32
    dirs.push_back(environment_path("WINDIR").value_or("C:\\Windows") / "Fonts");
    if (auto local = environment_path("LOCALAPPDATA")) dirs.push_back(*local / "Microsoft" / "Windows" / "Fonts");
#elif defined(__APPLE__)
    dirs = {"/System/Library/Fonts", "/Library/Fonts"};
    if (auto home = environment_path("HOME")) dirs.push_back(*home / "Library" / "Fonts");
#else
    dirs = {"/usr/share/fonts", "/usr/local/share/fonts"};
    if (auto home = environment_path("HOME")) {
        dirs.push_back(*home / ".local" / "share" / "fonts");
        dirs.push_back(*home / ".fonts");
    }
#endif
    return dirs;
}

std::vector<FontFace> scan_fonts(const std::vector<fs::path>& directories) {
    std::vector<FontFace> fonts;
    std::size_t files = 0;
    for (const fs::path& dir : directories) {
        std::error_code error;
        if (!fs::is_directory(dir, error)) continue;
        for (fs::recursive_directory_iterator it(dir, fs::directory_options::skip_permission_denied, error), end;
             !error && it != end && files < kMaxFiles; it.increment(error)) {
            if (!it->is_regular_file(error)) continue;
            std::string extension = utf8_name(it->path().extension());
            for (char& c : extension) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (extension != ".ttf" && extension != ".otf" && extension != ".ttc" && extension != ".otc") continue;
            ++files;
            scan_file(it->path(), fonts);
        }
    }
    std::sort(fonts.begin(), fonts.end(), [](const FontFace& a, const FontFace& b) {
        return std::tie(a.family, a.style, a.file) < std::tie(b.family, b.style, b.file);
    });
    return fonts;
}

namespace {
std::vector<FontFace>& font_list() {
    static std::vector<FontFace> fonts = scan_fonts(system_font_directories());
    return fonts;
}
}  // namespace

const std::vector<FontFace>& installed_fonts() {
    return font_list();
}

void rescan_installed_fonts() {
    font_list() = scan_fonts(system_font_directories());
}

const FontFace* find_font(const std::vector<FontFace>& fonts, std::string_view request) {
    if (request.empty()) {
        for (const char* preferred : {"Arial", "Segoe UI", "Helvetica", "Liberation Sans", "DejaVu Sans", "Noto Sans"}) {
            if (const FontFace* face = find_font(fonts, preferred)) return face;
        }
        return fonts.empty() ? nullptr : &fonts.front();
    }
    const std::string want = normalized(request);
    if (want.empty()) return nullptr;
    const FontFace* family_match = nullptr;
    for (const FontFace& f : fonts) {
        if (normalized(f.full_name) == want || normalized(f.family + f.style) == want) return &f;
        if (normalized(f.family) == want && (family_match == nullptr || is_regular(f.style))) {
            if (family_match == nullptr || !is_regular(family_match->style)) family_match = &f;
        }
    }
    if (family_match != nullptr) return family_match;
    for (const FontFace& f : fonts) {
        if (normalized(utf8_name(f.file.stem())) == want || normalized(utf8_name(f.file.filename())) == want) return &f;
    }
    return nullptr;
}

}  // namespace shapeword::io

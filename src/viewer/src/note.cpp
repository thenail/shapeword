#include "note.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <utility>

#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include "shapeword/io/fonts.hpp"

namespace shapeword::detail {
namespace {

// The characters of UTF-8 text; malformed bytes count as one '?' each.
std::vector<int> characters(const std::string& text) {
    std::vector<int> out;
    for (std::size_t i = 0; i < text.size();) {
        const auto lead = static_cast<unsigned char>(text[i]);
        const int more = lead < 0x80 ? 0 : (lead & 0xE0) == 0xC0 ? 1 : (lead & 0xF0) == 0xE0 ? 2 : (lead & 0xF8) == 0xF0 ? 3 : -1;
        int c = more == 0 ? lead : more == 1 ? lead & 0x1F : more == 2 ? lead & 0x0F : lead & 0x07;
        bool ok = more >= 0 && i + static_cast<std::size_t>(more) < text.size();
        for (int k = 1; ok && k <= more; ++k) {
            const auto next = static_cast<unsigned char>(text[i + static_cast<std::size_t>(k)]);
            ok = (next & 0xC0) == 0x80;
            c = (c << 6) | (next & 0x3F);
        }
        out.push_back(ok ? c : '?');
        i += ok ? static_cast<std::size_t>(more) + 1 : 1;
    }
    return out;
}

class Font {
public:
    Font() {
        const io::FontFace* face = io::find_font(io::installed_fonts(), "");
        if (face == nullptr) return;
        std::ifstream in(face->file, std::ios::binary);
        bytes_.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
        if (bytes_.empty()) return;
        const int offset = stbtt_GetFontOffsetForIndex(bytes_.data(), face->index);
        ready_ = offset >= 0 && stbtt_InitFont(&info_, bytes_.data(), offset) != 0;
    }
    bool ready() const { return ready_; }
    const stbtt_fontinfo* info() const { return &info_; }

private:
    std::vector<unsigned char> bytes_;
    stbtt_fontinfo info_{};
    bool ready_ = false;
};

constexpr const char* kVertexShader = R"(#version 330 core
out vec2 v_uv;
void main() {
    vec2 p = vec2(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0);
    v_uv = vec2(0.5 * p.x + 0.5, 0.5 - 0.5 * p.y);
    gl_Position = vec4(p, 0.0, 1.0);
}
)";

constexpr const char* kFragmentShader = R"(#version 330 core
in vec2 v_uv;
out vec4 color;
uniform sampler2D u_note;
void main() { color = texture(u_note, v_uv); }
)";

gl::GLuint make_program() {
    const gl::GLuint program = gl::CreateProgram();
    for (const auto& [type, source] : {std::pair{gl::VERTEX_SHADER, kVertexShader}, std::pair{gl::FRAGMENT_SHADER, kFragmentShader}}) {
        const gl::GLuint shader = gl::CreateShader(type);
        gl::ShaderSource(shader, 1, &source, nullptr);
        gl::CompileShader(shader);
        gl::AttachShader(program, shader);
        gl::DeleteShader(shader);
    }
    gl::LinkProgram(program);
    gl::GLint ok = 0;
    gl::GetProgramiv(program, gl::LINK_STATUS, &ok);
    if (!ok) {
        gl::DeleteProgram(program);
        throw std::runtime_error("the shader for text in the window failed to link");
    }
    return program;
}

}  // namespace

NoteImage draw_note(const std::vector<std::string>& lines, float pixels, int most_width) {
    static const Font font;
    NoteImage image;
    if (lines.empty() || !font.ready()) return image;
    const stbtt_fontinfo* f = font.info();
    const float scale = stbtt_ScaleForPixelHeight(f, pixels);
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(f, &ascent, &descent, &gap);
    const int row = static_cast<int>(std::ceil(pixels * 1.3f)), pad = static_cast<int>(std::ceil(pixels * 0.6f));
    const auto advance = [&](int c) {
        int width = 0, bearing = 0;
        stbtt_GetCodepointHMetrics(f, c, &width, &bearing);
        return static_cast<float>(width) * scale;
    };
    const float room = static_cast<float>(std::max(most_width - 2 * pad, 0));
    std::vector<std::vector<int>> shown;
    float widest = 0.0f;
    for (const std::string& line : lines) {
        std::vector<int> text = characters(line);
        float width = 0.0f;
        for (const int c : text) width += advance(c);
        if (width > room) {
            const float dots = 3.0f * advance('.');
            while (!text.empty() && width + dots > room) {
                width -= advance(text.back());
                text.pop_back();
            }
            text.insert(text.end(), 3, '.');
            width += dots;
        }
        widest = std::max(widest, width);
        shown.push_back(std::move(text));
    }
    image.width = static_cast<int>(std::ceil(widest)) + 2 * pad;
    image.height = row * static_cast<int>(lines.size()) + 2 * pad;
    if (widest <= 0.0f || image.width > most_width) return {};
    image.rgba.resize(static_cast<std::size_t>(image.width) * static_cast<std::size_t>(image.height) * 4);
    for (std::size_t i = 0; i < image.rgba.size(); i += 4) {
        image.rgba[i] = image.rgba[i + 1] = image.rgba[i + 2] = 24;
        image.rgba[i + 3] = 184;
    }
    for (std::size_t l = 0; l < shown.size(); ++l) {
        float x = static_cast<float>(pad);
        const int baseline = pad + static_cast<int>(l) * row + static_cast<int>(std::lround(static_cast<float>(ascent) * scale));
        for (const int c : shown[l]) {
            int w = 0, h = 0, left = 0, top = 0;
            unsigned char* glyph = stbtt_GetCodepointBitmap(f, scale, scale, c, &w, &h, &left, &top);
            const int x0 = static_cast<int>(std::lround(x)) + left, y0 = baseline + top;
            for (int y = std::max(0, -y0); glyph != nullptr && y < h && y0 + y < image.height; ++y) {
                for (int k = std::max(0, -x0); k < w && x0 + k < image.width; ++k) {
                    const int cover = glyph[y * w + k];
                    std::uint8_t* p = &image.rgba[(static_cast<std::size_t>(y0 + y) * static_cast<std::size_t>(image.width) + static_cast<std::size_t>(x0 + k)) * 4];
                    for (int i = 0; i < 3; ++i) p[i] = static_cast<std::uint8_t>(p[i] + (238 - p[i]) * cover / 255);
                    p[3] = static_cast<std::uint8_t>(p[3] + (255 - p[3]) * cover / 255);
                }
            }
            stbtt_FreeBitmap(glyph, nullptr);
            x += advance(c);
        }
    }
    return image;
}

Note::~Note() {
    if (texture_ != 0) gl::DeleteTextures(1, &texture_);
    if (program_ != 0) gl::DeleteProgram(program_);
    if (vao_ != 0) gl::DeleteVertexArrays(1, &vao_);
}

void Note::set(std::vector<std::string> lines) {
    lines_ = std::move(lines);
    changed_ = true;
}

void Note::draw(int width, int height, float scale) {
    const int margin = static_cast<int>(std::lround(12.0f * scale));
    const int room = width - 2 * margin;
    if (changed_ || scale != drawn_scale_ || room != drawn_width_) {
        changed_ = false;
        drawn_scale_ = scale;
        drawn_width_ = room;
        const NoteImage image = draw_note(lines_, 15.0f * scale, room);
        width_ = image.width;
        height_ = image.height;
        if (!image.rgba.empty()) {
            if (texture_ == 0) gl::GenTextures(1, &texture_);
            gl::ActiveTexture(gl::TEXTURE0);
            gl::BindTexture(gl::TEXTURE_2D, texture_);
            gl::PixelStorei(gl::UNPACK_ALIGNMENT, 1);
            gl::TexImage2D(gl::TEXTURE_2D, 0, static_cast<gl::GLint>(gl::RGBA8), width_, height_, 0, gl::RGBA, gl::UNSIGNED_BYTE, image.rgba.data());
            for (const gl::GLenum filter : {gl::TEXTURE_MIN_FILTER, gl::TEXTURE_MAG_FILTER}) {
                gl::TexParameteri(gl::TEXTURE_2D, filter, static_cast<gl::GLint>(gl::NEAREST));
            }
            for (const gl::GLenum wrap : {gl::TEXTURE_WRAP_S, gl::TEXTURE_WRAP_T}) {
                gl::TexParameteri(gl::TEXTURE_2D, wrap, static_cast<gl::GLint>(gl::CLAMP_TO_EDGE));
            }
        }
    }
    if (width_ == 0 || height_ + 2 * margin > height) return;
    if (program_ == 0) {
        program_ = make_program();
        gl::GenVertexArrays(1, &vao_);
    }
    // One triangle over its corner of the window.
    gl::Viewport(margin, margin, width_, height_);
    gl::Disable(gl::DEPTH_TEST);
    gl::Disable(gl::CULL_FACE);
    gl::Enable(gl::BLEND);
    gl::BlendFunc(gl::SRC_ALPHA, gl::ONE_MINUS_SRC_ALPHA);
    gl::UseProgram(program_);
    gl::Uniform1i(gl::GetUniformLocation(program_, "u_note"), 0);
    gl::ActiveTexture(gl::TEXTURE0);
    gl::BindTexture(gl::TEXTURE_2D, texture_);
    gl::BindVertexArray(vao_);
    gl::DrawArrays(gl::TRIANGLES, 0, 3);
    gl::BindVertexArray(0);
    gl::UseProgram(0);
    gl::Disable(gl::BLEND);
    gl::Enable(gl::DEPTH_TEST);
    gl::Viewport(0, 0, width, height);
}

}  // namespace shapeword::detail

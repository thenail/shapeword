#pragma once

// Minimal OpenGL 3.3 core loader with only the functions Shapeword uses.
// Functions live in shapeword::gl without the "gl" prefix: gl::Clear, gl::DrawElements, ...

#include <cstddef>

#if defined(_WIN32)
#define SHAPEWORD_GLAPI __stdcall
#else
#define SHAPEWORD_GLAPI
#endif

namespace shapeword::gl {

using GLenum = unsigned int;
using GLbitfield = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLboolean = unsigned char;
using GLfloat = float;
using GLchar = char;
using GLubyte = unsigned char;
using GLsizeiptr = std::ptrdiff_t;

inline constexpr GLbitfield DEPTH_BUFFER_BIT = 0x0100;
inline constexpr GLbitfield COLOR_BUFFER_BIT = 0x4000;
inline constexpr GLenum LINES = 0x0001;
inline constexpr GLenum TRIANGLES = 0x0004;
inline constexpr GLenum LEQUAL = 0x0203;
inline constexpr GLenum DEPTH_TEST = 0x0B71;
inline constexpr GLenum PACK_ALIGNMENT = 0x0D05;
inline constexpr GLenum UNPACK_ALIGNMENT = 0x0CF5;
inline constexpr GLenum UNSIGNED_BYTE = 0x1401;
inline constexpr GLenum UNSIGNED_INT = 0x1405;
inline constexpr GLenum FLOAT = 0x1406;
inline constexpr GLenum RGB = 0x1907;
inline constexpr GLenum RGBA = 0x1908;
inline constexpr GLenum NEAREST = 0x2600;
inline constexpr GLenum RGBA8 = 0x8058;
inline constexpr GLenum TEXTURE10 = 0x84CA;
inline constexpr GLenum TEXTURE11 = 0x84CB;
inline constexpr GLenum TEXTURE12 = 0x84CC;
inline constexpr GLenum TEXTURE13 = 0x84CD;
inline constexpr GLenum TEXTURE_2D_ARRAY = 0x8C1A;
inline constexpr GLenum RGBA32F = 0x8814;
inline constexpr GLenum RGBA16F = 0x881A;
inline constexpr GLenum HALF_FLOAT = 0x140B;
inline constexpr GLenum DEPTH_COMPONENT24 = 0x81A6;
inline constexpr GLenum READ_FRAMEBUFFER = 0x8CA8;
inline constexpr GLenum DRAW_FRAMEBUFFER = 0x8CA9;
inline constexpr GLenum FRAMEBUFFER_COMPLETE = 0x8CD5;
inline constexpr GLenum COLOR_ATTACHMENT0 = 0x8CE0;
inline constexpr GLenum DEPTH_ATTACHMENT = 0x8D00;
inline constexpr GLenum FRAMEBUFFER = 0x8D40;
inline constexpr GLenum RENDERBUFFER = 0x8D41;
inline constexpr GLenum RENDERER = 0x1F01;
inline constexpr GLenum VERSION = 0x1F02;
inline constexpr GLenum MULTISAMPLE = 0x809D;
inline constexpr GLenum ARRAY_BUFFER = 0x8892;
inline constexpr GLenum ELEMENT_ARRAY_BUFFER = 0x8893;
inline constexpr GLenum STATIC_DRAW = 0x88E4;
inline constexpr GLenum DYNAMIC_DRAW = 0x88E8;
inline constexpr GLenum FRAGMENT_SHADER = 0x8B30;
inline constexpr GLenum VERTEX_SHADER = 0x8B31;
inline constexpr GLenum COMPILE_STATUS = 0x8B81;
inline constexpr GLenum LINK_STATUS = 0x8B82;
inline constexpr GLenum INFO_LOG_LENGTH = 0x8B84;
inline constexpr GLenum NONE = 0;
inline constexpr GLenum TEXTURE_2D = 0x0DE1;
inline constexpr GLenum TEXTURE0 = 0x84C0;
inline constexpr GLenum TEXTURE1 = 0x84C1;
inline constexpr GLenum TEXTURE2 = 0x84C2;
inline constexpr GLenum TEXTURE3 = 0x84C3;
inline constexpr GLenum TEXTURE4 = 0x84C4;  // units 4-8 hold the texture maps
inline constexpr GLenum RGB16F = 0x881B;
inline constexpr GLenum TEXTURE_MAG_FILTER = 0x2800;
inline constexpr GLenum TEXTURE_MIN_FILTER = 0x2801;
inline constexpr GLenum TEXTURE_WRAP_S = 0x2802;
inline constexpr GLenum TEXTURE_WRAP_T = 0x2803;
inline constexpr GLenum LINEAR = 0x2601;
inline constexpr GLenum LINEAR_MIPMAP_LINEAR = 0x2703;
inline constexpr GLenum REPEAT = 0x2901;
inline constexpr GLenum CLAMP_TO_EDGE = 0x812F;
inline constexpr GLenum MIRRORED_REPEAT = 0x8370;
inline constexpr GLenum SRGB8_ALPHA8 = 0x8C43;
inline constexpr GLenum DEPTH_COMPONENT = 0x1902;
inline constexpr GLenum TEXTURE_COMPARE_MODE = 0x884C;
inline constexpr GLenum TEXTURE_COMPARE_FUNC = 0x884D;
inline constexpr GLenum COMPARE_REF_TO_TEXTURE = 0x884E;
inline constexpr GLenum POLYGON_OFFSET_FILL = 0x8037;
inline constexpr GLenum BLEND = 0x0BE2;
inline constexpr GLenum ONE = 1;
inline constexpr GLenum CONSTANT_COLOR = 0x8001;
inline constexpr GLenum SRC_ALPHA = 0x0302;
inline constexpr GLenum ONE_MINUS_SRC_ALPHA = 0x0303;
inline constexpr GLenum DRAW_FRAMEBUFFER_BINDING = 0x8CA6;
inline constexpr GLenum CULL_FACE = 0x0B44;
inline constexpr GLenum CONSTANT_ALPHA = 0x8003;
inline constexpr GLenum ONE_MINUS_CONSTANT_ALPHA = 0x8004;
inline constexpr GLenum GREATER = 0x0204;
inline constexpr GLenum FRONT = 0x0404;
inline constexpr GLenum BACK = 0x0405;

// X(return type, name without "gl", parameter list)
#define SHAPEWORD_GL_FUNCTIONS(X)                                                          \
    X(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat))                              \
    X(void, Clear, (GLbitfield))                                                           \
    X(void, Viewport, (GLint, GLint, GLsizei, GLsizei))                                    \
    X(void, Enable, (GLenum))                                                              \
    X(void, Disable, (GLenum))                                                             \
    X(void, DepthFunc, (GLenum))                                                           \
    X(void, PixelStorei, (GLenum, GLint))                                                  \
    X(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*))           \
    X(const GLubyte*, GetString, (GLenum))                                                 \
    X(GLuint, CreateShader, (GLenum))                                                      \
    X(void, ShaderSource, (GLuint, GLsizei, const GLchar* const*, const GLint*))           \
    X(void, CompileShader, (GLuint))                                                       \
    X(void, GetShaderiv, (GLuint, GLenum, GLint*))                                         \
    X(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                        \
    X(void, DeleteShader, (GLuint))                                                        \
    X(GLuint, CreateProgram, ())                                                           \
    X(void, AttachShader, (GLuint, GLuint))                                                \
    X(void, LinkProgram, (GLuint))                                                         \
    X(void, GetProgramiv, (GLuint, GLenum, GLint*))                                        \
    X(void, GetProgramInfoLog, (GLuint, GLsizei, GLsizei*, GLchar*))                       \
    X(void, DeleteProgram, (GLuint))                                                       \
    X(void, UseProgram, (GLuint))                                                          \
    X(GLint, GetUniformLocation, (GLuint, const GLchar*))                                  \
    X(void, UniformMatrix4fv, (GLint, GLsizei, GLboolean, const GLfloat*))                 \
    X(void, Uniform3fv, (GLint, GLsizei, const GLfloat*))                                  \
    X(void, Uniform1f, (GLint, GLfloat))                                                   \
    X(void, GenVertexArrays, (GLsizei, GLuint*))                                           \
    X(void, BindVertexArray, (GLuint))                                                     \
    X(void, DeleteVertexArrays, (GLsizei, const GLuint*))                                  \
    X(void, GenBuffers, (GLsizei, GLuint*))                                                \
    X(void, BindBuffer, (GLenum, GLuint))                                                  \
    X(void, BufferData, (GLenum, GLsizeiptr, const void*, GLenum))                         \
    X(void, DeleteBuffers, (GLsizei, const GLuint*))                                       \
    X(void, EnableVertexAttribArray, (GLuint))                                             \
    X(void, VertexAttrib3f, (GLuint, GLfloat, GLfloat, GLfloat))                           \
    X(void, VertexAttribPointer, (GLuint, GLint, GLenum, GLboolean, GLsizei, const void*)) \
    X(void, DrawElements, (GLenum, GLsizei, GLenum, const void*))                          \
    X(void, DrawArrays, (GLenum, GLint, GLsizei))                                          \
    X(void, GenFramebuffers, (GLsizei, GLuint*))                                           \
    X(void, BindFramebuffer, (GLenum, GLuint))                                             \
    X(void, DeleteFramebuffers, (GLsizei, const GLuint*))                                  \
    X(GLenum, CheckFramebufferStatus, (GLenum))                                            \
    X(void, FramebufferRenderbuffer, (GLenum, GLenum, GLenum, GLuint))                     \
    X(void, GenRenderbuffers, (GLsizei, GLuint*))                                          \
    X(void, BindRenderbuffer, (GLenum, GLuint))                                            \
    X(void, DeleteRenderbuffers, (GLsizei, const GLuint*))                                 \
    X(void, RenderbufferStorage, (GLenum, GLenum, GLsizei, GLsizei))                       \
    X(void, RenderbufferStorageMultisample, (GLenum, GLsizei, GLenum, GLsizei, GLsizei))   \
    X(void, BlitFramebuffer,                                                               \
      (GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum))        \
    X(void, GenTextures, (GLsizei, GLuint*))                                               \
    X(void, DeleteTextures, (GLsizei, const GLuint*))                                      \
    X(void, BindTexture, (GLenum, GLuint))                                                 \
    X(void, ActiveTexture, (GLenum))                                                       \
    X(void, TexImage2D,                                                                    \
      (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*))        \
    X(void, TexImage3D,                                                                    \
      (GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*)) \
    X(void, TexParameteri, (GLenum, GLenum, GLint))                                        \
    X(void, GenerateMipmap, (GLenum))                                                      \
    X(void, FramebufferTexture2D, (GLenum, GLenum, GLenum, GLuint, GLint))                 \
    X(void, DrawBuffer, (GLenum))                                                          \
    X(void, ReadBuffer, (GLenum))                                                          \
    X(void, Uniform1i, (GLint, GLint))                                                     \
    X(void, Uniform3i, (GLint, GLint, GLint, GLint))                                       \
    X(void, Uniform1iv, (GLint, GLsizei, const GLint*))                                    \
    X(void, Uniform2f, (GLint, GLfloat, GLfloat))                                          \
    X(void, Uniform2fv, (GLint, GLsizei, const GLfloat*))                                  \
    X(void, PolygonOffset, (GLfloat, GLfloat))                                             \
    X(void, BlendFunc, (GLenum, GLenum))                                                   \
    X(void, BlendColor, (GLfloat, GLfloat, GLfloat, GLfloat))                              \
    X(void, DepthMask, (GLboolean))                                                        \
    X(void, ColorMask, (GLboolean, GLboolean, GLboolean, GLboolean))                       \
    X(void, CullFace, (GLenum))                                                            \
    X(void, GetIntegerv, (GLenum, GLint*))

#define SHAPEWORD_GL_DECLARE(ret, name, params)      \
    using PFN_##name = ret(SHAPEWORD_GLAPI*) params; \
    extern PFN_##name name;
SHAPEWORD_GL_FUNCTIONS(SHAPEWORD_GL_DECLARE)
#undef SHAPEWORD_GL_DECLARE

using Proc = void (*)();
using ProcLoader = Proc (*)(const char*);

// Loads every function above. Returns nullptr on success,
// otherwise the name of the first function the driver does not provide.
const char* load(ProcLoader loader);

}  // namespace shapeword::gl

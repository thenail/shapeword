#include "gl.hpp"

namespace shapeword::gl {

#define SHAPEWORD_GL_DEFINE(ret, name, params) PFN_##name name = nullptr;
SHAPEWORD_GL_FUNCTIONS(SHAPEWORD_GL_DEFINE)
#undef SHAPEWORD_GL_DEFINE

const char* load(ProcLoader loader) {
#define SHAPEWORD_GL_LOAD(ret, name, params)                     \
    name = reinterpret_cast<PFN_##name>(loader("gl" #name)); \
    if (name == nullptr) {                                       \
        return "gl" #name;                                       \
    }
    SHAPEWORD_GL_FUNCTIONS(SHAPEWORD_GL_LOAD)
#undef SHAPEWORD_GL_LOAD
    return nullptr;
}

}  // namespace shapeword::gl

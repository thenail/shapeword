#pragma once

// Intel Open Image Denoise, when the user has put it on the computer: a trained denoiser that keeps
// more detail than the built-in filter at few samples. Shapeword does not come with it and never
// fetches it: the library is loaded while running, from the folder named by SHAPEWORD_OIDN or from
// "oidn" beside the program, and nowhere else.

#include <optional>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "denoise.hpp"

namespace shapeword::render::detail {

struct OidnResult {
    std::vector<glm::vec3> image;
    std::string version;  // "2.5.1"
};

// Nothing when the library is not there or fails. `problem` then says why, but stays empty when
// nobody asked for it: no SHAPEWORD_OIDN and no "oidn" folder.
std::optional<OidnResult> denoise_with_oidn(const DenoiseInput& input, std::string& problem);

}  // namespace shapeword::render::detail

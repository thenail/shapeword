// In place of gpu.cpp where there is no Vulkan (WebAssembly): there is never a card, so the processor renders.

#include "gpu.hpp"

namespace shapeword::render::detail {

std::unique_ptr<GpuTracer> make_gpu_tracer(GpuScene, int, int, std::string& why) {
    why = "this build of Shapeword cannot use the graphics card";
    return nullptr;
}

std::vector<std::string> gpu_devices() {
    return {};
}

}  // namespace shapeword::render::detail

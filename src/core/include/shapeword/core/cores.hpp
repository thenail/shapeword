#pragma once

#include <algorithm>
#include <thread>

namespace shapeword {

// How many threads work may be split over, counting the calling one: at least 1. In a WebAssembly
// build without threads always 1, as starting a std::thread there throws.
inline unsigned usable_cores() {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
    return 1;
#else
    return std::max(1u, std::thread::hardware_concurrency());
#endif
}

}  // namespace shapeword

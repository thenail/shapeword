#include "oidn.hpp"

#ifdef __EMSCRIPTEN__

namespace shapeword::render::detail {
std::optional<OidnResult> denoise_with_oidn(const DenoiseInput&, std::string&) {
    return std::nullopt;
}
}  // namespace shapeword::render::detail

#else

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

namespace shapeword::render::detail {
namespace {

// The part of Open Image Denoise's C interface (version 2) used here.
constexpr int kDeviceCpu = 1;     // the same result on every computer, whatever its graphics card
constexpr int kFormatFloat3 = 3;
using Handle = void*;

struct Api {
    Handle (*new_device)(int type) = nullptr;
    void (*commit_device)(Handle) = nullptr;
    void (*release_device)(Handle) = nullptr;
    int (*device_error)(Handle, const char** message) = nullptr;
    int (*device_int)(Handle, const char* name) = nullptr;
    Handle (*new_filter)(Handle device, const char* type) = nullptr;
    void (*release_filter)(Handle) = nullptr;
    void (*shared_image)(Handle filter, const char* name, void* data, int format, std::size_t width, std::size_t height,
                         std::size_t offset, std::size_t pixel_stride, std::size_t row_stride) = nullptr;
    void (*filter_bool)(Handle filter, const char* name, bool value) = nullptr;
    void (*commit_filter)(Handle) = nullptr;
    void (*execute_filter)(Handle) = nullptr;
};

struct Library {
    std::optional<Api> api;
    std::string problem;
};

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

std::filesystem::path program_folder() {
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (n == 0 || n >= buffer.size()) return {};
    buffer.resize(n);
    return std::filesystem::path(buffer).parent_path();
#elif defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string buffer(size, '\0');
    if (_NSGetExecutablePath(buffer.data(), &size) != 0) return {};
    std::error_code error;
    const std::filesystem::path real = std::filesystem::canonical(buffer.c_str(), error);
    return error ? std::filesystem::path{} : real.parent_path();
#else
    std::error_code error;
    const std::filesystem::path real = std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path{} : real.parent_path();
#endif
}

std::filesystem::path asked_folder() {
#ifdef _WIN32
    const DWORD size = GetEnvironmentVariableW(L"SHAPEWORD_OIDN", nullptr, 0);
    if (size <= 1) return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(L"SHAPEWORD_OIDN", value.data(), size));
    return value;
#else
    const char* value = std::getenv("SHAPEWORD_OIDN");
    return value != nullptr ? std::filesystem::path(value) : std::filesystem::path{};
#endif
}

// The library's file in an unpacked download: in bin (Windows) or lib, or in the folder itself.
std::filesystem::path library_file(const std::filesystem::path& folder) {
#ifdef _WIN32
    const char* names[] = {"bin/OpenImageDenoise.dll", "OpenImageDenoise.dll"};
#elif defined(__APPLE__)
    const char* names[] = {"lib/libOpenImageDenoise.2.dylib", "lib/libOpenImageDenoise.dylib", "libOpenImageDenoise.2.dylib", "libOpenImageDenoise.dylib"};
#else
    const char* names[] = {"lib/libOpenImageDenoise.so.2", "lib/libOpenImageDenoise.so", "libOpenImageDenoise.so.2", "libOpenImageDenoise.so"};
#endif
    std::error_code error;
    for (const char* name : names) {
        std::filesystem::path file = folder / name;
        file.make_preferred();
        if (std::filesystem::is_regular_file(file, error)) return file;
    }
    return {};
}

void* open_library(const std::filesystem::path& file, std::string& problem) {
#ifdef _WIN32
    // Its own parts come from its folder and Windows' from System32, never from the current folder or PATH.
    const HMODULE module = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr) problem = "Windows could not load it (error " + std::to_string(GetLastError()) + ")";
    return reinterpret_cast<void*>(module);
#else
    void* module = ::dlopen(file.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (module == nullptr) {
        const char* text = ::dlerror();
        problem = text != nullptr ? text : "it could not be loaded";
    }
    return module;
#endif
}

template <typename Function>
bool find(void* module, const char* name, Function& function) {
#ifdef _WIN32
    function = reinterpret_cast<Function>(reinterpret_cast<void*>(GetProcAddress(reinterpret_cast<HMODULE>(module), name)));
#else
    function = reinterpret_cast<Function>(::dlsym(module, name));
#endif
    return function != nullptr;
}

Library load() {
    Library library;
    std::filesystem::path folder = asked_folder();
    if (!folder.empty()) {
        if (!folder.is_absolute()) {
            library.problem = "SHAPEWORD_OIDN must be a full path to the folder of Open Image Denoise";
            return library;
        }
    } else {
        const std::filesystem::path beside = program_folder();
        std::error_code error;
        if (beside.empty() || !std::filesystem::is_directory(beside / "oidn", error)) return library;
        folder = beside / "oidn";
    }
    const std::filesystem::path file = library_file(folder);
    if (file.empty()) {
        library.problem = "there is no Open Image Denoise library in " + utf8(folder);
        return library;
    }
    std::string why;
    void* module = open_library(file, why);
    if (module == nullptr) {
        library.problem = "Open Image Denoise did not load from " + utf8(file) + ": " + why;
        return library;
    }
    Api api;
    const bool complete = find(module, "oidnNewDevice", api.new_device) && find(module, "oidnCommitDevice", api.commit_device) &&
                          find(module, "oidnReleaseDevice", api.release_device) && find(module, "oidnGetDeviceError", api.device_error) &&
                          find(module, "oidnGetDeviceInt", api.device_int) && find(module, "oidnNewFilter", api.new_filter) &&
                          find(module, "oidnReleaseFilter", api.release_filter) && find(module, "oidnSetSharedFilterImage", api.shared_image) &&
                          find(module, "oidnSetFilterBool", api.filter_bool) && find(module, "oidnCommitFilter", api.commit_filter) &&
                          find(module, "oidnExecuteFilter", api.execute_filter);
    if (!complete) {
        library.problem = "the Open Image Denoise in " + utf8(folder) + " is not version 2";
        return library;
    }
    library.api = api;  // the module stays loaded until the program ends
    return library;
}

}  // namespace

std::optional<OidnResult> denoise_with_oidn(const DenoiseInput& in, std::string& problem) {
    static const Library library = load();
    problem = library.problem;
    if (!library.api) return std::nullopt;
    const Api& api = *library.api;
    const std::size_t w = static_cast<std::size_t>(std::max(in.width, 0)), h = static_cast<std::size_t>(std::max(in.height, 0)), n = w * h;
    if (n == 0 || in.color.size() != n || in.albedo.size() != n || in.normal.size() != n) return std::nullopt;

    const auto failed = [&](Handle device) {
        const char* message = nullptr;
        if (api.device_error(device, &message) == 0) return false;
        problem = std::string("Open Image Denoise failed: ") + (message != nullptr ? message : "no reason given");
        return true;
    };
    const std::unique_ptr<void, void (*)(Handle)> device(api.new_device(kDeviceCpu), api.release_device);
    if (!device) {
        failed(nullptr);
        if (problem.empty()) problem = "Open Image Denoise cannot use this processor";
        return std::nullopt;
    }
    api.commit_device(device.get());
    if (failed(device.get())) return std::nullopt;

    OidnResult result;
    result.image.resize(n);
    // It wants finite light, surface colors from 0 to 1 and writable memory.
    std::vector<glm::vec3> color = in.color, albedo = in.albedo, normal = in.normal;
    for (std::size_t i = 0; i < n; ++i) {
        for (int k = 0; k < 3; ++k) {
            color[i][k] = std::isfinite(color[i][k]) ? std::max(color[i][k], 0.0f) : 0.0f;
            albedo[i][k] = std::isfinite(albedo[i][k]) ? std::clamp(albedo[i][k], 0.0f, 1.0f) : 0.0f;
        }
    }
    const std::unique_ptr<void, void (*)(Handle)> filter(api.new_filter(device.get(), "RT"), api.release_filter);
    if (!filter || failed(device.get())) {
        if (problem.empty()) problem = "Open Image Denoise has no filter for renders";
        return std::nullopt;
    }
    static_assert(sizeof(glm::vec3) == 3 * sizeof(float));
    api.shared_image(filter.get(), "color", color.data(), kFormatFloat3, w, h, 0, 0, 0);
    api.shared_image(filter.get(), "albedo", albedo.data(), kFormatFloat3, w, h, 0, 0, 0);
    api.shared_image(filter.get(), "normal", normal.data(), kFormatFloat3, w, h, 0, 0, 0);
    api.shared_image(filter.get(), "output", result.image.data(), kFormatFloat3, w, h, 0, 0, 0);
    api.filter_bool(filter.get(), "hdr", true);
    api.commit_filter(filter.get());
    api.execute_filter(filter.get());
    if (failed(device.get())) return std::nullopt;
    result.version = std::to_string(api.device_int(device.get(), "versionMajor")) + "." + std::to_string(api.device_int(device.get(), "versionMinor")) +
                     "." + std::to_string(api.device_int(device.get(), "versionPatch"));
    return result;
}

}  // namespace shapeword::render::detail

#endif

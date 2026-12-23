#pragma once

// Reading numbers from text files the same way on every platform.

#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <string>
#include <system_error>
#include <type_traits>

namespace shapeword::io {
namespace {

// std::from_chars for float and double. The libc++ of Apple's compilers (before LLVM 20) has only
// the integer ones; there strtof/strtod read the number, held to from_chars' rules: no leading
// space or '+', and a '.' for the decimal point (Shapeword never changes the C locale).
template <typename T>
std::from_chars_result parse_real(const char* first, const char* last, T& value) {
#if defined(__cpp_lib_to_chars)
    return std::from_chars(first, last, value);
#else
    static_assert(std::is_floating_point_v<T>);
    if (first == last || *first == '+' || *first == ' ' || (*first >= '\t' && *first <= '\r')) {
        return {first, std::errc::invalid_argument};
    }
    const std::string text(first, last);
    if (text.find_first_of("xX") != std::string::npos) return {first, std::errc::invalid_argument};  // no hex floats
    char* end = nullptr;
    errno = 0;
    T v;
    if constexpr (std::is_same_v<T, float>) {
        v = std::strtof(text.c_str(), &end);
    } else {
        v = static_cast<T>(std::strtod(text.c_str(), &end));
    }
    if (end == text.c_str()) return {first, std::errc::invalid_argument};
    const char* ptr = first + (end - text.c_str());
    if (errno == ERANGE && std::isinf(v)) return {ptr, std::errc::result_out_of_range};
    value = v;
    return {ptr, std::errc()};
#endif
}

}  // namespace
}  // namespace shapeword::io

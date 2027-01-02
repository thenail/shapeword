#pragma once

// A minimal test harness: CHECK records failures and keeps going.

#include <cmath>
#include <cstdio>
#include <stdexcept>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

namespace test {

inline int failures = 0;
inline const char* context = "";

inline bool approx(float a, float b, float tolerance = 1e-4f) {
    return std::abs(a - b) <= tolerance;
}

inline bool approx(const glm::vec2& a, const glm::vec2& b, float tolerance = 1e-4f) {
    return approx(a.x, b.x, tolerance) && approx(a.y, b.y, tolerance);
}

inline bool approx(const glm::vec3& a, const glm::vec3& b, float tolerance = 1e-4f) {
    return approx(a.x, b.x, tolerance) && approx(a.y, b.y, tolerance) && approx(a.z, b.z, tolerance);
}

// Back from a displayed 0..1 value (Standard view, the sRGB curve) to linear light.
inline float from_display(float c) {
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

template <typename F>
bool throws_invalid_argument(F&& f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    } catch (...) {
    }
    return false;
}

}  // namespace test

#define CHECK(condition)                                                                               \
    do {                                                                                               \
        if (!(condition)) {                                                                            \
            std::fprintf(stderr, "%s:%d: [%s] CHECK failed: %s\n", __FILE__, __LINE__, test::context, \
                         #condition);                                                                  \
            ++test::failures;                                                                          \
        }                                                                                              \
    } while (false)

void run_core_tests();
void run_command_tests();
void run_modeling_tests();
void run_modifier_tests();
void run_phase5_tests();
void run_phase6_tests();
void run_phase7_tests();
void run_phase8_tests();
void run_phase9_tests();
void run_phase10_tests();
void run_phase11_tests();
void run_phase12_tests();
void run_phase13_tests();
void run_phase14_tests();
void run_phase15_tests();
void run_phase16_tests();
void run_phase17_tests();
void run_phase18_tests();
void run_phase19_tests();
void run_phase20_tests();
void run_phase21_tests();
void run_phase22_tests();
void run_phase23_tests();
void run_phase24_tests();
void run_phase25_tests();
void run_phase26_tests();
void run_phase27_tests();
void run_phase28_tests();
void run_phase29_tests();
void run_phase30_tests();
void run_phase31_tests();
void run_phase32_tests();
void run_phase33_tests();
void run_phase34_tests();
void run_phase35_tests();
void run_phase36_tests();
void run_phase37_tests();
void run_phase38_tests();
void run_phase39_tests();
void run_phase40_tests();
void run_phase41_tests();
void run_phase42_tests();
void run_phase43_tests();
void run_phase44_tests();
void run_phase45_tests();
void run_phase46_tests();
void run_phase47_tests();
void run_phase48_tests();
void run_phase49_tests();
void run_phase50_tests();
void run_phase51_tests();
void run_phase52_tests();
void run_phase53_tests();
void run_phase54_tests();
void run_phase55_tests();
void run_phase56_tests();
void run_phase57_tests();
void run_phase58_tests();
void run_phase59_tests();
void run_phase60_tests();
void run_phase61_tests();
void run_phase62_tests();
void run_phase63_tests();
void run_phase64_tests();
void run_pointing_tests();
void run_job_tests();
void run_render_queue_tests();
void run_surface_tests();
void run_denoiser_tests();
void run_lamp_shade_tests();
void run_gloss_tests();
void run_reference_picture_tests();
void run_body_tests();
void run_second_look_tests();
void run_parts_tests();
void run_room_light_tests();
void run_product_light_tests();
void run_furniture_tests();
void run_first_scene_tests();
void run_present_tests();
void run_fuzz_tests();
void run_run_tools_tests();
void run_recipe_tests();
void run_relation_tests();
void run_kept_tests();
void run_3mf_tests();
void run_camera_tests();
void run_document_tests();
void run_mcp_tests();

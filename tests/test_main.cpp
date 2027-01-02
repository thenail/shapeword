// Headless tests: no window or GPU needed.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

#include "check.hpp"

namespace {
const char* only = nullptr;  // one section to run, as named on the command line ("phase 40")
bool ran = false;

void run(const char* name, void (*tests)()) {
    if (only != nullptr && std::strcmp(only, name) != 0) return;
    ran = true;
    std::printf("%s\n", name);
    std::fflush(stdout);
    try {
        tests();
    } catch (const std::exception& e) {  // say what was thrown, and where: a browser only says that something was
        std::fprintf(stderr, "[%s] threw: %s\n", test::context, e.what());
        ++test::failures;
    }
}
}  // namespace

int main(int argc, char** argv) {
    if (argc > 1) only = argv[1];
#ifdef _MSC_VER
    // A failed debug assertion prints and stops instead of waiting on a dialog nobody sees.
    for ([[maybe_unused]] const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    std::set_terminate([] {
        try {
            if (const std::exception_ptr error = std::current_exception()) std::rethrow_exception(error);
            std::fprintf(stderr, "terminated\n");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "[%s] uncaught exception: %s\n", test::context, e.what());
        } catch (...) {
            std::fprintf(stderr, "[%s] uncaught exception\n", test::context);
        }
        std::fflush(stderr);
        std::_Exit(3);
    });
    run("core", run_core_tests);
    run("commands", run_command_tests);
    run("modeling", run_modeling_tests);
    run("modifiers", run_modifier_tests);
    run("phase 5", run_phase5_tests);
    run("phase 6", run_phase6_tests);
    run("phase 7", run_phase7_tests);
    run("phase 8", run_phase8_tests);
    run("phase 9", run_phase9_tests);
    run("phase 10", run_phase10_tests);
    run("phase 11", run_phase11_tests);
    run("phase 12", run_phase12_tests);
    run("phase 13", run_phase13_tests);
    run("phase 14", run_phase14_tests);
    run("phase 15", run_phase15_tests);
    run("phase 16", run_phase16_tests);
    run("phase 17", run_phase17_tests);
    run("phase 18", run_phase18_tests);
    run("phase 19", run_phase19_tests);
    run("phase 20", run_phase20_tests);
    run("phase 21", run_phase21_tests);
    run("phase 22", run_phase22_tests);
    run("phase 23", run_phase23_tests);
    run("phase 24", run_phase24_tests);
    run("phase 25", run_phase25_tests);
    run("phase 26", run_phase26_tests);
    run("phase 27", run_phase27_tests);
    run("phase 28", run_phase28_tests);
    run("phase 29", run_phase29_tests);
    run("phase 30", run_phase30_tests);
    run("phase 31", run_phase31_tests);
    run("phase 32", run_phase32_tests);
    run("phase 33", run_phase33_tests);
    run("phase 34", run_phase34_tests);
    run("phase 35", run_phase35_tests);
    run("phase 36", run_phase36_tests);
    run("phase 37", run_phase37_tests);
    run("phase 38", run_phase38_tests);
    run("phase 39", run_phase39_tests);
    run("phase 40", run_phase40_tests);
    run("phase 41", run_phase41_tests);
    run("phase 42", run_phase42_tests);
    run("phase 43", run_phase43_tests);
    run("phase 44", run_phase44_tests);
    run("phase 45", run_phase45_tests);
    run("phase 46", run_phase46_tests);
    run("phase 47", run_phase47_tests);
    run("phase 48", run_phase48_tests);
    run("phase 49", run_phase49_tests);
    run("phase 50", run_phase50_tests);
    run("phase 51", run_phase51_tests);
    run("phase 52", run_phase52_tests);
    run("phase 53", run_phase53_tests);
    run("phase 54", run_phase54_tests);
    run("phase 55", run_phase55_tests);
    run("phase 56", run_phase56_tests);
    run("phase 57", run_phase57_tests);
    run("phase 58", run_phase58_tests);
    run("phase 59", run_phase59_tests);
    run("phase 60", run_phase60_tests);
    run("phase 61", run_phase61_tests);
    run("phase 62", run_phase62_tests);
    run("phase 63", run_phase63_tests);
    run("phase 64", run_phase64_tests);
    run("run_tools", run_run_tools_tests);
    run("recipes", run_recipe_tests);
    run("relations", run_relation_tests);
    run("document", run_document_tests);
    run("kept", run_kept_tests);
    run("3mf", run_3mf_tests);
    run("camera", run_camera_tests);
    run("mcp", run_mcp_tests);
    run("pointing", run_pointing_tests);
    run("jobs", run_job_tests);
    run("render queue", run_render_queue_tests);
    run("loft and terrain", run_surface_tests);
    run("denoiser", run_denoiser_tests);
    run("lamp shades", run_lamp_shade_tests);
    run("gloss", run_gloss_tests);
    run("reference pictures", run_reference_picture_tests);
    run("body", run_body_tests);
    run("second look", run_second_look_tests);
    run("parts", run_parts_tests);
    run("room light", run_room_light_tests);
    run("product light", run_product_light_tests);
    run("furniture", run_furniture_tests);
    run("first scene", run_first_scene_tests);
    run("present", run_present_tests);
    run("fuzz", run_fuzz_tests);
    if (!ran) {
        std::fprintf(stderr, "no tests named '%s'\n", only);
        return 1;
    }
    if (test::failures != 0) {
        std::fprintf(stderr, "%d check(s) failed\n", test::failures);
        return 1;
    }
    std::printf("All tests passed\n");
    return 0;
}

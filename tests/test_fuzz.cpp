// A short fuzzing pass over every reader and tool on each test run (longer runs: shapeword_fuzz).

#include <filesystem>

#include "check.hpp"
#include "fuzz.hpp"

void run_fuzz_tests() {
    const std::filesystem::path work = std::filesystem::temp_directory_path() / "shapeword_fuzz_tests";
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    for (const std::string& target : fuzz::targets()) {
        test::context = target.c_str();
#if defined(NDEBUG)
        const std::size_t count = target == "commands" ? 200 : 300;
#else
        // Debug code runs 10-20 times slower; the release tests and shapeword_fuzz go further.
        const std::size_t count = target == "commands" ? 40 : target == "obj" ? 300 : 60;
#endif
        fuzz::Stats stats = fuzz::run(target, 13, 0, count, work);
        CHECK(stats.runs == count);
        // OBJ files are read as forgivingly as Blender reads them: fewer than one mutated file in 100 is
        // refused, and which one depends on the seed scene and the computer's fonts. On until there is one.
        for (std::size_t first = count; target == "obj" && stats.refused == 0 && first < 3000; first += 100) {
            stats.add(fuzz::run(target, 13, first, 100, work));
        }
        // The mutations must not all be refused at the door: some get deep enough to be read.
        if (target != "mcp" && target != "commands") {
            if (stats.accepted == 0 || stats.refused == 0) {
                std::printf("    %s: %zu accepted, %zu refused of %zu\n", target.c_str(), static_cast<std::size_t>(stats.accepted),
                            static_cast<std::size_t>(stats.refused), static_cast<std::size_t>(stats.runs));
            }
            CHECK(stats.accepted > 0 && stats.refused > 0);
        }
    }
    std::filesystem::remove_all(work);
}

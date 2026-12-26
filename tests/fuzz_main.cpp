// shapeword_fuzz: long fuzzing runs of Shapeword's readers and tools.
//
//   shapeword_fuzz [target|all] [--iterations N] [--seed S] [--from I]
//   shapeword_fuzz <target> --save I file      writes the input of iteration I, to study a finding
//
// A finding is a crash, a failed debug check or an exception other than a clean refusal; the run
// stops there with the target, seed and iteration, which reproduce it exactly.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

#ifdef _MSC_VER
#include <crtdbg.h>
#endif

#include "fuzz.hpp"

namespace {
const char* current_target = "";
std::uint64_t current_seed = 0;
std::size_t current_iteration = 0;
std::size_t current_count = 1;

void report_finding(const char* what) {
    std::fprintf(stderr, "\nFINDING in %s (seed %llu, iteration %zu): %s\n", current_target,
                 static_cast<unsigned long long>(current_seed), current_iteration, what);
    std::fprintf(stderr, "reproduce: shapeword_fuzz %s --seed %llu --from %zu --iterations %zu\n", current_target,
                 static_cast<unsigned long long>(current_seed), current_iteration, current_count);
    std::fflush(stderr);
}
}  // namespace

int main(int argc, char** argv) {
#ifdef _MSC_VER
    for ([[maybe_unused]] const int kind : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(kind, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(kind, _CRTDBG_FILE_STDERR);
    }
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    std::set_terminate([] {
        try {
            if (const std::exception_ptr e = std::current_exception()) std::rethrow_exception(e);
            report_finding("terminated");
        } catch (const std::exception& e) {
            report_finding(e.what());
        } catch (...) {
            report_finding("unknown exception");
        }
        std::_Exit(3);
    });

    std::string target = "all";
    std::size_t iterations = 10000, from = 0;
    std::uint64_t seed = 1;
    std::string save_file;
    std::size_t save_iteration = 0;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const auto value = [&] {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "%s needs a value\n", a.c_str());
                std::exit(2);
            }
            return std::string(argv[++i]);
        };
        if (a == "--iterations") {
            iterations = std::stoull(value());
        } else if (a == "--seed") {
            seed = std::stoull(value());
        } else if (a == "--from") {
            from = std::stoull(value());
        } else if (a == "--save") {
            save_iteration = std::stoull(value());
            save_file = value();
        } else if (a == "--help" || a == "-h") {
            std::printf("usage: shapeword_fuzz [target|all] [--iterations N] [--seed S] [--from I] [--save I file]\ntargets:");
            for (const std::string& t : fuzz::targets()) std::printf(" %s", t.c_str());
            std::printf("\n");
            return 0;
        } else {
            target = a;
        }
    }

    const std::filesystem::path work = std::filesystem::temp_directory_path() / ("shapeword_fuzz_" + std::to_string(seed));  // several may run at once
    std::filesystem::remove_all(work);
    std::filesystem::create_directories(work);
    if (!save_file.empty()) {
        const std::vector<std::uint8_t> bytes = fuzz::input(target, seed, save_iteration, work);
        std::ofstream out(save_file, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        std::printf("wrote %zu bytes\n", bytes.size());
        return 0;
    }
    std::vector<std::string> chosen = target == "all" ? fuzz::targets() : std::vector<std::string>{target};
    for (const std::string& t : chosen) {
        current_target = t.c_str();
        current_seed = seed;
        const auto start = std::chrono::steady_clock::now();
        fuzz::Stats total;
        // In slices along the target's batches, so a finding names the batch that holds it.
        const std::size_t batch = fuzz::batch_size(t);
        for (std::size_t i = from; i < from + iterations;) {
            const std::size_t end = std::min(from + iterations, (i / batch + 1) * batch);
            current_iteration = i;
            current_count = end - i;
            total.add(fuzz::run(t, seed, i, end - i, work));
            i = end;
        }
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        std::printf("%-9s %8zu runs  %8zu accepted  %8zu refused  %7.1f s\n", t.c_str(), total.runs, total.accepted, total.refused, seconds);
        if (!total.slowest.empty()) {
            std::vector<std::pair<double, std::string>> slow;
            for (const auto& [name, s] : total.slowest) slow.emplace_back(s, name);
            std::sort(slow.rbegin(), slow.rend());
            std::printf("          slowest calls:");
            for (std::size_t k = 0; k < std::min<std::size_t>(6, slow.size()); ++k) std::printf(" %s %.0f ms", slow[k].second.c_str(), slow[k].first * 1000.0);
            std::printf("\n          slowest: %s %s\n", slow[0].second.c_str(), total.slowest_call[slow[0].second].c_str());
        }
        std::fflush(stdout);
    }
    std::filesystem::remove_all(work);
    return 0;
}

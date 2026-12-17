#pragma once

// Fuzzing of everything Shapeword reads from outside: glTF files, scene files, images, panoramas,
// MCP messages and tool arguments. Inputs are valid files and calls, mutated byte by byte and,
// inside the JSON parts of containers, value by value (then repacked so they pass the outer
// checks). Readers must refuse bad input with an exception, never crash. Every iteration is
// reproducible from the seed and its number.

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace fuzz {

struct Stats {
    std::size_t runs = 0;
    std::size_t accepted = 0;  // inputs read without complaint
    std::size_t refused = 0;   // inputs refused with an error, as they should be
    std::map<std::string, double> slowest;  // commands: the longest single call of each tool, in seconds
    std::map<std::string, std::string> slowest_call;  // and its iteration and arguments

    void add(const Stats& other);
};

// How many iterations run on one fresh seed scene (and are named together by a finding).
std::size_t batch_size(const std::string& target);

// glb, gltf, scene, png, jpeg, hdr, mcp, commands
std::vector<std::string> targets();

// Runs iterations [first, first + count) of a target. `work` is an empty folder for files.
// Throws std::invalid_argument for an unknown target; a crash is a finding.
Stats run(const std::string& target, std::uint64_t seed, std::size_t first, std::size_t count, const std::filesystem::path& work);

// The input of one iteration of a file target (empty for mcp and commands), to save and study.
std::vector<std::uint8_t> input(const std::string& target, std::uint64_t seed, std::size_t iteration, const std::filesystem::path& work);

}  // namespace fuzz

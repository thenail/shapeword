#pragma once

// Running a saved list of tool calls (an example, a test, a repeatable build of a scene), and the
// tool reference generated from the tools' own descriptions.

#include <cstdio>
#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"

namespace shapeword::app {

// A script is a JSON object:
//   {"description": "...", "steps": [{"tool": "create_primitive", "arguments": {...},
//                                     "save_image": "view.png"}, ...]}
// "arguments" may be left out; "save_image" writes the first image the step returns (capture_view)
// to a .png file in the export folder, replacing an earlier one. Steps run in order and the script stops at the first failure.
// Each step's result is written to `log` as one line. Returns the number of the failed step
// (counted from 1), or 0 when every step worked. Throws std::invalid_argument for a malformed script.
int run_script(CommandProcessor& processor, const nlohmann::json& script, std::FILE* log);

// Reads and parses a script file (at most 16 MB).
nlohmann::json read_script(const std::filesystem::path& path);

// Markdown describing every tool and its arguments, from MCP tool definitions.
std::string tool_reference(const nlohmann::json& tools, const std::string& version);

}  // namespace shapeword::app

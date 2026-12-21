#pragma once

// Registering Shapeword as an MCP server with AI clients (Claude Desktop, Claude Code).

#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace shapeword::app {

// How a client starts Shapeword.
struct ServerEntry {
    std::filesystem::path command;  // shapeword.exe
    std::vector<std::string> args{"--mcp"};
};

// The "mcpServers" entry Claude Desktop needs.
nlohmann::json desktop_entry(const ServerEntry& entry);

// Adds (or with `remove`, takes out) the "shapeword" server in a Claude Desktop config document,
// keeping every other setting. Throws std::invalid_argument when the document is not a config
// (not an object, or "mcpServers" not an object). Returns whether anything changed.
bool update_desktop_config(nlohmann::json& config, const ServerEntry& entry, bool remove);

struct SetupReport {
    std::filesystem::path config;
    bool changed = false;
    bool existed = false;            // the config file was there before
    std::filesystem::path backup;    // the previous file, if it was replaced
    std::string text;                // the config as written (or as it would be, for a dry run)
};

// Reads the Claude Desktop config at `config` (missing is fine: a new one is made), updates it and,
// unless `dry_run`, saves it: the old file is kept as <name>.bak and the new one replaces it in one
// step, so a crash never leaves half a file. A file that is not valid JSON is never overwritten.
SetupReport setup_desktop(const std::filesystem::path& config, const ServerEntry& entry, bool remove, bool dry_run);

// Where Claude Desktop keeps its config on this computer. Windows: %APPDATA%\Claude, or the folder
// of the Microsoft Store version when only that exists; empty when there is no %APPDATA%. macOS:
// ~/Library/Application Support/Claude. Linux: $XDG_CONFIG_HOME/Claude (~/.config/Claude). Empty
// when there is no home folder.
std::filesystem::path default_desktop_config();

// The command that registers (or removes) Shapeword with Claude Code for all projects.
std::vector<std::string> claude_code_command(const ServerEntry& entry, bool remove);
// The command as one line to paste into a terminal.
std::string command_line(const std::vector<std::string>& command);

// A path as UTF-8 text, for messages (path::string() fails for names outside the code page).
std::string path_text(const std::filesystem::path& path);

// The path of the running executable; in the Microsoft Store package, its execution alias.
std::filesystem::path executable_path();

}  // namespace shapeword::app

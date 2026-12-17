#pragma once

#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"
#include "shapeword/mcp/server.hpp"
#include "shapeword/viewer/viewer.hpp"

namespace shapeword::app {

// The version of this build, e.g. "1.0.0".
const char* version();

// Registers capture_view. With no viewer it reports that rendering is unavailable.
void add_capture_command(CommandProcessor& processor, Viewer* viewer);

// MCP tool definitions for every registered command.
nlohmann::json tool_definitions(const CommandProcessor& processor);

// Converts a command result into an MCP CallToolResult.
nlohmann::json to_call_tool_result(const CommandResult& result);

// An MCP server whose tools are the processor's commands.
mcp::Server make_mcp_server(CommandProcessor& processor);

}  // namespace shapeword::app

#pragma once

#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include <nlohmann/json.hpp>

namespace shapeword::mcp {

struct ServerInfo {
    std::string name;
    std::string version;
    std::string instructions;  // sent to the client on initialize: how to use this server
};

// Thrown by a CallTool handler when the tool name is not known.
class UnknownToolError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// Model Context Protocol server logic (JSON-RPC 2.0), independent of the transport.
// Feed it one message at a time; it returns the reply to send, if any.
class Server {
public:
    // Returns the tool definitions: [{name, description, inputSchema, ...}, ...]
    using ListTools = std::function<nlohmann::json()>;
    // Runs a tool and returns an MCP CallToolResult: {content: [...], isError: bool}.
    using CallTool = std::function<nlohmann::json(const std::string& name, const nlohmann::json& arguments)>;

    Server(ServerInfo info, ListTools list_tools, CallTool call_tool);

    // Handles one JSON-RPC message. Returns the response as a single line of JSON,
    // or nothing for notifications and for responses sent by the client.
    std::optional<std::string> handle_message(std::string_view message);

    bool initialized() const { return initialized_; }
    const std::string& client_name() const { return client_name_; }

private:
    nlohmann::json initialize(const nlohmann::json& params);

    ServerInfo info_;
    ListTools list_tools_;
    CallTool call_tool_;
    bool initialized_ = false;
    std::string client_name_;
};

// Standard base64 with padding.
std::string base64_encode(const void* data, std::size_t size);

}  // namespace shapeword::mcp

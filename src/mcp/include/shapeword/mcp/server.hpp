#pragma once

#include <chrono>
#include <functional>
#include <deque>
#include <mutex>
#include <memory>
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

    // How a running tool is stopped. Both are called with a lock held, so they must only set a flag.
    struct Stopping {
        std::function<void()> begin;   // a tool starts: forget an earlier stop
        std::function<void()> cancel;  // stop the one that runs; from the thread that calls take_cancellation
    };
    void set_stopping(Stopping stopping) { stopping_ = std::move(stopping); }
    // From any thread, for every message as it arrives, also while a tool runs: if it cancels a request
    // (notifications/cancelled), stops that one, or keeps it from starting. A cancelled request gets no reply.
    void take_cancellation(std::string_view message);

    // Where progress goes: sends one line to the client.
    void set_notify(std::function<void(const std::string& line)> notify) { notify_ = std::move(notify); }
    // How far the running tool is, 0 to 1. Sent if the client asked for it, twice a second at most.
    // From the thread that calls handle_message.
    void progress(double fraction, const std::string& what);

    bool initialized() const { return initialized_; }
    const std::string& client_name() const { return client_name_; }

private:
    nlohmann::json initialize(const nlohmann::json& params);
    std::optional<std::string> call(const nlohmann::json& id, const nlohmann::json& params);

    ServerInfo info_;
    ListTools list_tools_;
    CallTool call_tool_;
    bool initialized_ = false;
    std::string client_name_;

    Stopping stopping_;
    std::function<void(const std::string&)> notify_;
    nlohmann::json progress_token_;  // of the running tool; null: nobody asked
    double progress_sent_ = 0.0;
    std::chrono::steady_clock::time_point progress_at_{};
    // Shared with the thread that reads messages; behind a pointer so that a Server can be moved.
    struct Requests {
        std::mutex mutex;
        nlohmann::json running;                // the id of the running tool call, or null
        bool running_cancelled = false;
        std::deque<nlohmann::json> cancelled;  // ids that have not started, the newest last
    };
    std::unique_ptr<Requests> requests_ = std::make_unique<Requests>();
};

// Standard base64 with padding.
std::string base64_encode(const void* data, std::size_t size);

}  // namespace shapeword::mcp

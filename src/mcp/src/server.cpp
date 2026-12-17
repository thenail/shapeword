#include "shapeword/mcp/server.hpp"

#include <array>
#include <utility>

namespace shapeword::mcp {
namespace {

using nlohmann::json;

// Protocol revisions this server can speak, newest first.
constexpr std::array<const char*, 4> kProtocolVersions = {"2025-11-25", "2025-06-18", "2025-03-26", "2024-11-05"};
constexpr const char* kDefaultProtocolVersion = "2025-06-18";

namespace error_code {
constexpr int kParseError = -32700;
constexpr int kInvalidRequest = -32600;
constexpr int kMethodNotFound = -32601;
constexpr int kInvalidParams = -32602;
constexpr int kInternalError = -32603;
}  // namespace error_code

std::string serialize(const json& message) {
    // One line, and never throw on invalid UTF-8 coming from tool output.
    return message.dump(-1, ' ', false, json::error_handler_t::replace);
}

std::string make_result(const json& id, json result) {
    return serialize({{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}});
}

std::string make_error(const json& id, int code, const std::string& message) {
    return serialize({{"jsonrpc", "2.0"}, {"id", id}, {"error", {{"code", code}, {"message", message}}}});
}

}  // namespace

Server::Server(ServerInfo info, ListTools list_tools, CallTool call_tool)
    : info_(std::move(info)), list_tools_(std::move(list_tools)), call_tool_(std::move(call_tool)) {}

json Server::initialize(const json& params) {
    std::string version = kDefaultProtocolVersion;
    if (params.contains("protocolVersion") && params["protocolVersion"].is_string()) {
        const std::string requested = params["protocolVersion"].get<std::string>();
        for (const char* supported : kProtocolVersions) {
            if (requested == supported) {
                version = requested;
            }
        }
    }
    if (params.contains("clientInfo") && params["clientInfo"].is_object()) {
        client_name_ = params["clientInfo"].value("name", "");
    }
    initialized_ = true;

    json result = {
        {"protocolVersion", version},
        {"capabilities", {{"tools", {{"listChanged", false}}}}},
        {"serverInfo", {{"name", info_.name}, {"version", info_.version}}},
    };
    if (!info_.instructions.empty()) {
        result["instructions"] = info_.instructions;
    }
    return result;
}

std::optional<std::string> Server::handle_message(std::string_view message) {
    json request;
    try {
        request = json::parse(message);
    } catch (const json::parse_error&) {
        return make_error(nullptr, error_code::kParseError, "Parse error: the message is not valid JSON");
    }
    if (!request.is_object()) {
        return make_error(nullptr, error_code::kInvalidRequest, "Invalid request: expected a JSON object");
    }

    const bool is_notification = !request.contains("id");
    const json id = is_notification ? json(nullptr) : request["id"];
    if (!request.contains("method")) {
        return std::nullopt;  // a response to a request we never send; ignore it
    }
    if (!request["method"].is_string()) {
        return is_notification ? std::nullopt
                               : std::optional(make_error(id, error_code::kInvalidRequest, "Invalid request: 'method' must be a string"));
    }
    const std::string method = request["method"].get<std::string>();
    const json params = request.contains("params") ? request["params"] : json::object();

    if (is_notification) {
        return std::nullopt;  // notifications/initialized, notifications/cancelled, ...: nothing to do
    }

    try {
        if (method == "initialize") {
            return make_result(id, initialize(params));
        }
        if (method == "ping") {
            return make_result(id, json::object());
        }
        if (method == "tools/list") {
            return make_result(id, {{"tools", list_tools_()}});
        }
        if (method == "tools/call") {
            if (!params.is_object() || !params.contains("name") || !params["name"].is_string()) {
                return make_error(id, error_code::kInvalidParams, "Invalid params: 'name' must be a string");
            }
            const json arguments = params.contains("arguments") ? params["arguments"] : json::object();
            return make_result(id, call_tool_(params["name"].get<std::string>(), arguments));
        }
        return make_error(id, error_code::kMethodNotFound, "Method not found: " + method);
    } catch (const UnknownToolError& e) {
        return make_error(id, error_code::kInvalidParams, e.what());
    } catch (const json::exception& e) {
        return make_error(id, error_code::kInvalidParams, std::string("Invalid params: ") + e.what());
    } catch (const std::exception& e) {
        return make_error(id, error_code::kInternalError, std::string("Internal error: ") + e.what());
    }
}

}  // namespace shapeword::mcp

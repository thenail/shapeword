#include "shapeword/mcp/server.hpp"

#include <algorithm>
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

void Server::take_cancellation(std::string_view message) {
    if (message.find("notifications/cancelled") == std::string_view::npos) return;  // most messages: not even parsed
    const json note = json::parse(message, nullptr, false);
    if (!note.is_object() || note.contains("id") || !note.contains("method") || note["method"] != "notifications/cancelled") return;
    if (!note.contains("params") || !note["params"].is_object() || !note["params"].contains("requestId")) return;
    const json& id = note["params"]["requestId"];
    if (!id.is_string() && !id.is_number()) return;
    std::lock_guard lock(requests_->mutex);
    if (requests_->running == id) {
        requests_->running_cancelled = true;
        if (stopping_.cancel) stopping_.cancel();
        return;
    }
    // Still waiting, or answered already: then the id does not come again.
    requests_->cancelled.push_back(id);
    if (requests_->cancelled.size() > 64) requests_->cancelled.pop_front();
}

void Server::progress(double fraction, const std::string& what) {
    if (!notify_ || progress_token_.is_null()) return;
    const auto now = std::chrono::steady_clock::now();
    // It must grow with every message, and need not be told often.
    if (!(fraction > progress_sent_) || now - progress_at_ < std::chrono::milliseconds(500)) return;
    progress_sent_ = fraction;
    progress_at_ = now;
    json params = {{"progressToken", progress_token_}, {"progress", fraction}, {"total", 1.0}};
    if (!what.empty()) params["message"] = what;
    notify_(serialize({{"jsonrpc", "2.0"}, {"method", "notifications/progress"}, {"params", std::move(params)}}));
}

std::optional<std::string> Server::call(const json& id, const json& params) {
    {
        std::lock_guard lock(requests_->mutex);
        auto& waiting = requests_->cancelled;
        if (const auto it = std::find(waiting.begin(), waiting.end(), id); it != waiting.end()) {
            waiting.erase(it);
            return std::nullopt;
        }
        requests_->running = id;
        requests_->running_cancelled = false;
        if (stopping_.begin) stopping_.begin();
    }
    progress_sent_ = 0.0;
    progress_at_ = std::chrono::steady_clock::now();
    if (params.contains("_meta") && params["_meta"].is_object() && params["_meta"].contains("progressToken")) {
        const json& token = params["_meta"]["progressToken"];
        if (token.is_string() || token.is_number_integer()) progress_token_ = token;
    }
    // Whatever happens, the request is over when this returns.
    const auto finish = [&] {
        progress_token_ = nullptr;
        std::lock_guard lock(requests_->mutex);
        requests_->running = nullptr;
        return requests_->running_cancelled;
    };
    try {
        const json arguments = params.contains("arguments") ? params["arguments"] : json::object();
        json result = call_tool_(params["name"].get<std::string>(), arguments);
        if (finish()) return std::nullopt;
        return make_result(id, std::move(result));
    } catch (...) {
        if (finish()) return std::nullopt;
        throw;
    }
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
        return std::nullopt;  // nothing to do; notifications/cancelled was seen by take_cancellation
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
            return call(id, params);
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

// MCP protocol handling, independent of any transport.

#include <string>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/mcp/server.hpp"

using nlohmann::json;
using shapeword::mcp::Server;

namespace {

Server make_server() {
    return Server(
        {"test-server", "1.0", "Use the echo tool."},
        [] { return json::array({{{"name", "echo"}, {"description", "Echo"}, {"inputSchema", {{"type", "object"}}}}}); },
        [](const std::string& name, const json& args) -> json {
            if (name != "echo") {
                throw shapeword::mcp::UnknownToolError("Unknown tool: " + name);
            }
            return {{"content", {{{"type", "text"}, {"text", args.dump()}}}}, {"isError", false}};
        });
}

json send(Server& server, const json& message) {
    const auto reply = server.handle_message(message.dump());
    if (!reply) {
        return nullptr;
    }
    CHECK(reply->find('\n') == std::string::npos);  // stdio transport: one message per line
    return json::parse(*reply);
}

void test_handshake() {
    test::context = "mcp handshake";
    Server server = make_server();
    CHECK(!server.initialized());

    const json reply = send(server, {{"jsonrpc", "2.0"},
                                     {"id", 1},
                                     {"method", "initialize"},
                                     {"params",
                                      {{"protocolVersion", "2025-06-18"},
                                       {"capabilities", json::object()},
                                       {"clientInfo", {{"name", "claude-code"}, {"version", "2"}}}}}});
    CHECK(reply["jsonrpc"] == "2.0" && reply["id"] == 1);
    CHECK(reply["result"]["protocolVersion"] == "2025-06-18");
    CHECK(reply["result"]["serverInfo"]["name"] == "test-server");
    CHECK(reply["result"]["capabilities"].contains("tools"));
    CHECK(reply["result"]["instructions"] == "Use the echo tool.");
    CHECK(server.initialized() && server.client_name() == "claude-code");

    const json old = send(server, {{"jsonrpc", "2.0"}, {"id", "a"}, {"method", "initialize"},
                                   {"params", {{"protocolVersion", "1999-01-01"}}}});
    CHECK(old["id"] == "a");
    CHECK(old["result"]["protocolVersion"] == "2025-06-18");  // falls back to a version we speak

    CHECK(send(server, {{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}).is_null());
    CHECK(send(server, {{"jsonrpc", "2.0"}, {"id", 2}, {"method", "ping"}})["result"] == json::object());
}

void test_tools() {
    test::context = "mcp tools";
    Server server = make_server();

    json reply = send(server, {{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/list"}});
    CHECK(reply["result"]["tools"].size() == 1 && reply["result"]["tools"][0]["name"] == "echo");

    reply = send(server, {{"jsonrpc", "2.0"},
                          {"id", 4},
                          {"method", "tools/call"},
                          {"params", {{"name", "echo"}, {"arguments", {{"x", 1}}}}}});
    CHECK(reply["result"]["content"][0]["text"] == R"({"x":1})");

    reply = send(server, {{"jsonrpc", "2.0"}, {"id", 5}, {"method", "tools/call"}, {"params", {{"name", "nope"}}}});
    CHECK(reply["error"]["code"] == -32602);

    reply = send(server, {{"jsonrpc", "2.0"}, {"id", 6}, {"method", "tools/call"}, {"params", json::object()}});
    CHECK(reply["error"]["code"] == -32602);
}

void test_errors() {
    test::context = "mcp errors";
    Server server = make_server();

    json reply = send(server, {{"jsonrpc", "2.0"}, {"id", 7}, {"method", "resources/list"}});
    CHECK(reply["error"]["code"] == -32601);

    const auto bad = server.handle_message("{not json");
    CHECK(bad.has_value() && json::parse(*bad)["error"]["code"] == -32700);
    CHECK(bad.has_value() && json::parse(*bad)["id"].is_null());

    reply = send(server, json::array({1, 2}));
    CHECK(reply["error"]["code"] == -32600);

    // A response from the client (we never send requests) is ignored.
    CHECK(send(server, {{"jsonrpc", "2.0"}, {"id", 8}, {"result", json::object()}}).is_null());
}

void test_base64() {
    test::context = "base64";
    using shapeword::mcp::base64_encode;
    const auto encode = [](const std::string& s) { return base64_encode(s.data(), s.size()); };
    CHECK(encode("").empty());
    CHECK(encode("f") == "Zg==");
    CHECK(encode("fo") == "Zm8=");
    CHECK(encode("foo") == "Zm9v");
    CHECK(encode("foobar") == "Zm9vYmFy");
    const unsigned char bytes[] = {0xFF, 0x00, 0xFE};
    CHECK(base64_encode(bytes, 3) == "/wD+");
}

}  // namespace

void run_mcp_tests() {
    test_handshake();
    test_tools();
    test_errors();
    test_base64();
}

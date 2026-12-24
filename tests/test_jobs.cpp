// Long work: stopping it, and saying how far it is.

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/job.hpp"
#include "shapeword/mcp/server.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void test_parts() {
    test::context = "parts of a job";
    std::vector<double> told;
    job::set_reporter([&](double fraction, const std::string&) { told.push_back(fraction); });
    job::progress(0.5);
    {
        const job::Part second(0.5, 1.0);
        job::progress(0.5);
        const job::Part last(0.5, 1.0);
        job::progress(2.0);
    }
    job::progress(0.25);
    job::set_reporter({});
    job::progress(0.9);
    CHECK((told == std::vector<double>{0.5, 0.75, 1.0, 0.25}));
}

// Each kind of long work stops when asked to and leaves the scene as it was.
void test_stopping() {
    test::context = "stopping long work";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Table"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Cloth"}, {"size", 3}, {"location", {0, 0, 2.5}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {6, -6, 4}}, {"look_at", {0, 0, 1}}}).ok);
    const std::pair<const char*, json> work[] = {
        {"render_image", {{"width", 64}, {"height", 48}, {"samples", 64}}},
        {"drop_objects", {{"names", {"Table"}}}},
        {"simulate_cloth", {{"names", {"Cloth"}}}},
    };
    for (const auto& [tool, args] : work) {
        // Asked to stop at its first sign of progress.
        int told = 0;
        job::begin();
        job::set_reporter([&](double, const std::string&) {
            ++told;
            job::cancel();
        });
        const std::uint64_t revision = p.revision();
        const CommandResult stopped = p.execute(tool, args);
        job::set_reporter({});
        CHECK(told == 1);
        CHECK(!stopped.ok && stopped.data.value("error", std::string()).find("cancelled") != std::string::npos);
        CHECK(p.revision() == revision);
        job::begin();
    }
    CHECK(p.execute("render_image", work[0].second).ok);  // the next one runs
}

// A paused job stands still, its time limit too, and goes on or ends when told.
void test_pausing() {
    test::context = "pausing a job";
    job::begin();
    CHECK(!job::paused() && job::paused_seconds() == 0.0);
    job::resume();  // nothing to resume
#ifndef __EMSCRIPTEN__
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {6, -6, 4}}, {"look_at", {0, 0, 1}}}).ok);
    const json args = {{"width", 160}, {"height", 120}, {"samples", 24}};
    const CommandResult plain = p.execute("render_image", args);
    CHECK(plain.ok);
    int told = 0;
    job::begin();
    std::thread later;
    job::set_reporter([&](double, const std::string&) {
        if (++told != 1) return;
        job::pause();
        later = std::thread([] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            job::resume();
        });
    });
    json limited = args;
    limited["max_seconds"] = plain.data["seconds"].get<double>() * 3.0 + 1.0;
    const auto start = std::chrono::steady_clock::now();
    const CommandResult held = p.execute("render_image", limited);
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    later.join();
    job::set_reporter({});
    CHECK(held.ok && took >= 1.4 && job::paused_seconds() >= 1.4);
    CHECK(held.ok && held.data["seconds"].get<double>() < took - 1.3);
    CHECK(held.ok && plain.ok && held.images[0].bytes == plain.images[0].bytes);  // the same picture

    // Cancelled while it stands still.
    job::begin();
    CHECK(job::paused_seconds() == 0.0);
    job::pause();
    std::thread stop([] {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        job::cancel();
    });
    CHECK(!p.execute("render_image", args).ok);
    stop.join();
    job::begin();
    CHECK(!job::paused() && p.execute("render_image", args).ok);
#endif
}

json call(int id, const char* tool, bool progress = false) {
    json params = {{"name", tool}, {"arguments", json::object()}};
    if (progress) params["_meta"] = {{"progressToken", "p" + std::to_string(id)}};
    return {{"jsonrpc", "2.0"}, {"id", id}, {"method", "tools/call"}, {"params", params}};
}

std::string cancel(const json& id) {
    return json{{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"}, {"params", {{"requestId", id}, {"reason", "test"}}}}.dump();
}

void test_requests() {
    test::context = "cancelled requests";
    int ran = 0;
    mcp::Server* self = nullptr;
    mcp::Server server({"test", "1", ""}, [] { return json::array(); },
                       [&](const std::string& name, const json&) -> json {
                           ++ran;
                           if (name == "cancelled") {
                               // The message comes in on another thread while this runs.
                               std::thread([&] { self->take_cancellation(cancel(1)); }).join();
                               CHECK(job::cancelled());
                               job::check();
                           }
                           if (name == "other") {
                               std::thread([&] { self->take_cancellation(cancel(99)); }).join();
                               CHECK(!job::cancelled());
                           }
                           if (name == "slow") {
                               for (int i = 1; i <= 4; ++i) {
                                   std::this_thread::sleep_for(std::chrono::milliseconds(300));
                                   self->progress(0.25 * i, "step " + std::to_string(i));
                               }
                               self->progress(0.1, "back");
                           }
                           return {{"content", json::array()}, {"isError", false}};
                       });
    self = &server;
    server.set_stopping({job::begin, job::cancel});
    std::vector<json> sent;
    server.set_notify([&](const std::string& line) { sent.push_back(json::parse(line)); });

    CHECK(!server.handle_message(call(1, "cancelled").dump()) && ran == 1);  // no reply
    CHECK(server.handle_message(call(2, "other").dump()).has_value() && !job::cancelled());
    // Cancelled while it waits: it never runs. Its number again later is another request.
    server.take_cancellation(cancel(3));
    CHECK(!server.handle_message(call(3, "x").dump()) && ran == 2);
    CHECK(server.handle_message(call(3, "x").dump()).has_value() && ran == 3);
    // 4 and "4" are two requests.
    server.take_cancellation(cancel("4"));
    CHECK(server.handle_message(call(4, "x").dump()).has_value());
    // What is not a cancel does nothing.
    for (const char* text : {"", "notifications/cancelled", "[\"notifications/cancelled\"]", R"({"method":"notifications/cancelled"})",
                             R"({"method":"notifications/cancelled","params":{"requestId":null}})", R"({"method":"notifications/cancelled","params":[5]})"}) {
        server.take_cancellation(text);
    }
    CHECK(server.handle_message(call(5, "x").dump()).has_value());

    // Progress only when asked for, not too often, and always growing.
    CHECK(server.handle_message(call(6, "slow").dump()).has_value() && sent.empty());
    CHECK(server.handle_message(call(7, "slow", true).dump()).has_value());
    CHECK(!sent.empty() && sent.size() <= 3);
    double last = 0.0;
    for (const json& note : sent) {
        CHECK(note["method"] == "notifications/progress" && !note.contains("id") && note["params"]["progressToken"] == "p7");
        CHECK(note["params"]["progress"].get<double>() > last && note["params"].contains("message"));
        last = note["params"]["progress"].get<double>();
    }
    sent.clear();
    server.progress(1.0, "nothing runs");
    CHECK(sent.empty());
}

}  // namespace

void run_job_tests() {
    test_parts();
    test_stopping();
    test_pausing();
#ifndef __EMSCRIPTEN__  // one thread there
    test_requests();
#endif
}

// The queue of renders: what is kept on disk, when a render may start, and the worker that makes them.

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "live_link.hpp"
#include "presence.hpp"
#include "render_queue.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/image.hpp"

using namespace shapeword;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

struct Folder {
    fs::path path = fs::temp_directory_path() / ("shapeword-queue-test-" + std::to_string(std::random_device{}()));
    Folder() { fs::create_directories(path / "pictures"); }
    ~Folder() {
        std::error_code error;
        fs::remove_all(path, error);
    }
    fs::path queue() const { return path / "queue"; }
    std::string picture(const char* name) const {
        const std::u8string text = (path / "pictures" / name).u8string();
        return {text.begin(), text.end()};
    }
};

// Nobody has touched the computer for this long, on mains power.
app::Surroundings unused(double minutes, bool battery = false) { return {minutes * 60.0, battery, app::now_ms()}; }

void build(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Block"}, {"location", {0, 0, 1}}, {"color", "#cc4422"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {6, -6, 4}}, {"look_at", {0, 0, 1}}}).ok);
}

std::vector<std::uint8_t> bytes_of(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string error_of(const CommandResult& r) { return r.ok ? "" : r.data.value("error", std::string()); }

void test_when() {
    test::context = "when a queued render may start";
    app::QueuedRender r;
    r.job = {{"name", "Street"}, {"render", json::object()}, {"idle_minutes", 10}, {"width", 3840}, {"height", 2160}, {"frames", 1}};
    CHECK(r.status() == "waiting" && !r.finished() && r.title() == "Street, 3840 x 2160");
    CHECK(r.blocked_by(unused(11)).empty());
    CHECK(r.blocked_by(unused(9)).find("10 minutes") != std::string::npos);
    CHECK(r.blocked_by(unused(11, true)).find("plugged in") != std::string::npos);
    CHECK(!r.blocked_by({std::nullopt, false, app::now_ms()}).empty());
    r.job["after_ms"] = app::now_ms() + 60'000;
    CHECK(r.blocked_by(unused(60)).find("waits until ") == 0);
    CHECK(r.waits_for(app::now_ms()).find(" and nobody") != std::string::npos);
    r.job["after_ms"] = app::now_ms() - 1;
    CHECK(r.blocked_by(unused(60)).empty());
    r.job["idle_minutes"] = 0;  // at once, whatever the user does
    CHECK(r.blocked_by({std::nullopt, true, app::now_ms()}).empty() && r.waits_for(app::now_ms()) == "next in line");
    r.job["frames"] = 240;
    CHECK(r.title() == "Street, 240 frames");
    r.state = {{"status", "rendering"}};
    r.cancel_asked = true;
    CHECK(r.status() == "cancelled" && r.finished());
    r.state = {{"status", "done"}};
    CHECK(r.status() == "done");
}

void test_tools() {
    test::context = "queueing a render";
    const Folder folder;
    const app::RenderQueue queue(folder.queue());
    CHECK(queue.list().empty() && !queue.waiting() && !queue.worker_running() && queue.lines(app::now_ms()).empty());
    CommandProcessor p;
    int started = 0;
    app::Surroundings around = unused(0);
    app::add_queue_commands(p, queue, [&] { ++started; }, [&] { return around; });
    CHECK(error_of(p.execute("queue_render", {{"render", {{"path", folder.picture("a.png")}}}})).find("no camera") != std::string::npos);
    build(p);
    const std::uint64_t revision = p.revision();

    // What render_image would refuse is refused now.
    const auto refused = [&](const json& args, const char* why) {
        const std::string error = error_of(p.execute("queue_render", args));
        CHECK(error.find(why) != std::string::npos);
        if (error.find(why) == std::string::npos) std::fprintf(stderr, "  expected '%s', got '%s'\n", why, error.c_str());
    };
    refused({{"render", json::object()}}, "path");
    refused({{"render", {{"path", folder.picture("a.jpg")}}}}, ".png");
    refused({{"render", {{"path", folder.picture("no/a.png")}}}}, "does not exist");
    refused({{"render", {{"path", folder.picture("a.png")}, {"colour", 1}}}}, "colour");
    refused({{"render", {{"path", folder.picture("a.png")}, {"max_seconds", 36001}}}}, "36000");
    refused({{"render", {{"path", folder.picture("a.png")}, {"skip_existing", true}}}}, "skip_existing");
    refused({{"render", "a.png"}}, "render");
    refused({{"render", {{"path", folder.picture("a.png")}}}, {"when", "later"}}, "when");
    refused({{"render", {{"path", folder.picture("a.png")}}}, {"when", "now"}, {"unused_minutes", 5}}, "unused_minutes");
    for (const char* time : {"", "22", "24:00", "7:60", "22:0", "x7:30", "07:30h"}) refused({{"render", {{"path", folder.picture("a.png")}}}, {"after", time}}, "after");
    around.unused_seconds.reset();
    refused({{"render", {{"path", folder.picture("a.png")}}}}, "now");
    around = unused(0);
    CHECK(started == 0 && !queue.waiting());
    CHECK(p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 1}}).ok);  // still renders at once itself
    CHECK(!p.execute("render_image", {{"max_seconds", 700}}).ok);

    const CommandResult first = p.execute("queue_render", {{"render", {{"path", folder.picture("a.png")}, {"width", 3840}, {"height", 2160}, {"samples", 512}, {"max_seconds", 7200}}}, {"name", "Block"}, {"after", "22:00"}});
    CHECK(first.ok && first.data["queued"] == 1 && first.data["ahead"] == 0 && first.data["file"] == "a.png" && started == 1);
    CHECK(first.ok && first.data["starts"].get<std::string>().find("22:00") != std::string::npos);
    refused({{"render", {{"path", folder.picture("a.png")}}}}, "render 1");  // the same file twice
    const CommandResult second = p.execute("queue_render", {{"render", {{"path", folder.picture("turn_####.png")}, {"frame_start", 0}, {"frame_end", 3}, {"gif", true}}}});
    CHECK(second.ok && second.data["queued"] == 2 && second.data["ahead"] == 1 && second.data["files"] == 5 && second.data["name"] == "turn");
    CHECK(p.revision() == revision && !fs::exists(folder.path / "pictures" / "a.png"));

    const CommandResult listed = p.execute("render_queue", json::object());
    CHECK(listed.ok && listed.data["renders"].size() == 2 && listed.data["worker_running"] == false && listed.data.contains("note"));
    CHECK(listed.ok && listed.data["renders"][0]["status"] == "waiting" && listed.data["renders"][0]["name"] == "Block");
    CHECK(listed.ok && listed.data["renders"][1]["files"]["last"] == "turn.gif");
    CHECK(queue.lines(app::now_ms()).size() == 2 && queue.lines(app::now_ms(), 1).back() == "and 1 more");
    CHECK(!p.execute("render_queue", {{"show", 1}}).ok && !p.execute("render_queue", {{"show", 9}}).ok);
    CHECK(!p.execute("render_queue", {{"cancel", 9}}).ok && !p.execute("render_queue", {{"cancel", "some"}}).ok);
    const CommandResult gone = p.execute("render_queue", {{"cancel", 1}});
    CHECK(gone.ok && gone.data["cancelled"] == json::array({1}) && gone.data["renders"][0]["status"] == "cancelled");
    CHECK(!fs::exists(folder.queue() / "1" / "scene.shapeword") && fs::exists(folder.queue() / "2" / "scene.shapeword"));
    CHECK(!p.execute("render_queue", {{"cancel", 1}}).ok);
    CHECK(p.execute("render_queue", {{"cancel", "all"}}).data["cancelled"] == json::array({2}) && !queue.waiting());
    CHECK(queue.lines(app::now_ms()).empty());

    // What is not well formed on disk is left out.
    fs::create_directories(folder.queue() / "7");
    fs::create_directories(folder.queue() / "x8");
    std::ofstream(folder.queue() / "7" / "job.json") << "{\"render\": 5";
    CHECK(queue.list().size() == 2);
    CHECK(queue.add({{"name", "x"}, {"render", json::object()}}, {1, 2, 3}) == 8);  // a number is never used twice
}

#ifndef __EMSCRIPTEN__

app::WorkerOptions quick(std::function<app::Surroundings()> look) {
    app::WorkerOptions options;
    options.look = std::move(look);
    options.look_every = std::chrono::milliseconds(5);
    options.rest = std::chrono::milliseconds(5);
    return options;
}

void test_worker() {
    test::context = "the render queue's worker";
    const Folder folder;
    const app::RenderQueue queue(folder.queue());
    CommandProcessor p;
    build(p);
    app::add_queue_commands(p, queue, {}, [] { return unused(0); });
    const json small = {{"path", folder.picture("still.png")}, {"width", 64}, {"height", 48}, {"samples", 4}, {"device", "cpu"}};
    json same = small;
    same["path"] = folder.picture("direct.png");
    CHECK(p.execute("render_image", same).ok);
    CHECK(p.execute("queue_render", {{"render", small}}).ok);
    CHECK(p.execute("queue_render", {{"render", {{"path", folder.picture("walk_##.png")}, {"width", 64}, {"height", 48}, {"samples", 2}, {"frame_start", 0}, {"frame_end", 3}, {"gif", true}, {"device", "cpu"}}}}).ok);
    // The scene goes on changing; the queue has its own.
    CHECK(p.execute("delete_objects", {{"names", {"Block"}}}).ok);
    {
        const auto held = queue.lock();
        CHECK(held && queue.worker_running() && !queue.lock());
        std::atomic<int> awake{0};
        app::WorkerOptions options = quick([] { return unused(30); });
        options.keep_awake = [&](bool on) { awake += on ? 1 : -1; };
        app::work_off(queue, options);
        CHECK(awake == 0);
    }
    CHECK(!queue.worker_running() && !queue.waiting());
    const std::vector<std::uint8_t> still = bytes_of(folder.path / "pictures" / "still.png");
    CHECK(!still.empty() && still == bytes_of(folder.path / "pictures" / "direct.png"));
    for (const char* name : {"walk_00.png", "walk_03.png", "walk.gif"}) CHECK(fs::exists(folder.path / "pictures" / name));
    const json list = queue.describe(app::now_ms());
    CHECK(list["renders"].size() == 2 && list["renders"][0]["status"] == "done" && list["renders"][1]["status"] == "done" && list["renders"][0].contains("finished"));
    CHECK(!fs::exists(folder.queue() / "1" / "scene.shapeword") && !fs::exists(folder.queue() / "2" / "out"));
    const CommandResult shown = p.execute("render_queue", {{"show", 2}});
    CHECK(shown.ok && shown.images.size() == 1 && !shown.images[0].bytes.empty());
    CHECK(queue.lines(app::now_ms()).size() == 2 && queue.lines(app::now_ms() + 13 * 3'600'000ull).empty());

    // A file that came there in the meantime is not touched: the picture stays in the queue's folder.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"location", {0, 0, 1}}}).ok);
    json other = small;
    other["path"] = folder.picture("mine.png");
    CHECK(p.execute("queue_render", {{"render", other}}).ok);
    std::ofstream(folder.path / "pictures" / "mine.png") << "mine";
    // And a scene that cannot be read fails by itself, not the worker.
    CHECK(queue.add({{"name", "broken"}, {"render", small}, {"idle_minutes", 0}}, {1, 2, 3}) == 4);
    app::work_off(queue, quick([] { return unused(30); }));
    CHECK(bytes_of(folder.path / "pictures" / "mine.png").size() == 4 && fs::exists(folder.queue() / "3" / "out" / "mine.png"));
    CHECK(queue.find(3) && queue.find(3)->status() == "done" && queue.find(3)->state.contains("note"));
    CHECK(queue.find(4) && queue.find(4)->status() == "failed" && queue.find(4)->state.contains("error"));
}

// Somebody comes back: it pauses, lets others by, goes on later with the frames it has, and can be stopped.
void test_interruptions() {
    test::context = "interrupted queued renders";
    const Folder folder;
    const app::RenderQueue queue(folder.queue());
    CommandProcessor p;
    build(p);
    app::add_queue_commands(p, queue, {}, [] { return unused(0); });
    const json frames = {{"path", folder.picture("long_###.png")}, {"width", 96}, {"height", 72}, {"samples", 16}, {"frame_start", 0}, {"frame_end", 11}, {"device", "cpu"}};
    CHECK(p.execute("queue_render", {{"render", frames}}).ok);
    const fs::path out = folder.queue() / "1" / "out";
    const auto made = [&] {
        std::error_code error;
        int n = 0;
        for (auto it = fs::directory_iterator(out, error); !error && it != fs::directory_iterator(); it.increment(error)) ++n;
        return n;
    };
    std::atomic<bool> away{true}, leave{false};
    app::WorkerOptions options = quick([&] { return unused(away ? 30 : 0); });
    options.stop = [&] { return leave.load(); };
    const auto until = [](const std::function<bool()>& what) {
        for (int i = 0; i < 6000 && !what(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        return what();
    };
    const auto status = [&](int id) {
        const auto r = queue.find(id);
        return r ? r->status() : std::string();
    };
    std::thread worker([&] {
        const auto lock = queue.lock();
        CHECK(lock != nullptr);
        app::work_off(queue, options);
    });
    CHECK(until([&] { return made() >= 2; }));
    away = false;
    CHECK(until([&] { return status(1) == "paused"; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const int held = made();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    CHECK(made() == held && held < 12);
    CHECK(queue.find(1)->state["reason"].get<std::string>().find("10 minutes") != std::string::npos);
    CHECK(queue.lines(app::now_ms()).front().find("paused at") != std::string::npos);
    // One that need not wait goes first.
    CHECK(p.execute("queue_render", {{"render", {{"path", folder.picture("now.png")}, {"width", 32}, {"height", 24}, {"samples", 2}}}, {"when", "now"}}).ok);
    CHECK(until([&] { return status(2) == "done"; }));
    CHECK(fs::exists(folder.path / "pictures" / "now.png") && status(1) == "waiting" && made() >= held);
    // The worker ends, as with the computer, and another one goes on with what is there.
    leave = true;
    worker.join();
    leave = false;
    const auto first_frame = fs::last_write_time(out / "long_000.png");
    away = true;
    app::work_off(queue, options);
    CHECK(status(1) == "done" && fs::exists(folder.path / "pictures" / "long_011.png"));
    CHECK(fs::last_write_time(folder.path / "pictures" / "long_000.png") == first_frame);

    // Stopped in the middle.
    json again = frames;
    again["path"] = folder.picture("stopped_###.png");
    CHECK(p.execute("queue_render", {{"render", again}}).ok);
    std::thread second([&] {
        const auto lock = queue.lock();  // without it nobody would be thought to work, and cancel() would clean up itself
        CHECK(lock != nullptr);
        app::work_off(queue, options);
    });
    CHECK(until([&] { return status(3) == "rendering"; }));
    CHECK(queue.cancel(3));
    second.join();
    CHECK(status(3) == "cancelled" && !fs::exists(folder.queue() / "3" / "out") && !fs::exists(folder.path / "pictures" / "stopped_000.png"));

    // One that brings the program down every time is given up.
    again["path"] = folder.picture("crash.png");
    again.erase("frame_start");
    again.erase("frame_end");
    CHECK(p.execute("queue_render", {{"render", again}}).ok);
    json state = {{"status", "rendering"}, {"interruptions", 5}, {"pictures", 0}};
    queue.set_state(*queue.find(4), state);
    app::work_off(queue, options);
    CHECK(status(4) == "failed");
}

#endif

}  // namespace

void run_render_queue_tests() {
    test_when();
    test_tools();
#ifndef __EMSCRIPTEN__
    test_worker();
    test_interruptions();
    // Whatever this computer is: it answers.
    const app::Surroundings now = app::look_around();
    CHECK(!now.unused_seconds || *now.unused_seconds >= 0.0);
    app::keep_awake(true);
    app::keep_awake(false);
#endif
}

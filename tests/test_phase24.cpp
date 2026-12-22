// Phase 24: watching an AI session live. The server sends the scene as shown, then only what
// changed; the viewer checks every update and keeps what it already has.

#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <string>
#include <thread>

#include "check.hpp"
#include "live_link.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"

using namespace shapeword;

namespace {

const Object* named(const Scene& scene, const std::string& name) {
    return scene.find_by_name(name);
}

void build(CommandProcessor& p) {
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 10}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Block"}, {"location", {0, 0, 1}}, {"color", "#cc6f45"}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Block"}, {"type", "bevel"}, {"width", 0.1}, {"segments", 3}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Gem"}, {"location", {3, 0, 1}}, {"flat_shading", true}}).ok);
    CHECK(p.execute("create_light", {{"type", "point"}, {"name", "Lamp"}, {"location", {2, 2, 4}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {8, -8, 5}}, {"look_at", {0, 0, 1}}}).ok);
}

void test_live_updates_send_only_changes() {
    test::context = "live updates send only changes";
    CommandProcessor p;
    build(p);
    io::LiveSceneWriter writer;
    io::LiveSceneReader reader;

    const std::vector<std::uint8_t> first = writer.write(p.scene());
    io::LoadedScene a = reader.read(first);
    CHECK(a.scene.objects().size() == p.scene().objects().size());
    // Shown as built: the bevel's result in place of the box and its modifier.
    const Object* block = named(a.scene, "Block");
    CHECK(block && block->modifiers.empty() && block->mesh);
    if (block && block->mesh) {
        CHECK(block->mesh->vertex_count() == named(p.scene(), "Block")->shown_mesh()->vertex_count());
        CHECK(block->mesh->vertex_count() > 24);
    }
    const Object* gem = named(a.scene, "Gem");
    CHECK(gem && gem->mesh && gem->mesh->vertex_count() == named(p.scene(), "Gem")->shown_mesh()->vertex_count());
    CHECK(a.scene.active_camera() != nullptr);
    CHECK(named(a.scene, "Lamp") && named(a.scene, "Lamp")->type == ObjectType::Light);

    // Moving something sends no geometry again, and the reader keeps the meshes it has.
    CHECK(p.execute("set_transform", {{"name", "Gem"}, {"location", {4, 1, 1}}}).ok);
    const std::vector<std::uint8_t> second = writer.write(p.scene());
    io::LoadedScene b = reader.read(second);
    std::fprintf(stderr, "  first update %zu bytes, after a move %zu bytes\n", first.size(), second.size());
    CHECK(second.size() * 4 < first.size());
    CHECK(named(b.scene, "Gem")->transform.translation.x == 4.0f);
    CHECK(named(b.scene, "Block")->mesh == named(a.scene, "Block")->mesh);
    CHECK(named(b.scene, "Gem")->mesh == named(a.scene, "Gem")->mesh);

    // A changed shape is sent; the others still are not.
    CHECK(p.execute("set_modifier", {{"name", "Block"}, {"modifier", "Bevel"}, {"segments", 1}}).ok);
    io::LoadedScene c = reader.read(writer.write(p.scene()));
    CHECK(named(c.scene, "Block")->mesh != named(b.scene, "Block")->mesh);
    CHECK(named(c.scene, "Block")->mesh->vertex_count() == named(p.scene(), "Block")->shown_mesh()->vertex_count());
    CHECK(named(c.scene, "Floor")->mesh == named(b.scene, "Floor")->mesh);

    // Deleting objects and clearing the scene come through too.
    CHECK(p.execute("delete_objects", {{"names", {"Gem"}}}).ok);
    io::LoadedScene d = reader.read(writer.write(p.scene()));
    CHECK(named(d.scene, "Gem") == nullptr && d.scene.objects().size() == p.scene().objects().size());
    CHECK(p.execute("clear_scene", nlohmann::json::object()).ok);
    io::LoadedScene e = reader.read(writer.write(p.scene()));
    CHECK(e.scene.objects().empty());
}

void test_live_updates_are_checked() {
    test::context = "live updates are checked";
    CommandProcessor p;
    build(p);
    io::LiveSceneWriter writer;
    const std::vector<std::uint8_t> first = writer.write(p.scene());
    CHECK(p.execute("set_transform", {{"name", "Gem"}, {"location", {4, 1, 1}}}).ok);
    const std::vector<std::uint8_t> second = writer.write(p.scene());

    // An update that refers to meshes this reader never got.
    {
        io::LiveSceneReader fresh;
        bool threw = false;
        try {
            (void)fresh.read(second);
        } catch (const std::invalid_argument& e) {
            threw = std::string(e.what()).find("does not have") != std::string::npos;
        }
        CHECK(threw);
    }
    // Updates are not scene files and scene files are not updates.
    {
        bool threw = false;
        try {
            (void)io::load_scene(first);
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
        threw = false;
        io::LiveSceneReader reader;
        try {
            (void)reader.read(io::save_scene(p.scene(), "test"));
        } catch (const std::invalid_argument&) {
            threw = true;
        }
        CHECK(threw);
    }
    // Damaged updates are refused, never crash.
    std::mt19937 random(24);
    int refused = 0;
    for (int round = 0; round < 300; ++round) {
        std::vector<std::uint8_t> bytes = first;
        const int flips = 1 + static_cast<int>(random() % 8);
        for (int i = 0; i < flips; ++i) bytes[random() % bytes.size()] = static_cast<std::uint8_t>(random());
        if (round % 7 == 0) bytes.resize(random() % bytes.size());
        io::LiveSceneReader reader;
        try {
            (void)reader.read(bytes);
        } catch (const std::invalid_argument&) {
            ++refused;
        }
    }
    CHECK(refused > 0);
}

void test_client_labels() {
    test::context = "client labels";
    CHECK(app::client_label("claude-ai", "System32") == "Claude Desktop");
    CHECK(app::client_label("claude-code", "ProjectB") == "Claude Code (ProjectB)");
    CHECK(app::client_label("", "x") == "an AI session");
    CHECK(app::client_label("cursor", "x") == "cursor");
}

app::LiveSession session(const std::string& id, std::uint64_t changed, bool ended = false) {
    app::LiveSession s;
    s.id = id;
    s.status = {{"changed", changed}};
    s.ended = ended;
    return s;
}

void test_following_sessions() {
    test::context = "following sessions";
    const std::uint64_t now = 1'000'000;
    // Nothing changed yet: stay where it is (nothing, at the start).
    CHECK(app::follow_session({session("a", 0), session("b", 0)}, "", now).empty());
    // The first change anywhere is followed.
    CHECK(app::follow_session({session("a", 0), session("b", now - 100)}, "", now) == "b");
    // Two busy sessions (an agent moving a cart every 0.1 s, another client adding a ball every 0.5 s,
    // as in the test drive): it stays on the one it shows instead of flipping on every change.
    for (int step = 0; step < 50; ++step) {
        const std::uint64_t t = now + step * 100;
        const std::uint64_t a = t;                      // changes every step
        const std::uint64_t b = t - (step % 5) * 100 + 50;  // sometimes newer than a
        CHECK(app::follow_session({session("a", a), session("b", b)}, "a", t + 60) == "a");
    }
    // Once the shown one is quiet, the busy one takes over...
    CHECK(app::follow_session({session("a", now - 20'000), session("b", now - 50)}, "a", now) == "b");
    // ...but a quiet session does not pull it away from one still changing.
    CHECK(app::follow_session({session("a", now - 20'000), session("b", now - 50)}, "b", now) == "b");
    // An ended session is left for one that changes; with none changing, its last scene stays.
    CHECK(app::follow_session({session("a", now - 10, true), session("b", now - 5'000)}, "a", now) == "b");
    CHECK(app::follow_session({session("a", now - 10, true), session("b", 0)}, "a", now) == "a");
}

// Waits up to `seconds` for `done`, polling the watcher.
template <typename F>
bool wait_for(app::LiveWatcher& watcher, F done, double seconds = 5.0) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds);
    while (std::chrono::steady_clock::now() < until) {
        watcher.poll();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

[[maybe_unused]] void test_watching_over_a_pipe() {
    test::context = "watching over a pipe";
    const std::string prefix = "shapeword-test-" + std::to_string(std::random_device{}()) + "-";
    CommandProcessor p;
    build(p);
    auto share = std::make_unique<app::LiveShare>(prefix);
    CHECK(share->pipe_name().rfind(prefix, 0) == 0);
    const nlohmann::json status = {{"client", "Claude Code (test)"}, {"objects", p.scene().objects().size()}, {"changed", 1}};

    app::LiveWatcher watcher(prefix);
    // The session shows up once its status arrives.
    bool listed = wait_for(watcher, [&] {
        share->publish(p.scene(), p.revision(), status);
        const auto sessions = watcher.sessions();
        return sessions.size() == 1 && sessions[0].status.value("client", std::string()) == "Claude Code (test)";
    });
    CHECK(listed);
    if (!listed) return;
    CHECK(share->viewers() == 1);
    const std::string id = watcher.sessions()[0].id;
    CHECK(id == share->pipe_name());
    CHECK(watcher.sessions()[0].changed() == 1);

    // Nothing comes before the viewer asks for it.
    share->publish(p.scene(), p.revision(), status);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(!watcher.take_scene());

    watcher.watch(id);
    std::optional<Scene> got;
    CHECK(wait_for(watcher, [&] {
        share->publish(p.scene(), p.revision(), status);
        if (!got) got = watcher.take_scene();
        return got.has_value();
    }));
    CHECK(got && got->objects().size() == p.scene().objects().size());

    // A change comes through; an unchanged scene is not sent again.
    CHECK(p.execute("set_transform", {{"name", "Gem"}, {"location", {-3, 2, 1}}}).ok);
    got.reset();
    CHECK(wait_for(watcher, [&] {
        share->publish(p.scene(), p.revision(), status);
        if (!got) got = watcher.take_scene();
        return got.has_value();
    }));
    CHECK(got && named(*got, "Gem") && named(*got, "Gem")->transform.translation.x == -3.0f);
    for (int i = 0; i < 10; ++i) {
        share->publish(p.scene(), p.revision(), status);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        watcher.poll();
    }
    CHECK(!watcher.take_scene());

    // Many quick changes: the viewer gets the latest, not a backlog.
    for (int i = 0; i < 30; ++i) {
        CHECK(p.execute("set_transform", {{"name", "Block"}, {"location", {0, 0, 1 + 0.1 * i}}}).ok);
        share->publish(p.scene(), p.revision(), status);
    }
    got.reset();
    CHECK(wait_for(watcher, [&] {
        share->publish(p.scene(), p.revision(), status);
        if (std::optional<Scene> s = watcher.take_scene()) got = std::move(s);
        return got && std::abs(named(*got, "Block")->transform.translation.z - 3.9f) < 1e-4f;
    }));

    // Stopping and following again starts from scratch.
    watcher.watch("");
    watcher.watch(id);
    got.reset();
    CHECK(wait_for(watcher, [&] {
        share->publish(p.scene(), p.revision(), status);
        if (!got) got = watcher.take_scene();
        return got.has_value();
    }));
    CHECK(got && got->objects().size() == p.scene().objects().size());

    // When the AI client stops the server, the session is marked ended and stays while shown.
    share.reset();
    CHECK(wait_for(watcher, [&] {
        const auto sessions = watcher.sessions();
        return sessions.size() == 1 && sessions[0].ended;
    }));
    watcher.watch("");
    CHECK(wait_for(watcher, [&] { return watcher.sessions().empty(); }));
}

[[maybe_unused]] void test_two_sessions() {
    test::context = "two sessions";
    const std::string prefix = "shapeword-test-" + std::to_string(std::random_device{}()) + "-";
    app::LiveShare first(prefix);
    // One process normally has one session; a second pipe of the same name is refused.
    bool refused = false;
    try {
        app::LiveShare again(prefix);
    } catch (const std::runtime_error&) {
        refused = true;
    }
    CHECK(refused);

    CommandProcessor p;
    build(p);
    app::LiveWatcher one(prefix);
    app::LiveWatcher two(prefix);
    const nlohmann::json status = {{"client", "Claude Desktop"}, {"changed", 5}};
    CHECK(wait_for(one, [&] {
        first.publish(p.scene(), p.revision(), status);
        two.poll();
        return one.sessions().size() == 1 && two.sessions().size() == 1;
    }));
    CHECK(first.viewers() == 2);
    // Both can watch at once, each at its own pace.
    one.watch(one.sessions()[0].id);
    two.watch(two.sessions()[0].id);
    bool got_one = false;
    bool got_two = false;
    CHECK(wait_for(one, [&] {
        first.publish(p.scene(), p.revision(), status);
        two.poll();
        got_one = got_one || one.take_scene().has_value();
        got_two = got_two || two.take_scene().has_value();
        return got_one && got_two;
    }));
}

}  // namespace

void run_phase24_tests() {
    test_live_updates_send_only_changes();
    test_live_updates_are_checked();
    test_client_labels();
    test_following_sessions();
#ifndef __EMSCRIPTEN__  // no other processes or threads to talk to
    test_watching_over_a_pipe();
    test_two_sessions();
#endif
}

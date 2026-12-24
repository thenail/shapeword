#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "client_setup.hpp"
#include "live_link.hpp"
#include "mcp_tools.hpp"
#include "pointing.hpp"
#include "render_queue.hpp"
#include "scripts.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/job.hpp"
#include "shapeword/viewer/viewer.hpp"
#include "stdio_channel.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

struct Options {
    bool mcp = false;
    bool headless = false;
    bool window = false;  // --setup --window: register the server with its own window
    bool watch = false;
    bool demo = false;
    std::string screenshot_path;
    std::string scene_path;  // a .shapeword file to open
    // Setup.
    bool setup = false;
    bool remove = false;
    bool dry_run = false;
    std::string client = "all";  // desktop, code or all
    std::string config_path;     // Claude Desktop config to change instead of the usual one
    // Scripts and docs.
    std::string script_path;
    std::string output_folder;
    bool tool_docs = false;
    bool all_tools = false;  // --mcp: list every tool in full
    // The render queue.
    bool render_worker = false;
    bool renders = false;
    std::string cancel_render;
};

void print_usage() {
    std::fprintf(stderr,
                 "Shapeword %s, a 3D modeling engine for AI assistants\n"
                 "\n"
                 "Usage:\n"
                 "  shapeword [--watch]               watch the AI build: shows the scene of a running AI session\n"
                 "  shapeword <scene.shapeword>       open the viewer with a saved scene (--demo: the demo scene)\n"
                 "  shapeword --screenshot <file.png> render the scene to a PNG and exit\n"
                 "  shapeword --mcp [--headless] [scene.shapeword]\n"
                 "                                    run as an MCP server on stdin/stdout\n"
                 "  shapeword --setup [--client desktop|code|all] [--window] [--remove] [--dry-run]\n"
                 "                                    register Shapeword with Claude Desktop and Claude Code\n"
                 "  shapeword --run <script.json> [--out <folder>]\n"
                 "                                    run a list of tool calls (see examples/)\n"
                 "  shapeword --renders               list the renders that wait until nobody uses the computer\n"
                 "  shapeword --cancel-render <n|all> take a render out of that queue\n"
                 "  shapeword --tool-docs             print the tool reference (Markdown)\n"
                 "\n"
                 "Options:\n"
                 "  --mcp        serve the Model Context Protocol over stdio; an AI client launches this\n"
                 "  --watch      show the scene of a running AI session live (the Start menu entry does this);\n"
                 "               with several sessions it follows the busy one (Tab picks one to stay on)\n"
                 "  --headless   with --mcp: no window on screen (capture_view still renders)\n"
                 "  --all-tools  with --mcp: list every tool with all its arguments (about five times the text;\n"
                 "               by default the AI asks tool_help for those it needs)\n"
                 "  --window     with --setup: register Shapeword to open its own window when the AI starts it\n"
                 "               (by default it starts without one; watch it with shapeword --watch)\n"
                 "  --demo       start with the demo scene\n"
                 "  --client     with --setup: which client to set up (default all)\n"
                 "  --config     with --setup: the Claude Desktop config file to change\n"
                 "  --remove     with --setup: take Shapeword out of the clients again\n"
                 "  --dry-run    with --setup: show what would change, change nothing\n"
                 "  --out        with --run: folder for files the script saves (default: the current folder)\n"
                 "  --version    print the version\n"
                 "  -h, --help   show this help\n",
                 app::version());
}

// One of each primitive in a row along X, built through the same commands the AI uses.
void build_demo_scene(CommandProcessor& processor) {
    const std::pair<const char*, json> steps[] = {
        {"create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 14}, {"color", "#9a9a96"}, {"roughness", 0.9},
                              {"pattern", "checker"}, {"pattern_color", "#80807c"}, {"pattern_scale", 2}}},
        // A block with a hole drilled through it, all edges rounded: kept adjustable as modifiers.
        {"create_primitive", {{"shape", "box"}, {"name", "Block"}, {"dimensions", {2, 2, 1.2}},
                              {"location", {-6, 0, 0.6}}, {"color", "#cc6f45"}, {"roughness", 0.35}}},
        {"create_primitive", {{"shape", "cylinder"}, {"name", "Drill"}, {"radius", 0.45}, {"depth", 3},
                              {"location", {-6, 0, 0.6}}, {"rotation", {90, 0, 0}}}},
        {"add_modifier", {{"name", "Block"}, {"type", "boolean"}, {"object", "Drill"}}},
        {"add_modifier", {{"name", "Block"}, {"type", "bevel"}, {"width", 0.1}, {"segments", 4}}},
        {"create_primitive", {{"shape", "uv_sphere"}, {"name", "Chrome ball"}, {"location", {-3, 0, 1}},
                              {"color", "#e6e6e6"}, {"metallic", 1}, {"roughness", 0.15}}},
        {"create_lathe", {{"name", "Vase"}, {"profile", {{0, 0}, {0.7, 0}, {0.9, 0.6}, {0.55, 1.6}, {0.45, 2.1}, {0.6, 2.4}, {0, 2.4}}},
                          {"segments", 64}, {"color", "#4482cc"}, {"roughness", 0.2}}},
        {"create_extrusion", {{"name", "Bracket"}, {"points", {{0, 0}, {2, 0}, {2, 0.4}, {0.4, 0.4}, {0.4, 1.6}, {0, 1.6}}},
                              {"height", 0.6}, {"location", {2, -0.8, 0.3}}, {"color", "#b07a45"}, {"roughness", 0.55},
                              {"pattern", "wood"}, {"pattern_color", "#6b4320"}, {"pattern_scale", 0.8}}},
        {"add_modifier", {{"name", "Bracket"}, {"type", "bevel"}, {"width", 0.06}, {"segments", 3}}},
        {"create_primitive", {{"shape", "box"}, {"name", "Step"}, {"dimensions", {0.8, 1.6, 0.25}}, {"bevel", 0.04},
                              {"location", {5.5, 0, 0.125}}, {"color", "#dbb340"}, {"metallic", 1}, {"roughness", 0.4}}},
        {"add_modifier", {{"name", "Step"}, {"type", "array"}, {"count", 4}, {"offset", {0.8, 0, 0.25}}}},
        // A smooth pebble from a box, and a copper pipe arch.
        {"create_primitive", {{"shape", "box"}, {"name", "Pebble"}, {"dimensions", {1.4, 1.1, 0.8}},
                              {"location", {-1.2, -2.4, 0.34}}, {"color", "#8f8a80"}, {"roughness", 0.7}}},
        {"add_modifier", {{"name", "Pebble"}, {"type", "subdivision"}, {"levels", 3}}},
        {"create_tube", {{"name", "Arch"}, {"points", {{1, 2.6, 0}, {1, 2.6, 1.2}, {2, 2.6, 2}, {3, 2.6, 1.2}, {3, 2.6, 0}}},
                         {"radius", 0.08}, {"color", "#c87533"}, {"metallic", 1}, {"roughness", 0.3}}},
    };
    for (const auto& [command, args] : steps) {
        const CommandResult result = processor.execute(command, args);
        if (!result.ok) {
            throw std::runtime_error(std::string("demo scene, ") + command + ": " + result.data.value("error", std::string("failed")));
        }
    }
}

std::string window_title(const CommandProcessor& processor, bool mcp) {
    const std::size_t n = processor.scene().objects().size();
    std::string title = std::string("Shapeword") + (mcp ? " (MCP)" : "");
    if (!processor.scene_file().empty()) {
        const std::u8string name = processor.scene_file().filename().u8string();
        title += " - " + std::string(name.begin(), name.end()) + (processor.unsaved_changes() ? "*" : "");
    }
    return title + " - " + std::to_string(n) + (n == 1 ? " object" : " objects");
}

// Opens the scene file given on the command line through the same command the AI uses.
void open_scene_file(CommandProcessor& processor, const std::string& path) {
    const CommandResult result = processor.execute("open_scene", {{"path", path}});
    if (!result.ok) throw std::runtime_error(result.data.value("error", std::string("could not open the scene")));
    for (const json& warning : result.data.value("warnings", json::array())) {
        std::fprintf(stderr, "shapeword: %s\n", warning.get<std::string>().c_str());
    }
}

int run_viewer_app(const Options& options) {
    CommandProcessor processor;
    if (options.scene_path.empty()) {
        build_demo_scene(processor);
    } else {
        open_scene_file(processor, options.scene_path);
    }

    if (!options.screenshot_path.empty()) {
        ViewerOptions viewer_options;
        viewer_options.visible = false;
        Viewer viewer(viewer_options);
        CaptureOptions capture;
        capture.width = 1280;
        capture.height = 720;
        capture.view = ViewPreset::Perspective;
        const std::vector<std::uint8_t> png = viewer.capture_png(processor.scene(), capture);
        std::ofstream file(options.screenshot_path, std::ios::binary);
        file.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
        if (!file) {
            throw std::runtime_error("could not write " + options.screenshot_path);
        }
        std::fprintf(stderr, "Saved %s (%zu bytes)\n", options.screenshot_path.c_str(), png.size());
        return 0;
    }

    Viewer viewer;
    std::fprintf(stderr, "%s\n", viewer.renderer_name().c_str());
    std::fprintf(stderr,
                 "Controls: left/middle drag = pan, right or Shift+drag = orbit, scroll = zoom to the cursor,\n"
                 "          F = frame scene, C = camera view, Space = play animation, Esc = quit\n");
    viewer.set_title(window_title(processor, false));
    while (!viewer.should_close()) {
        viewer.update(processor.scene(), processor.revision(), 0.5);
    }
    return 0;
}

// What the watch window shows before any session has a scene: a sign saying it is waiting, turned
// toward the viewer's starting view (from +X -Y).
Scene waiting_scene() {
    CommandProcessor processor;
    const std::pair<const char*, json> steps[] = {
        {"create_text", {{"name", "Waiting"}, {"text", "Waiting for an AI to build"}, {"size", 0.5}, {"depth", 0.06},
                         {"location", {0, 0, 0.55}}, {"rotation", {90, 0, 45}}, {"color", "#3f6fb5"}, {"roughness", 0.4}}},
        {"create_text", {{"name", "Hint"}, {"text", "Ask Claude to make something with Shapeword"}, {"size", 0.2}, {"depth", 0.03},
                         {"location", {0, 0, 0.12}}, {"rotation", {90, 0, 45}}, {"color", "#6b6b6b"}, {"roughness", 0.6}}},
        {"set_environment", {{"shadows", false}}},  // the sign's shadow would run through the hint
    };
    for (const auto& [command, args] : steps) {
        if (!processor.execute(command, args).ok) break;  // no font: an empty scene still works
    }
    return processor.scene();
}

std::string session_title(const app::LiveSession& session) {
    const json& s = session.status;
    std::string title = "Shapeword - " + s.value("client", std::string("an AI session"));
    const std::string scene = s.value("scene", std::string());
    if (!scene.empty()) title += " - " + scene + (s.value("unsaved", false) ? "*" : "");
    const std::uint64_t n = s.value("objects", std::uint64_t{0});
    title += " - " + std::to_string(n) + (n == 1 ? " object" : " objects");
    if (session.ended) title += " (session ended)";
    return title;
}

// shapeword --watch: follows the AI session whose scene changed last, or the one picked with Tab.
int run_watch_app() {
    if (!app::claim_watch_window()) {
        std::fprintf(stderr, "shapeword: a watch window is already open; brought it to the front\n");
        return 0;
    }
    ViewerOptions viewer_options;
    viewer_options.follow_changes = true;
    Viewer viewer(viewer_options);
    std::fprintf(stderr, "%s\n", viewer.renderer_name().c_str());
    std::fprintf(stderr,
                 "Watching for AI sessions. Controls: left/middle drag = pan, right or Shift+drag = orbit,\n"
                 "          scroll = zoom to the cursor, F = frame scene, C = camera view, Space = play animation,\n"
                 "          click = point at something for the AI (Shift+click: more), E = take the model apart, Tab = next session,\n"
                 "          R = hide or show the queued renders, Esc = quit\n");
    const app::RenderQueue queue(app::RenderQueue::default_folder());
    app::start_render_worker(queue);  // after a restart of the computer nobody else may do it
    std::uint64_t queue_read = 0;
    app::LiveWatcher watcher;
    const Scene waiting = waiting_scene();
    std::optional<Scene> shown;
    std::uint64_t version = 0;  // counts the scenes shown
    std::string picked;  // chosen with Tab or held; empty: follow the latest change
    bool held = false;   // picked by clicking something in it, not with Tab
    std::string title;
    while (!viewer.should_close()) {
        watcher.poll();
        if (const std::uint64_t now = app::now_ms(); now - queue_read >= 2000) {
            queue_read = now;
            std::vector<std::string> lines = queue.lines(now);
            if (!lines.empty()) lines.insert(lines.begin(), "Renders (R hides this)");
            viewer.set_note(std::move(lines));
        }
        const std::vector<app::LiveSession> sessions = watcher.sessions();
        const auto running = [&](const std::string& id) {
            return std::any_of(sessions.begin(), sessions.end(), [&](const auto& s) { return s.id == id && !s.ended; });
        };
        // While something in the scene is marked or taken apart, the user is busy with it: no other session
        // takes its place, however much it changes.
        if (viewer.engaged() && picked.empty() && running(watcher.watching())) {
            picked = watcher.watching();
            held = true;
        } else if (held && !viewer.engaged()) {
            picked.clear();
            held = false;
        }
        if (!picked.empty() && !running(picked)) {
            picked.clear();
            held = false;
        }
        if (viewer.take_switch_request()) {
            // Tab: the next running session, and after the last one back to following the latest.
            std::vector<std::string> ids;
            for (const auto& s : sessions) {
                if (!s.ended) ids.push_back(s.id);
            }
            held = false;
            const std::string& from = picked.empty() ? watcher.watching() : picked;
            const auto at = std::find(ids.begin(), ids.end(), from);
            if (ids.size() > 1) {
                picked = (at == ids.end() || at + 1 == ids.end()) ? (picked.empty() ? ids.front() : std::string()) : *(at + 1);
            }
        }
        const std::string target = picked.empty() ? app::follow_session(sessions, watcher.watching(), app::now_ms()) : picked;
        if (target != watcher.watching()) {
            watcher.watch(target);
            viewer.clear_pointed();  // those things are in the other scene
        }
        if (std::optional<Scene> scene = watcher.take_scene()) {
            shown = std::move(scene);
            ++version;
        }
        if (const auto pointed = viewer.take_pointed(); pointed && shown) watcher.point(app::pointed_json(*pointed));
        for (const std::string& warning : watcher.take_warnings()) std::fprintf(stderr, "shapeword: %s\n", warning.c_str());

        std::string next = "Shapeword - waiting for an AI session";
        for (const auto& s : sessions) {
            if (s.id == watcher.watching() && shown) next = session_title(s);
        }
        std::size_t running_count = 0;
        std::size_t picked_at = 0;
        for (const auto& s : sessions) {
            if (s.ended) continue;
            ++running_count;
            if (s.id == picked) picked_at = running_count;
        }
        if (running_count > 1) {
            const std::string n = std::to_string(running_count);
            next += picked.empty() ? " - " + n + " sessions, switching automatically (Tab: pick one)"
                                   : " - session " + std::to_string(picked_at) + " of " + n + " (Tab: next)";
        }
        if (next != title) {
            title = next;
            viewer.set_title(title);
        }
        viewer.update(shown ? *shown : waiting, version, 0.03);  // not long: new scenes come in between
    }
    return 0;
}

int run_mcp_server(const Options& options) {
    app::use_binary_stdio();
    CommandProcessor processor;

    std::unique_ptr<Viewer> viewer;
    try {
        ViewerOptions viewer_options;
        viewer_options.visible = !options.headless;
        viewer_options.title = "Shapeword (MCP)";
        viewer = std::make_unique<Viewer>(viewer_options);
        std::fprintf(stderr, "[shapeword] %s\n", viewer->renderer_name().c_str());
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[shapeword] no rendering available (%s); continuing without capture_view\n", e.what());
    }
    app::add_capture_command(processor, viewer.get());
    std::unique_ptr<app::LiveShare> live;  // viewers (shapeword --watch) can follow this session
    app::Pointing pointing;
    const auto take_pointed = [&] {
        if (live) {
            if (const auto pointed = live->take_pointed()) pointing.set(*pointed, processor.scene());
        }
        if (viewer) {
            if (const auto pointed = viewer->take_pointed()) pointing.set(*pointed, processor.scene());
        }
    };
    app::add_pointing_command(processor, pointing, take_pointed);
    const app::RenderQueue queue(app::RenderQueue::default_folder());
    app::add_queue_commands(processor, queue, [&queue] { app::start_render_worker(queue); });
    app::start_render_worker(queue);  // what was left when the computer was turned off
    if (!options.scene_path.empty()) {
        open_scene_file(processor, options.scene_path);
    } else if (options.demo) {
        build_demo_scene(processor);
    }

    mcp::Server server = app::make_mcp_server(processor, options.all_tools);
    // A cancel must be seen while a tool runs, so the thread that reads messages looks for it.
    server.set_stopping({job::begin, job::cancel});
    server.set_notify(app::write_stdout_line);
    job::set_reporter([&server](double fraction, const std::string& what) { server.progress(fraction, what); });
    app::StdinLines input([&server](const std::string& line) { server.take_cancellation(line); });

    try {
        live = std::make_unique<app::LiveShare>();
    } catch (const std::exception& e) {
        std::fprintf(stderr, "[shapeword] the scene cannot be watched live (%s)\n", e.what());
    }
    std::string folder;
    {
        std::error_code error;
        const std::u8string name = std::filesystem::current_path(error).filename().u8string();
        folder = std::string(name.begin(), name.end());
    }
    const std::uint64_t started = app::now_ms();
    std::uint64_t changed = 0;
    std::uint64_t seen_revision = processor.revision();
    std::fprintf(stderr, "[shapeword] MCP server ready on stdio\n");

    std::uint64_t titled_revision = ~std::uint64_t{0};
    bool titled_unsaved = false;
    for (;;) {
        const bool interactive = viewer && viewer->visible();
        // With a window, its update paces the loop (it sleeps when nothing changes); without one, wait for input, but not long
        // while someone watches, so their next update goes out soon after they took the last one.
        const int wait_ms = interactive ? 0 : (live && live->viewers() > 0 ? 30 : 200);
        for (const std::string& line : input.take(std::chrono::milliseconds(wait_ms))) {
            if (line.empty()) {
                continue;
            }
            if (auto reply = server.handle_message(line)) {
                app::write_stdout_line(*reply);
            }
        }
        if (live) {
            if (processor.revision() != seen_revision) {
                seen_revision = processor.revision();
                changed = app::now_ms();
            }
            std::string scene_name;
            if (!processor.scene_file().empty()) {
                const std::u8string name = processor.scene_file().filename().u8string();
                scene_name = std::string(name.begin(), name.end());
            }
            live->publish(processor.scene(), processor.revision(),
                          {{"client", app::client_label(server.client_name(), folder)},
                           {"version", app::version()},
                           {"scene", scene_name},
                           {"unsaved", processor.unsaved_changes()},
                           {"objects", processor.scene().objects().size()},
                           {"started", started},
                           {"changed", changed}});
        }
        take_pointed();  // now, while the names are those the user saw
        if (input.finished()) {
            std::fprintf(stderr, "[shapeword] client disconnected\n");
            break;
        }
        if (interactive) {
            if (processor.revision() != titled_revision || processor.unsaved_changes() != titled_unsaved) {
                titled_revision = processor.revision();
                titled_unsaved = processor.unsaved_changes();
                viewer->set_title(window_title(processor, true));
            }
            viewer->update(processor.scene(), processor.revision(), 0.015);  // not long: requests come in between
            if (viewer->should_close()) {
                std::fprintf(stderr, "[shapeword] window closed\n");
                break;
            }
        }
    }
    return 0;
}

// A hidden window for capture_view, or none where OpenGL is not available.
std::unique_ptr<Viewer> hidden_viewer() {
    try {
        ViewerOptions viewer_options;
        viewer_options.visible = false;
        return std::make_unique<Viewer>(viewer_options);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "shapeword: no rendering available (%s); capture_view will fail\n", e.what());
        return nullptr;
    }
}

int run_script_file(const Options& options) {
    const json script = app::read_script(options.script_path);
    CommandProcessor processor;
    const std::filesystem::path folder = options.output_folder.empty() ? std::filesystem::current_path()
                                                                       : std::filesystem::path(options.output_folder);
    std::filesystem::create_directories(folder);
    processor.set_export_directory(std::filesystem::absolute(folder));
    std::unique_ptr<Viewer> viewer = hidden_viewer();
    app::add_capture_command(processor, viewer.get());
    if (script.is_object() && script.contains("description") && script["description"].is_string()) {
        std::printf("%s\n", script["description"].get<std::string>().c_str());
    }
    const int failed = app::run_script(processor, script, stdout);
    if (failed != 0) {
        std::fprintf(stderr, "shapeword: the script stopped at step %d\n", failed);
        return 1;
    }
    std::printf("done: %zu steps\n", script["steps"].size());
    return 0;
}

int print_tool_docs() {
    app::use_binary_stdio();  // the same file on every system: \n line ends
    CommandProcessor processor;
    app::add_capture_command(processor, nullptr);
    const app::Pointing pointing;
    app::add_pointing_command(processor, pointing, {});
    const app::RenderQueue queue(app::RenderQueue::default_folder());
    app::add_queue_commands(processor, queue, {});
    std::fputs(app::tool_reference(app::tool_definitions(processor, true), app::version()).c_str(), stdout);
    return 0;
}

int list_renders() {
    app::use_binary_stdio();  // names are UTF-8
    const app::RenderQueue queue(app::RenderQueue::default_folder());
    int shown = 0;
    for (const app::QueuedRender& r : queue.list()) {
        std::string line = std::to_string(r.id) + "  " + r.status() + "  " + r.title();
        if (!r.finished()) line += r.status() == "waiting" ? ", " + r.waits_for(app::now_ms()) : ", " + std::to_string(static_cast<int>(100.0 * r.state.value("progress", 0.0))) + "%";
        if (r.state.contains("error")) line += ": " + r.state.value("error", std::string());
        if (r.status() == "done") line += "  " + r.job.value("folder", std::string());
        if (r.state.contains("note")) line += "  (" + r.state.value("note", std::string()) + ")";
        std::printf("%s\n", line.c_str());
        ++shown;
    }
    if (shown == 0) std::printf("No renders are queued.\n");
    return 0;
}

int cancel_renders(const std::string& which) {
    const app::RenderQueue queue(app::RenderQueue::default_folder());
    int cancelled = 0;
    for (const app::QueuedRender& r : queue.list()) {
        if ((which == "all" || which == std::to_string(r.id)) && queue.cancel(r.id)) ++cancelled;
    }
    if (cancelled == 0) {
        std::fprintf(stderr, "shapeword: %s\n", which == "all" ? "no render waits" : ("no render " + which + " waits (see shapeword --renders)").c_str());
        return which == "all" ? 0 : 1;
    }
    std::printf("cancelled %d %s\n", cancelled, cancelled == 1 ? "render" : "renders");
    return 0;
}

bool claude_on_path() {
#ifdef _WIN32
    return std::system("where claude >nul 2>nul") == 0;
#else
    return std::system("command -v claude >/dev/null 2>&1") == 0;
#endif
}

int run_setup(const Options& options) {
    if (options.client != "all" && options.client != "desktop" && options.client != "code") {
        throw std::runtime_error("--client must be desktop, code or all");
    }
    app::ServerEntry entry;
    entry.command = app::executable_path();
    // Without a window by default: the user watches through shapeword --watch when they want to.
    if (!options.window) entry.args.push_back("--headless");
    int status = 0;

    if (options.client != "code") {
        const std::filesystem::path config = options.config_path.empty() ? app::default_desktop_config()
                                                                          : std::filesystem::path(options.config_path);
        if (config.empty()) throw std::runtime_error("could not find where Claude Desktop keeps its settings; pass --config");
        const app::SetupReport report = app::setup_desktop(config, entry, options.remove, options.dry_run);
        const std::string where = app::path_text(report.config);
        if (options.dry_run) {
            std::printf("Claude Desktop (%s), %s:\n%s", where.c_str(), report.changed ? "would become" : "no change needed", report.text.c_str());
        } else if (!report.changed) {
            std::printf("Claude Desktop: already %s (%s)\n", options.remove ? "without Shapeword" : "set up", where.c_str());
        } else {
            std::printf("Claude Desktop: %s %s\n", options.remove ? "removed Shapeword from" : "added Shapeword to", where.c_str());
            if (!report.backup.empty()) std::printf("  the previous settings are in %s\n", app::path_text(report.backup).c_str());
            std::printf("  restart Claude Desktop (quit it from the tray icon) to %s\n", options.remove ? "finish" : "use it");
        }
    }

    if (options.client != "desktop") {
        const std::string add = app::command_line(app::claude_code_command(entry, options.remove));
        if (options.dry_run) {
            std::printf("Claude Code: would run  %s\n", add.c_str());
        } else if (!claude_on_path()) {
            std::printf("Claude Code: 'claude' was not found; once it is installed, run\n  %s\n", add.c_str());
        } else {
#ifdef _WIN32
            const char* quiet = " >nul 2>nul";
#else
            const char* quiet = " >/dev/null 2>&1";
#endif
            if (!options.remove) {
                // Replace an earlier registration (it may point at an older copy).
                (void)std::system((app::command_line(app::claude_code_command(entry, true)) + quiet).c_str());
            }
            // cmd.exe drops the outer quotes of a line that starts with one.
#ifdef _WIN32
            const std::string line = "\"" + add + "\"";
#else
            const std::string line = add;
#endif
            if (std::system(line.c_str()) == 0) {
                std::printf("Claude Code: %s (all projects)\n", options.remove ? "removed Shapeword" : "added Shapeword");
            } else {
                std::printf("Claude Code: this did not work:\n  %s\n", add.c_str());
                status = 1;
            }
        }
    }
    return status;
}

}  // namespace

int main(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--mcp") {
            options.mcp = true;
        } else if (arg == "--headless") {
            options.headless = true;
        } else if (arg == "--window") {
            options.window = true;
        } else if (arg == "--watch") {
            options.watch = true;
        } else if (arg == "--demo") {
            options.demo = true;
        } else if (arg == "--screenshot" && i + 1 < argc) {
            options.screenshot_path = argv[++i];
        } else if (arg == "--setup") {
            options.setup = true;
        } else if (arg == "--remove") {
            options.remove = true;
        } else if (arg == "--dry-run") {
            options.dry_run = true;
        } else if (arg == "--client" && i + 1 < argc) {
            options.client = argv[++i];
        } else if (arg == "--config" && i + 1 < argc) {
            options.config_path = argv[++i];
        } else if (arg == "--run" && i + 1 < argc) {
            options.script_path = argv[++i];
        } else if (arg == "--out" && i + 1 < argc) {
            options.output_folder = argv[++i];
        } else if (arg == "--all-tools") {
            options.all_tools = true;
        } else if (arg == "--render-queue") {
            options.render_worker = true;  // start_render_worker() starts it so
        } else if (arg == "--renders") {
            options.renders = true;
        } else if (arg == "--cancel-render" && i + 1 < argc) {
            options.cancel_render = argv[++i];
        } else if (arg == "--tool-docs") {
            options.tool_docs = true;
        } else if (arg == "--version") {
            std::printf("shapeword %s\n", app::version());
            return 0;
        } else if (!arg.empty() && arg[0] != '-' && options.scene_path.empty()) {
            options.scene_path = arg;
        } else if (arg == "-h" || arg == "--help") {
            print_usage();
            return 0;
        } else {
            std::fprintf(stderr, "shapeword: unknown argument '%s'\n\n", arg.c_str());
            print_usage();
            return 2;
        }
    }

    try {
        if (options.setup) return run_setup(options);
        if (options.tool_docs) return print_tool_docs();
        if (options.render_worker) return app::run_render_worker();
        if (options.renders) return list_renders();
        if (!options.cancel_render.empty()) return cancel_renders(options.cancel_render);
        if (!options.script_path.empty()) return run_script_file(options);
        if (options.mcp) return run_mcp_server(options);
        // Plain "shapeword" (and the Start menu entry) watches; a scene file, --demo or --screenshot opens a viewer.
        if (options.watch || (options.scene_path.empty() && !options.demo && options.screenshot_path.empty())) {
            return run_watch_app();
        }
        return run_viewer_app(options);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "shapeword: %s\n", e.what());
        return 1;
    }
}

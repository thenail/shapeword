#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "client_setup.hpp"
#include "mcp_tools.hpp"
#include "scripts.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/viewer/viewer.hpp"
#include "stdio_channel.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

struct Options {
    bool mcp = false;
    bool headless = false;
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
};

void print_usage() {
    std::fprintf(stderr,
                 "Shapeword %s, a 3D modeling engine for AI assistants\n"
                 "\n"
                 "Usage:\n"
                 "  shapeword [scene.shapeword]       open the viewer with a saved scene, or a demo scene\n"
                 "  shapeword --screenshot <file.png> render the scene to a PNG and exit\n"
                 "  shapeword --mcp [--headless] [scene.shapeword]\n"
                 "                                    run as an MCP server on stdin/stdout\n"
                 "  shapeword --setup [--client desktop|code|all] [--headless] [--remove] [--dry-run]\n"
                 "                                    register Shapeword with Claude Desktop and Claude Code\n"
                 "  shapeword --run <script.json> [--out <folder>]\n"
                 "                                    run a list of tool calls (see examples/)\n"
                 "  shapeword --tool-docs             print the tool reference (Markdown)\n"
                 "\n"
                 "Options:\n"
                 "  --mcp        serve the Model Context Protocol over stdio; an AI client launches this\n"
                 "  --headless   with --mcp: no window on screen (capture_view still renders);\n"
                 "               with --setup: register Shapeword to start without a window\n"
                 "  --demo       with --mcp: start with the demo scene instead of an empty one\n"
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
                 "Controls: left/middle drag = orbit, right or Shift+drag = pan, scroll = zoom,\n"
                 "          F = frame scene, C = camera view, Space = play animation, Esc = quit\n");
    viewer.set_title(window_title(processor, false));
    while (!viewer.should_close()) {
        viewer.update(processor.scene());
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
    if (!options.scene_path.empty()) {
        open_scene_file(processor, options.scene_path);
    } else if (options.demo) {
        build_demo_scene(processor);
    }

    mcp::Server server = app::make_mcp_server(processor);
    app::StdinLines input;
    std::fprintf(stderr, "[shapeword] MCP server ready on stdio\n");

    std::uint64_t titled_revision = ~std::uint64_t{0};
    bool titled_unsaved = false;
    for (;;) {
        const bool interactive = viewer && viewer->visible();
        // With a window, drawing paces the loop (vsync); without one, wait for input.
        for (const std::string& line : input.take(std::chrono::milliseconds(interactive ? 0 : 200))) {
            if (line.empty()) {
                continue;
            }
            if (auto reply = server.handle_message(line)) {
                app::write_stdout_line(*reply);
            }
        }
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
            viewer->update(processor.scene());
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
    std::fputs(app::tool_reference(app::tool_definitions(processor), app::version()).c_str(), stdout);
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
    if (options.headless) entry.args.push_back("--headless");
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
        if (!options.script_path.empty()) return run_script_file(options);
        return options.mcp ? run_mcp_server(options) : run_viewer_app(options);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "shapeword: %s\n", e.what());
        return 1;
    }
}

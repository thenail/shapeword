#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword {

struct ImageResult {
    std::string mime_type;  // e.g. "image/png"
    std::vector<std::uint8_t> bytes;
};

struct CommandResult {
    bool ok = true;
    nlohmann::json data;  // on success the result, on failure {"error": message}
    std::vector<ImageResult> images;
    bool unchanged = false;  // the scene is to stay as it was: nothing to undo (a dry run)

    static CommandResult success(nlohmann::json data);
    static CommandResult failure(const std::string& message);
};

struct CommandSpec {
    std::string name;
    std::string description;      // shown to the AI: say what it does and when to use it
    nlohmann::json input_schema;  // JSON Schema for the arguments object
    // Arguments accepted but not listed in input_schema, so the AI does not read them on every turn:
    // fields documented once elsewhere (the create tools take set_material's fields this way) and
    // older spellings that scripts still use. Property name -> schema, as in input_schema.
    nlohmann::json quiet_properties = nlohmann::json::object();
    bool read_only = false;       // never changes the scene
    bool destructive = false;     // removes things (still undoable)
    bool undoable = true;         // false for commands that manage history themselves
    bool makes_object = false;    // makes the object named in its result: its arguments are kept as the recipe
    bool replaces_scene = false;  // opens another scene: nothing in it follows from what was there before
    bool solves = false;          // has solved the relations itself
    bool composite = false;       // runs other commands, which count the revision themselves
    // Throwing std::exception (for example std::invalid_argument) counts as a failure.
    std::function<CommandResult(Scene& scene, const nlohmann::json& args)> run;
};

// What a tool is for: its description's first sentence, or as much of a long one as makes sense by itself.
std::string first_sentence(const std::string& text);

// The tools a scene is built with, listed whole; the others say what they are for and leave the rest to tool_help.
bool listed_whole(const std::string& name);

// Runs named commands against one scene, with argument checking and undo/redo.
// A command that changes the scene either succeeds completely or leaves it untouched.
class CommandProcessor {
public:
    CommandProcessor();  // registers the built-in scene commands
    CommandProcessor(const CommandProcessor&) = delete;
    CommandProcessor& operator=(const CommandProcessor&) = delete;

    // Registers another command. Throws std::invalid_argument if the name is taken.
    void add(CommandSpec spec);

    const std::vector<CommandSpec>& commands() const { return commands_; }
    const CommandSpec* find(std::string_view name) const;

    // Unknown names and invalid arguments are reported as failures, never thrown.
    CommandResult execute(std::string_view name, const nlohmann::json& args = nlohmann::json::object());

    Scene& scene() { return scene_; }
    const Scene& scene() const { return scene_; }

    std::size_t undo_depth() const { return undo_.size(); }
    std::size_t redo_depth() const { return redo_.size(); }
    // Increases every time the scene changes.
    std::uint64_t revision() const { return revision_; }

    // Relative export paths (export_gltf) are resolved against this directory. Default: the
    // current directory when the processor was created.
    void set_export_directory(std::filesystem::path directory) { export_directory_ = std::move(directory); }
    const std::filesystem::path& export_directory() const { return export_directory_; }

    // The scene file last saved or opened (empty if none), and whether the scene changed since.
    const std::filesystem::path& scene_file() const { return scene_file_; }
    bool unsaved_changes() const { return revision_ != saved_revision_; }
    // Called by save and open commands: records `file` as the scene's file once the command succeeds.
    void mark_saved(std::filesystem::path file) {
        pending_file_ = std::move(file);
        pending_saved_ = true;
    }

    // How render_image works. Check: it looks at its arguments and says what it would write, as
    // {camera, width, height, samples, frames, folder, files, overwrite}, without rendering. Unattended: nobody
    // waits for the picture. Both allow a picture kMaxUnattendedSeconds instead of kMaxRenderSeconds.
    enum class Rendering { Attended, Check, Unattended };
    static constexpr double kMaxRenderSeconds = 600.0;
    static constexpr double kMaxUnattendedSeconds = 36000.0;
    void set_rendering(Rendering rendering) { rendering_ = rendering; }
    Rendering rendering() const { return rendering_; }

    // The critical second look (render_image with purpose final) is given once per scene. One that was opened
    // counts as looked at, and it is due again once most of what was there then is gone.
    bool second_look_due() const;
    void note_second_look();  // the scene check's problems are then all told again
    // After a look the next final picture comes with the list of what was corrected.
    bool corrections_due() const { return corrections_due_; }
    void set_corrections_due(bool due) { corrections_due_ = due; }

    static constexpr std::size_t kMaxUndo = 200;
    static constexpr std::size_t kMaxSteps = 500;  // of one run_tools call

private:
    CommandResult execute_whole(std::string_view name, const nlohmann::json& args);
    // apply_scene: a description that was not applied is kept, so that a correction is all that must be sent.
    CommandResult execute_document(const nlohmann::json& args);
    // Keeps it under `number`, or a new one for 0, and says so in the result.
    void keep_document(std::uint64_t number, nlohmann::json document, CommandResult& result);
    void add_modifier_warnings(CommandResult& result) const;
    // What the scene check finds: each problem in full the first time, afterwards only how many are still there.
    void add_scene_warnings(CommandResult& result);
    // run_tools: runs a list of commands in order as one undo step, stopping at the first failure.
    CommandResult run_steps(const nlohmann::json& steps);
    // Notes at which revision each object last changed, given the scene as it was.
    void stamp_changes(const Scene& before);
    // What a change made from `before` touches that has itself changed since revision `known`; "" for nothing.
    std::string conflict_since(std::uint64_t known, const Scene& before, const nlohmann::json& result) const;
    CommandResult step_history(std::vector<Scene>& from, std::vector<Scene>& to, int steps, const char* verb);

    Scene scene_;
    std::vector<CommandSpec> commands_;
    std::vector<Scene> undo_;
    std::vector<Scene> redo_;
    std::uint64_t revision_ = 0;
    std::unordered_map<ObjectId, std::uint64_t> changed_at_;  // objects by the revision they last changed at
    std::uint64_t environment_changed_at_ = 0;
    std::set<std::string> told_;  // the scene check's problems already told of, by kind and objects
    std::vector<ObjectId> looked_at_;  // what was in the scene at its second look
    bool corrections_due_ = false;
    std::map<std::uint64_t, nlohmann::json> kept_documents_;  // apply_scene's arguments that were not applied, by number
    std::uint64_t last_kept_ = 0;
    std::filesystem::path export_directory_;
    Rendering rendering_ = Rendering::Attended;
    std::filesystem::path scene_file_;
    std::uint64_t saved_revision_ = 0;
    std::filesystem::path pending_file_;
    bool pending_saved_ = false;
};

}  // namespace shapeword

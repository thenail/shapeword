#pragma once

// Renders that wait until nobody uses the computer. Each is a folder on disk with a copy of the scene, so
// the scene can go on changing, the AI app can close and the computer can restart; a process of its own
// (shapeword --render-queue) works them off one by one, at the lowest priority, and pauses when somebody is back.
//
//   <queue>/7/job.json        what to render, when and where to; written once, last
//   <queue>/7/scene.shapeword
//   <queue>/7/state.json      how far it is; only the worker writes it
//   <queue>/7/cancel          somebody asked to stop it
//   <queue>/7/out/            its pictures, moved to where they belong when all are there
//   <queue>/7/preview.png     the picture, or the sheet of frames, small

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"

namespace shapeword::app {

struct Surroundings {
    std::optional<double> unused_seconds;  // since the last touch; nothing: cannot be told
    bool battery = false;
    std::uint64_t now_ms = 0;  // since 1970
};
// As they are now.
Surroundings look_around();

struct QueuedRender {
    int id = 0;
    std::filesystem::path folder;
    nlohmann::json job;    // {name, render, idle_minutes (0: at once), after_ms, frames, width, height, folder, files, overwrite, queued_ms}
    nlohmann::json state;  // {status, progress, reason, error, ...}; empty before the worker has seen it
    bool cancel_asked = false;

    std::string status() const;  // waiting, rendering, paused, done, failed or cancelled
    bool finished() const;
    std::string title() const;   // "Street, 3840 x 2160" or "Race, 240 frames"
    // What still keeps it from being rendered, for people; empty for nothing.
    std::string blocked_by(const Surroundings& now) const;
    // The same before looking: what it waits for.
    std::string waits_for(std::uint64_t now_ms) const;
};

class RenderQueue {
public:
    // The user's own: $SHAPEWORD_QUEUE, or a folder in the system's place for programs' data.
    static std::filesystem::path default_folder();

    explicit RenderQueue(std::filesystem::path folder);

    const std::filesystem::path& folder() const { return folder_; }

    // Returns its number. Throws std::runtime_error when it cannot be written.
    int add(nlohmann::json job, const std::vector<std::uint8_t>& scene) const;
    // In the order they were queued. What is not well formed is left out.
    std::vector<QueuedRender> list() const;
    std::optional<QueuedRender> find(int id) const;
    bool waiting() const;  // whether any is not finished
    // Asks the worker to drop it; one that is not being rendered is dropped at once. False if it is finished or not there.
    bool cancel(int id) const;

    void set_state(const QueuedRender& render, const nlohmann::json& state) const;
    // Forgets all but the newest finished ones, and the scenes of all finished ones.
    void tidy() const;

    // One worker at a time. Held until the returned lock is gone; nothing when another has it.
    struct Lock;
    std::shared_ptr<Lock> lock() const;
    bool worker_running() const;

    // For the AI: {renders: [...], worker_running}.
    nlohmann::json describe(std::uint64_t now_ms) const;
    // For the window: a line for each that is not finished, and those finished in the last 12 hours. Empty for none.
    std::vector<std::string> lines(std::uint64_t now_ms, std::size_t most = 8) const;

private:
    std::filesystem::path folder_;
};

struct WorkerOptions {
    std::function<Surroundings()> look = look_around;
    std::function<void(bool)> keep_awake;  // on while it renders; called on one thread
    std::function<bool()> stop;            // for tests: leave when true
    std::chrono::milliseconds look_every{1000};   // while it renders
    std::chrono::milliseconds rest{5000};         // while everything waits
};

// Works the queue off and returns when nothing is left. The caller holds the lock.
void work_off(const RenderQueue& queue, const WorkerOptions& options);

// shapeword --render-queue: the worker's process.
int run_render_worker();
// Starts that process if something waits and none runs.
void start_render_worker(const RenderQueue& queue);

// Registers queue_render and render_queue. `start` is called when there is something to do.
void add_queue_commands(CommandProcessor& processor, const RenderQueue& queue, std::function<void()> start,
                        std::function<Surroundings()> look = look_around);

}  // namespace shapeword::app

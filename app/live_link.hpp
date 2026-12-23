#pragma once

// Watching an AI session live: the MCP server shares its scene over a local pipe, and the viewer
// (shapeword --watch, the Start menu entry) shows it as it changes. Only the user who started the
// server can connect, and every update is checked like a scene file.

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/core/scene.hpp"

namespace shapeword::app {

inline constexpr std::uint32_t kLiveProtocol = 1;
inline constexpr const char* kLivePipePrefix = "shapeword-live-";

// Milliseconds since 1970, for "changed" times.
std::uint64_t now_ms();

// "Claude Desktop" or "Claude Code (project)" from the MCP client's name and the server's folder.
std::string client_label(const std::string& client_name, const std::string& folder);

// One watch window per user is enough. Returns true for the first; a later one brings the first
// window to the front and gets false.
bool claim_watch_window();

// The MCP server side. Viewers connect at any time; each watching viewer gets the scene as shown,
// then only what changed, one update at a time as fast as it takes them.
class LiveShare {
public:
    // Opens the pipe `prefix` + process id. Throws std::runtime_error when that is not possible.
    explicit LiveShare(const std::string& prefix = kLivePipePrefix);
    ~LiveShare();
    LiveShare(const LiveShare&) = delete;
    LiveShare& operator=(const LiveShare&) = delete;

    // Call on the thread that owns the scene, after commands ran. `status` describes the session
    // ({client, scene, objects, changed, ...}); it goes to every viewer when it changes. Watching
    // viewers that took their previous update get the scene when `revision` moved on.
    void publish(const Scene& scene, std::uint64_t revision, const nlohmann::json& status);

    // What a viewer's user pointed at (JSON, see pointing.hpp), once each time it changes. Not checked yet.
    std::optional<nlohmann::json> take_pointed();

    std::size_t viewers() const;
    const std::string& pipe_name() const;

    struct State;

private:
    std::shared_ptr<State> state_;
};

struct LiveSession {
    std::string id;       // the pipe's name
    nlohmann::json status = nlohmann::json::object();
    bool ended = false;   // the AI client stopped the server
    std::uint64_t changed() const;  // when its scene last changed (ms since 1970); 0 before any change
};

// The session the watch window follows when the user has not picked one with Tab. It stays on
// `current` while that one keeps changing (changed within `settle_ms`), so two busy sessions do not
// make it flip back and forth; otherwise it moves to the running session that changed last. With no
// changes anywhere it keeps `current` (which may have ended: its last scene stays on screen).
std::string follow_session(const std::vector<LiveSession>& sessions, const std::string& current, std::uint64_t now,
                           std::uint64_t settle_ms = 10'000);

// The viewer side: finds sessions, follows one and receives its scene.
class LiveWatcher {
public:
    explicit LiveWatcher(const std::string& prefix = kLivePipePrefix);
    ~LiveWatcher();
    LiveWatcher(const LiveWatcher&) = delete;
    LiveWatcher& operator=(const LiveWatcher&) = delete;

    // Connects to sessions that started since the last look (looks at most once a second).
    void poll();
    // Every session seen, the ones still running first in the order they started.
    std::vector<LiveSession> sessions() const;
    // Follows this session ("" for none); the scene comes with take_scene.
    void watch(const std::string& id);
    const std::string& watching() const;
    // Tells the followed session what the user points at.
    void point(const nlohmann::json& pointed);
    // The newest scene of the followed session, once per update.
    std::optional<Scene> take_scene();
    // Problems with sessions (e.g. an update that did not check out), once each.
    std::vector<std::string> take_warnings();

    struct State;

private:
    std::shared_ptr<State> state_;
    std::string prefix_;
    std::string watching_;
};

}  // namespace shapeword::app

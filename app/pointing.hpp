#pragma once

// What the user clicked in the window, for the AI to look up: "make this taller", "put a lamp here".
// Clicking changes nothing in the scene; only the AI's commands do.

#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include <nlohmann/json.hpp>

#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/pointing.hpp"

namespace shapeword::app {

// For the way from the watch window to the session.
nlohmann::json pointed_json(const std::vector<PointedAt>& pointed);

// What is pointed at in one session, kept by object, so it stays right when things move or are renamed.
class Pointing {
public:
    void set(const std::vector<PointedAt>& pointed, const Scene& scene);
    // From the watch window: untrusted. What is not well formed or not in the scene is left out.
    void set(const nlohmann::json& pointed, const Scene& scene);
    // As the tool returns it: names and places as they are now.
    nlohmann::json describe(const Scene& scene) const;

private:
    struct Place {
        ObjectId object = 0;
        glm::vec3 local{0.0f};
        glm::vec3 local_normal{0.0f, 0.0f, 1.0f};
        glm::vec3 eye{0.0f};
        bool gone = false;  // named an object the scene did not have
    };
    std::vector<Place> places_;
    std::uint64_t at_ms_ = 0;
};

// Registers get_pointed. `refresh` is called first, to take what has come in since.
void add_pointing_command(CommandProcessor& processor, const Pointing& pointing, std::function<void()> refresh);

}  // namespace shapeword::app

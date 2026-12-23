#include "pointing.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/mat4x4.hpp>
#include <glm/matrix.hpp>

#include "live_link.hpp"
#include "shapeword/core/animation.hpp"

namespace shapeword::app {
namespace {

using nlohmann::json;

json vec(const glm::vec3& v) {
    const auto round = [](float x) { return std::round(static_cast<double>(x) * 1000.0) / 1000.0 + 0.0; };
    return json::array({round(v.x), round(v.y), round(v.z)});
}

json exact(const glm::vec3& v) { return json::array({v.x, v.y, v.z}); }

std::optional<glm::vec3> read_vec(const json& from, const char* key) {
    const auto it = from.find(key);
    if (it == from.end() || !it->is_array() || it->size() != 3) return std::nullopt;
    glm::vec3 out(0.0f);
    for (int i = 0; i < 3; ++i) {
        const json& n = (*it)[static_cast<std::size_t>(i)];
        if (!n.is_number()) return std::nullopt;
        out[i] = n.get<float>();
        if (!std::isfinite(out[i]) || std::abs(out[i]) > 1e9f) return std::nullopt;
    }
    return out;
}

const char* side(const glm::vec3& n) {
    if (n.z > 0.7f) return "top";
    if (n.z < -0.7f) return "underside";
    if (std::abs(n.x) > std::abs(n.y)) return n.x > 0.0f ? "right (+X)" : "left (-X)";
    return n.y > 0.0f ? "back (+Y)" : "front (-Y)";
}

}  // namespace

json pointed_json(const std::vector<PointedAt>& pointed) {
    json out = json::array();
    for (const PointedAt& p : pointed) {
        out.push_back({{"name", p.name}, {"local", exact(p.local)}, {"normal", exact(p.normal)}, {"eye", exact(p.eye)}});
    }
    return out;
}

void Pointing::set(const std::vector<PointedAt>& pointed, const Scene& scene) { set(pointed_json(pointed), scene); }

void Pointing::set(const json& pointed, const Scene& scene) {
    places_.clear();
    at_ms_ = now_ms();
    if (!pointed.is_array()) return;
    const Scene now = posed(scene, scene.time());
    for (const json& p : pointed) {
        if (places_.size() >= kMaxPointed) break;
        if (!p.is_object() || !p.contains("name") || !p["name"].is_string()) continue;
        const auto local = read_vec(p, "local"), normal = read_vec(p, "normal"), eye = read_vec(p, "eye");
        if (!local || !normal || !eye || !(glm::length(*normal) > 1e-6f)) continue;
        Place place;
        place.local = *local;
        place.local_normal = glm::normalize(*normal);
        place.eye = *eye;
        if (const std::string name = p["name"].get<std::string>(); !name.empty()) {
            const Object* o = now.find_by_name(name);
            place.gone = o == nullptr;
            if (o != nullptr) {
                place.object = o->id;
                // Normals go to the object's own space with the transpose of its matrix.
                const glm::vec3 own = glm::transpose(glm::mat3(now.world_matrix(*o))) * place.local_normal;
                if (glm::length(own) > 1e-12f) place.local_normal = glm::normalize(own);
            }
        }
        places_.push_back(place);
    }
}

json Pointing::describe(const Scene& scene) const {
    const Scene now = posed(scene, scene.time());
    json list = json::array();
    for (const Place& p : places_) {
        const Object* o = p.object != 0 ? now.find(p.object) : nullptr;
        if (p.gone || (p.object != 0 && o == nullptr)) {
            list.push_back({{"on", nullptr}, {"note", "the object pointed at is no longer in the scene"}});
            continue;
        }
        glm::vec3 point = p.local, normal = p.local_normal;
        json entry = {{"on", o != nullptr ? o->name : "ground"}};
        if (o != nullptr) {
            const glm::mat4 world = now.world_matrix(*o);
            point = glm::vec3(world * glm::vec4(p.local, 1.0f));
            if (std::abs(glm::determinant(glm::mat3(world))) > 1e-18f) {
                normal = glm::normalize(glm::transpose(glm::inverse(glm::mat3(world))) * p.local_normal);
            }
            entry["side"] = side(normal);
            json parents = json::array();
            for (const Object* up = o->parent != 0 ? now.find(o->parent) : nullptr; up != nullptr && parents.size() < 16;
                 up = up->parent != 0 ? now.find(up->parent) : nullptr) {
                parents.push_back(up->name);
            }
            if (!parents.empty()) entry["part_of"] = parents;  // the nearest first
        }
        entry["point"] = vec(point);
        entry["normal"] = vec(normal);
        entry["seen_from"] = vec(p.eye);
        list.push_back(std::move(entry));
    }
    json out = {{"pointed", list}};
    if (list.empty()) {
        out["note"] = "The user points at nothing. They can click something in the Shapeword window (the Start menu entry, or shapeword --watch), and Shift+click for more.";
    } else {
        out["seconds_ago"] = (now_ms() - std::min(at_ms_, now_ms())) / 1000;
    }
    return out;
}

void add_pointing_command(CommandProcessor& processor, const Pointing& pointing, std::function<void()> refresh) {
    CommandSpec c;
    c.name = "get_pointed";
    c.description =
        "What the user points at: what they clicked in the Shapeword window, for words such as \"this\", \"that one\" or \"here\". "
        "Gives each object's name with what it is part of, the point clicked in world coordinates, which side it is on and the "
        "surface's direction there, the first clicked first; a click beside every object is a point on the ground. The points "
        "follow the objects when these move. Use the name for \"make this taller\" and the point for \"put a lamp here\". "
        "What is pointed at stays until the user clicks something else, so look at seconds_ago when it may be old.";
    c.input_schema = {{"type", "object"}, {"properties", json::object()}, {"additionalProperties", false}};
    c.read_only = true;
    c.run = [&pointing, refresh = std::move(refresh)](Scene& scene, const json&) {
        if (refresh) refresh();
        return CommandResult::success(pointing.describe(scene));
    };
    processor.add(std::move(c));
}

}  // namespace shapeword::app

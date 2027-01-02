#include "second_look.hpp"

#include "room.hpp"
#include "room_light.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <glm/geometric.hpp>
#include <glm/trigonometric.hpp>

#include "shapeword/core/exposure.hpp"
#include "shapeword/io/png.hpp"
#include "shapeword/ops/camera_sight.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

using nlohmann::json;

constexpr int kLongSide = 900;  // pixels: enough to see what is crude, and quick to render
constexpr int kSamples = 32;
constexpr double kSeconds = 25.0;
constexpr std::size_t kNamed = 30;  // things listed as in the picture
constexpr std::size_t kListed = 8;  // of each fault

std::string percent(float share) {
    return std::to_string(std::lround(100.0f * share)) + "%";
}

// "'A', 'B' and 3 more"
std::string joined(const std::vector<std::string>& items, std::size_t most) {
    std::string text;
    for (std::size_t i = 0; i < items.size() && i < most; ++i) text += (i == 0 ? "" : ", ") + items[i];
    if (items.size() > most) text += " and " + std::to_string(items.size() - most) + " more";
    return text;
}

// Names that differ only in the number at their end ("Book 4", "Book 5", "Chair.001") as one: "Book x12".
std::vector<std::string> counted(const std::vector<std::string>& names) {
    std::vector<std::pair<std::string, std::vector<std::string>>> groups;
    for (const std::string& name : names) {
        std::string stem = name;
        while (!stem.empty() && (std::isdigit(static_cast<unsigned char>(stem.back())) || stem.back() == '.' || stem.back() == ' ')) stem.pop_back();
        if (stem.empty()) stem = name;
        const auto known = std::find_if(groups.begin(), groups.end(), [&](const auto& g) { return g.first == stem; });
        if (known != groups.end()) known->second.push_back(name);
        else groups.push_back({stem, {name}});
    }
    std::vector<std::string> result;
    for (const auto& [stem, members] : groups) result.push_back(members.size() == 1 ? members.front() : stem + " x" + std::to_string(members.size()));
    return result;
}

std::string place(const ops::PictureBox& box) {
    const float x = 0.5f * (box.left + box.right), y = 0.5f * (box.top + box.bottom);
    const std::string down = y < 0.36f ? "top" : y > 0.64f ? "bottom" : "";
    const std::string across = x < 0.36f ? "left" : x > 0.64f ? "right" : "";
    if (down.empty() && across.empty()) return "in the middle";
    return "at the " + down + (down.empty() || across.empty() ? "" : " ") + across;
}

// The group a scattered copy belongs to: a thousand blades are one thing to talk about.
const Object* scattered_in(const Scene& scene, const Object& o) {
    const Object* up = o.scattered_from != 0 && o.parent != 0 ? scene.find(o.parent) : nullptr;
    return up != nullptr && up->scatter ? up : nullptr;
}

// Floors, walls, rugs and curtains: much thinner than they are wide.
bool flat(const glm::vec3& size) {
    return std::min({size.x, size.y, size.z}) < 0.08f * std::max({size.x, size.y, size.z});
}

// What a thing that is nothing but one ready-made round or blocky shape is; "" for anything else.
std::string plain_shape(const Scene& scene, const Object& o) {
    if (!o.recipe_holds() || o.recipe->tool != "create_primitive" || !o.recipe->edits.empty() || !o.modifiers.empty() || o.shapes || o.material.emits()) return "";
    if (std::any_of(scene.objects().begin(), scene.objects().end(), [&](const Object& c) { return c.parent == o.id && c.visible && c.mesh; })) return "";
    if (o.material.image || o.material.graph) return "";
    if (o.kind == "uv_sphere") return "a ball";
    if (o.kind == "cylinder" || o.kind == "cone" || o.kind == "torus") return "a " + o.kind;
    if ((o.kind == "cube" || o.kind == "box") && !flat(scene.world_bounds(o).size())) return "a block";
    return "";
}

}  // namespace

std::optional<std::string> cut_subject(const Scene& scene, const Object& camera, float aspect) {
    const ops::CameraSight sight = ops::camera_sight(scene, camera, aspect);
    for (const ops::SeenThing& seen : sight.seen) {  // largest first
        const Object& o = *scene.find(seen.object);
        if (o.kind == "backdrop" || scattered_in(scene, o) != nullptr) continue;
        Bounds bounds;
        for (const ObjectId part : ops::with_descendants(scene, o.id)) bounds.expand(scene.world_bounds(*scene.find(part)));
        if (flat(bounds.size())) continue;
        const bool middle = seen.box.left < 0.5f && seen.box.right > 0.5f && seen.box.top < 0.5f && seen.box.bottom > 0.5f;
        if (!middle || seen.share < 0.05f) continue;
        // Cut on two sides that face each other, it is a close-up; seen by half, one stands in it.
        if (seen.inside > 0.985f || seen.inside < 0.5f || (seen.cut_left && seen.cut_right) || (seen.cut_top && seen.cut_bottom)) return std::nullopt;
        const char* const edge = seen.cut_top ? "top" : seen.cut_bottom ? "bottom" : seen.cut_left ? "left" : seen.cut_right ? "right" : nullptr;
        if (edge == nullptr) return std::nullopt;
        return "'" + o.name + "', the main thing in the picture, is cut off by its " + edge + " edge, which looks like a mistake: move the camera back a little, or give it 'frames': [\"" +
               o.name + "\"], which also follows when the thing changes";
    }
    return std::nullopt;
}

CommandResult second_look(const Scene& scene, render::RenderSettings settings) {
    const Object* camera = settings.camera ? scene.find(*settings.camera) : scene.active_camera();
    const float aspect = static_cast<float>(settings.width) / static_cast<float>(settings.height);
    const float shrink = std::min(1.0f, static_cast<float>(kLongSide) / static_cast<float>(std::max(settings.width, settings.height)));
    settings.width = std::max(16, static_cast<int>(std::lround(static_cast<float>(settings.width) * shrink)));
    settings.height = std::max(16, static_cast<int>(std::lround(static_cast<float>(settings.height) * shrink)));
    settings.samples = std::min(settings.samples, kSamples);
    settings.max_seconds = std::min(settings.max_seconds, kSeconds);
    settings.denoise = true;
    settings.shutter = 0.0f;
    settings.keep_linear = true;
    const render::RenderResult image = render::render(scene, settings);
    const ops::CameraSight sight = ops::camera_sight(scene, *camera, aspect);

    const auto quoted = [](const Object& o) { return "'" + o.name + "'"; };
    const glm::vec3 eye(scene.world_matrix(*camera)[3]);
    // What shows, with scattered copies counted together.
    std::vector<std::pair<const Object*, float>> shown;
    std::vector<std::string> hidden, plain, cut, covered, slivers, distant;
    struct Copies {
        int noticed = 0;       // show enough to be noticed
        int met = 0;           // show at all
        float largest = 0.0f;  // longest side of the one that shows most, in meters
    };
    std::map<ObjectId, Copies> copies_seen;  // by group
    std::set<ObjectId> patterns;  // what copies were made from often stands aside: the copies are what is to be seen
    for (const Object& o : scene.objects()) {
        if (o.scatter) patterns.insert(o.scatter->sources.begin(), o.scatter->sources.end());
    }
    for (const ops::SeenThing& seen : sight.seen) {
        const Object* o = scene.find(seen.object);
        const Object* group = scattered_in(scene, *o);
        const Object* named = group != nullptr ? group : o;
        if (group != nullptr) {
            Copies& copies = copies_seen[group->id];
            if (seen.share >= 0.0004f) ++copies.noticed;
            if (++copies.met == 1) {  // the one that shows most: thousands would take long
                Bounds one;
                for (const ObjectId part : ops::with_descendants(scene, o->id)) one.expand(scene.world_bounds(*scene.find(part)));
                copies.largest = std::max({one.size().x, one.size().y, one.size().z});
            }
        }
        const auto known = std::find_if(shown.begin(), shown.end(), [&](const auto& s) { return s.first == named; });
        if (known != shown.end()) {
            known->second += seen.share;
            continue;
        }
        shown.emplace_back(named, seen.share);
        if (group != nullptr || (patterns.count(o->id) != 0 && seen.share < 0.002f)) continue;
        if (seen.share >= 0.002f) {
            if (const std::string shape = plain_shape(scene, *o); !shape.empty()) plain.push_back(quoted(*o) + " (" + shape + ")");
        }
        Bounds bounds;
        for (const ObjectId part : ops::with_descendants(scene, o->id)) bounds.expand(scene.world_bounds(*scene.find(part)));
        // Large enough to notice from there, and hardly any of it shows: something stands before it.
        const float from = glm::distance(eye, bounds.center()), large = glm::length(bounds.size());
        const bool notable = from > large && large / from > 0.06f;
        if (seen.share < 0.002f && seen.open < 0.1f && notable && seen.inside > 0.9f) covered.push_back(o->name);
        // A large thing so far off that it is a dot; a mast or a wire is thin from anywhere.
        const glm::vec3 size = bounds.size();
        const float longest = std::max({size.x, size.y, size.z}), shortest = std::min({size.x, size.y, size.z});
        const float between = size.x + size.y + size.z - longest - shortest;
        if (seen.share < 0.0006f && seen.open >= 0.1f && !notable && from > large && longest >= 1.5f && between >= 0.25f * longest) distant.push_back(o->name);
        const bool across = seen.cut_left && seen.cut_right, down = seen.cut_top && seen.cut_bottom;
        const bool sliver = seen.share < 0.004f && seen.inside < 0.5f && notable;
        if ((sliver || (seen.share >= 0.004f && seen.inside < 0.9f)) && !across && !down && !flat(bounds.size())) {
            const std::string edge = seen.cut_left ? "left" : seen.cut_right ? "right" : seen.cut_top ? "top" : seen.cut_bottom ? "bottom" : "";
            if (!edge.empty()) (sliver ? slivers : cut).push_back(quoted(*o) + " (" + edge + " edge)");
        }
    }
    std::stable_sort(shown.begin(), shown.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    std::vector<std::string> in_picture, small;
    for (const auto& [o, share] : shown) {
        if (share >= 0.01f) in_picture.push_back(o->name + " " + percent(share));
        else small.push_back(o->name);
    }
    small = counted(small);
    if (!small.empty() && !in_picture.empty()) small.front() = "and smaller: " + small.front();
    in_picture.insert(in_picture.end(), small.begin(), small.end());
    for (const ObjectId id : sight.unseen) {
        const Object* o = scene.find(id);
        if (patterns.count(id) == 0 && scattered_in(scene, *o) == nullptr) hidden.push_back(o->name);
    }

    json found = json::array();
    const Environment& around = scene.environment();
    for (std::string fault : light_faults(image.rgb.data(), image.rgb.size() / 3)) {
        if (fault.rfind("dim", 0) == 0) {  // how much light it lacks
            char text[80];
            std::snprintf(text, sizeof text, "; set_environment exposure %.1f (now %.1f) would show it at normal brightness",
                          metered_exposure(image.linear, around.view_transform, 0.42f), around.exposure);
            fault += text;
        }
        found.push_back(fault);
    }
    if (const auto missed = look_missed(scene)) found.push_back(*missed);
    const std::vector<std::string> room = room_faults(scene, *camera, aspect);
    const bool empty_front = std::any_of(room.begin(), room.end(), [](const std::string& f) { return f.rfind("empty foreground", 0) == 0; });
    for (const std::string& fault : room) found.push_back(fault);
    for (const ops::BareStretch& bare : sight.bare) {
        const Object* o = scene.find(bare.object);
        if (o->kind == "backdrop") continue;  // empty on purpose
        if (empty_front && bare.box.bottom > 0.95f) continue;  // said already
        found.push_back("bare: " + percent(bare.share) + " of the picture, " + place(bare.box) + ", is nothing but " + quoted(*o));
    }
    if (!plain.empty()) found.push_back("made of one plain shape: " + joined(plain, kListed));
    if (!cut.empty()) found.push_back("cut off by the frame: " + joined(cut, kListed));
    for (const Object& o : scene.objects()) {
        if (!o.scatter || !o.visible || o.scatter->placed == 0) continue;
        const Copies copies = copies_seen.count(o.id) != 0 ? copies_seen.at(o.id) : Copies{};
        const int count = copies.noticed, placed = static_cast<int>(o.scatter->placed);
        const auto known = std::find_if(shown.begin(), shown.end(), [&](const auto& s) { return s.first->id == o.id; });
        const float share = known != shown.end() ? known->second : 0.0f;
        if (count >= 8 || (count >= 4 && share >= 0.003f) || (placed < 8 && 3 * count >= placed)) continue;
        // Pebbles and tufts are small each, and in view all the same.
        if (copies.met > 0 && copies.largest < 0.3f && (share >= 0.01f || copies.met >= 20 || 4 * copies.met >= placed)) continue;
        found.push_back("hardly in the picture: " + (count == 0 ? std::string("none") : std::to_string(count)) + " of the " + std::to_string(placed) + " copies in " + quoted(o) +
                        " can be seen; if they were asked for, give its 'make' {\"in_view\": " + std::to_string(std::min(placed, 8)) + "} or so, and that many are placed where the camera sees them");
    }
    if (!covered.empty()) found.push_back("almost hidden behind other things: " + joined(counted(covered), kListed));
    if (!slivers.empty()) found.push_back("hardly in the picture, only a sliver at its edge: " + joined(slivers, kListed));
    if (!distant.empty()) found.push_back("too far away to make out: " + joined(counted(distant), kListed) + "; if the request names it, bring it nearer");
    if (!hidden.empty()) found.push_back("not in the picture at all: " + joined(counted(hidden), kListed));

    json look = {{"in_picture", joined(in_picture, kNamed)}, {"found", found}};
    if (around.sun_strength > 0.0f && glm::length(around.sun_direction) > 0.0f) {
        const float height = glm::degrees(std::asin(glm::clamp(glm::normalize(around.sun_direction).z, -1.0f, 1.0f)));
        look["sun"] = std::to_string(std::lround(height)) + " degrees above the horizon" + (height > 0.0f && height < 25.0f ? " (sunset: 0 to 3)" : "");
    }
    look["questions"] = json::array({
        "Go through the request word by word and take it literally. Is each thing in it seen here, and as it says: how many and no more, how large, where, and as every adjective has it? Does the light, also in the sky and outside the windows, fit the time and weather it names?",
        "What gives it away as computer-made?",
        "What is the crudest thing in it? Make that one anew, with more parts or as a ready-made thing.",
        "What would a real place or thing like this have that is missing here? Add it, unless the request leaves no room for it."});

    json data = {{"saved", false},
                 {"camera", camera->name},
                 {"width", image.width},
                 {"height", image.height},
                 {"seconds", std::round(image.seconds * 10.0) / 10.0},
                 {"second_look", look},
                 {"next", "This is a small picture to look at once more; the final one is not rendered yet. Judge it as a stranger with a sharp eye "
                          "would, who has only the request beside it. First write down all that is wrong, one line each, most visible first: what was "
                          "found above and your answers to the questions, for every large thing, the light and what is seen outside; a room or a street "
                          "usually has ten or more. Then correct the whole list in one call, and call render_image with purpose \"final\" and the list as "
                          "'corrected': it then renders and saves the picture."}};
    CommandResult result = CommandResult::success(std::move(data));
    if (auto warning = exposure_warning(image.rgb.data(), image.rgb.size() / 3)) result.data["warnings"] = json::array({*warning});
    result.images.push_back({"image/png", io::encode_png_rgb(image.width, image.height, image.rgb.data())});
    return result;
}

}  // namespace shapeword::detail

// present_model: a design for 3D printing (a file from Claude's 3D Builds, a slicer or CAD) to finished pictures:
// a printed finish, a place to stand, light, cameras, a turn and an exploded view, and renders of them.
// It only runs other commands and adds what they have no words for; the stage is an ordinary collection.

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include <glm/gtc/constants.hpp>
#include <glm/matrix.hpp>

#include "args.hpp"
#include "recipes.hpp"
#include "scene_commands.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/video.hpp"
#include "shapeword/ops/modifiers.hpp"
#include "shapeword/ops/scene_query.hpp"

namespace shapeword::detail {
namespace {

constexpr const char* kStage = "Presentation";  // the collection of everything this adds
constexpr const char* kTurntable = "Turntable";
constexpr const char* kHolder = "Presented model";
constexpr const char* kPictureCamera = "Picture camera";
constexpr const char* kCloseCamera = "Close-up camera";
constexpr const char* kTurnCamera = "Turntable camera";
constexpr const char* kApartCamera = "Exploded camera";
constexpr float kTurnSeconds = 4.0f;
constexpr float kApartStart = 4.5f, kApartSeconds = 1.25f, kApartHold = 1.0f;  // after the turn
constexpr float kFps = 24.0f;

std::string utf8(const std::filesystem::path& path) {
    const std::u8string text = path.u8string();
    return std::string(text.begin(), text.end());
}

// Runs another command's work on the scene, as one step of this one.
class Runner {
public:
    Runner(const CommandProcessor& processor, Scene& scene) : processor_(processor), scene_(scene) {}
    CommandResult operator()(const char* tool, const json& arguments) const {
        const CommandSpec* spec = processor_.find(tool);
        if (spec == nullptr) throw std::logic_error(std::string("no command ") + tool);
        CommandResult result = spec->run(scene_, arguments);
        if (!result.ok) throw std::invalid_argument(result.data.value("error", std::string(tool) + " failed"));
        if (spec->makes_object) record_recipe(*spec, scene_, arguments, result.data);
        return result;
    }
    // A create tool, for a piece of the stage; returns its name.
    std::string add(const char* tool, const json& arguments) const {
        const std::string name = (*this)(tool, arguments).data.at("created").at("name").get<std::string>();
        for (const ObjectId id : ops::with_descendants(scene_, scene_.find_by_name(name)->id)) scene_.find(id)->collection = kStage;
        return name;
    }

private:
    const CommandProcessor& processor_;
    Scene& scene_;
};

struct Shape {
    float aspect;
    int width, height;              // pictures
    int video_width, video_height;
};

Shape shape_named(const std::string& name) {
    if (name == "wide") return {16.0f / 9.0f, 1920, 1080, 960, 540};
    if (name == "landscape") return {4.0f / 3.0f, 1600, 1200, 960, 720};
    if (name == "square") return {1.0f, 1400, 1400, 720, 720};
    if (name == "portrait") return {3.0f / 4.0f, 1200, 1600, 720, 960};
    throw std::invalid_argument("'shape' must be landscape, wide, square or portrait");
}

// Whether `id` is one of `ids` or below one.
bool within(const Scene& scene, ObjectId id, const std::set<ObjectId>& ids) {
    for (std::size_t steps = 0; id != 0 && steps <= scene.objects().size(); ++steps) {
        if (ids.count(id) != 0) return true;
        const Object* o = scene.find(id);
        id = o != nullptr ? o->parent : 0;
    }
    return false;
}

std::array<glm::vec3, 8> corners(const Bounds& b) {
    std::array<glm::vec3, 8> out;
    for (std::size_t k = 0; k < 8; ++k) out[k] = {(k & 1) ? b.max.x : b.min.x, (k & 2) ? b.max.y : b.min.y, (k & 4) ? b.max.z : b.min.z};
    return out;
}

// From the subject toward the camera: `side` degrees around from its front (-Y), toward its left (-X) if negative.
glm::vec3 view_from(float side, float elevation) {
    const float a = glm::radians(side), e = glm::radians(elevation);
    return {std::cos(e) * std::sin(a), -std::cos(e) * std::cos(a), std::sin(e)};
}

// Where a camera looking along -`back` holds all the points in its picture, `margin` of it free on each side.
glm::vec3 stand_back(const std::vector<glm::vec3>& points, const glm::vec3& back, float lens, float aspect, float margin) {
    const glm::vec3 right = glm::normalize(glm::cross(glm::vec3(0, 0, 1), back)), up = glm::cross(back, right);
    const float half = 18.0f / lens * (1.0f - 2.0f * margin);  // across the picture's longer side
    const float tx = aspect >= 1.0f ? half : half * aspect, ty = aspect >= 1.0f ? half / aspect : half;
    float x_most = -1e30f, x_least = 1e30f, y_most = -1e30f, y_least = 1e30f;
    for (const glm::vec3& p : points) {
        const float x = glm::dot(p, right), y = glm::dot(p, up), z = glm::dot(p, back);
        x_most = std::max(x_most, x + tx * z);
        x_least = std::min(x_least, x - tx * z);
        y_most = std::max(y_most, y + ty * z);
        y_least = std::min(y_least, y - ty * z);
    }
    const float depth = std::max((x_most - x_least) / (2.0f * tx), (y_most - y_least) / (2.0f * ty));
    return right * (0.5f * (x_most + x_least)) + up * (0.5f * (y_most + y_least)) + back * depth;
}

// The f-number at which about `depth` meters are sharp around something `distance` meters away.
float fstop_for(float depth, float distance, float lens) {
    const float n = 1000.0f * depth * lens * lens / (2.0f * 0.03f * 1e6f * distance * distance);
    return std::clamp(n, 2.8f, 90.0f);
}

// The model as it is presented: its parts, standing at the origin of the turntable.
struct Subject {
    std::vector<ObjectId> parts;   // its meshes
    ObjectId largest = 0;
    Bounds bounds;
    float radius = 0.0f;  // around the turntable's axis
    float size = 0.0f;    // its largest measure
};

Subject measure_subject(const Scene& scene, ObjectId pivot, const std::set<ObjectId>& roots) {
    Subject s;
    float most = -1.0f;
    const glm::vec3 axis(scene.world_matrix(*scene.find(pivot))[3]);
    for (const Object& o : scene.objects()) {
        if (o.type != ObjectType::Mesh || !o.visible || !o.shown_mesh() || !within(scene, o.id, roots)) continue;
        const Bounds b = scene.world_bounds(o);
        if (b.empty) continue;
        s.parts.push_back(o.id);
        s.bounds.expand(b);
        if (glm::length(b.size()) > most) {
            most = glm::length(b.size());
            s.largest = o.id;
        }
        const glm::mat4 world = scene.world_matrix(o);
        for (const glm::vec3& p : o.shown_mesh()->positions) {
            const glm::vec3 q(world * glm::vec4(p, 1.0f));
            s.radius = std::max(s.radius, glm::length(glm::vec2(q - axis)));
        }
    }
    if (s.parts.empty()) throw std::invalid_argument("there is no visible model to present: give the 'path' of its file, or the 'names' of its objects");
    s.size = std::max(2.0f * s.radius, s.bounds.size().z);
    if (!(s.size > 1e-5f)) throw std::invalid_argument("the model has no size");
    return s;
}

// A stack of books lying at x and toward +X (the side the picture looks toward), against a wall at y = `back`: spines to
// the front, and the ends of the pages to the model.
void add_books(const Runner& run, float x, float back, float z) {
    struct Book {
        float thick, deep, high, in;
        const char* color;
    };
    static constexpr Book books[] = {{0.034f, 0.165f, 0.232f, 0.0f, "#b4654a"}, {0.022f, 0.15f, 0.215f, 0.006f, "#39465a"},
                                     {0.028f, 0.155f, 0.22f, 0.002f, "#c9a86a"}, {0.018f, 0.14f, 0.198f, 0.011f, "#7a8c86"}};
    constexpr float kBoard = 0.0025f, kInset = 0.004f;
    for (const Book& b : books) {
        const float left = x + b.in, front = back - 0.01f - b.deep;
        const auto block = [&](const char* name, const glm::vec3& low, const glm::vec3& size, const char* color, float bevel) {
            const glm::vec3 at = low + 0.5f * size;
            run.add("create_primitive", {{"shape", "box"}, {"name", name}, {"dimensions", {size.x, size.y, size.z}}, {"bevel", bevel},
                                         {"location", {at.x, at.y, at.z}}, {"color", color}, {"roughness", 0.8}});
        };
        block("Book cover", {left, front, z}, {b.high, b.deep, kBoard}, b.color, 0.0008f);
        block("Book cover", {left, front, z + b.thick - kBoard}, {b.high, b.deep, kBoard}, b.color, 0.0008f);
        block("Book spine", {left, front, z + kBoard}, {b.high, kBoard, b.thick - 2.0f * kBoard}, b.color, 0.0f);
        block("Book pages", {left + kInset, front + kBoard, z + kBoard}, {b.high - 2.0f * kInset, b.deep - kBoard - kInset, b.thick - 2.0f * kBoard}, "#ece5d6", 0.0f);
        z += b.thick;
    }
}

// Builds the surroundings; the model stands at (0, 0, height returned). `wall_y`: where the wall's face is, for hanging.
constexpr float kDeskHeight = 0.74f, kShelfHeight = 1.35f, kWallHeight = 1.5f;

void build_setting(const Runner& run, const std::string& setting, const Subject& s, const std::string& background) {
    const float size = s.size, r = s.radius;
    const auto wall = [&](float y, const char* color, float reach) {
        const float w = std::max(4.0f, 14.0f * reach), h = std::max(3.0f, 6.0f * reach);
        run.add("create_primitive", {{"shape", "box"}, {"name", "Wall"}, {"dimensions", {w, 0.1f, h}}, {"location", {0, y + 0.05f, 0.5f * h}},
                                     {"material", "plaster"}, {"color", background.empty() ? json(color) : json(background)}});
    };
    if (setting == "studio") {
        run.add("create_backdrop", {{"width", 14.0f * size}, {"depth", 9.0f * size}, {"height", 7.0f * size}, {"radius", 2.0f * size},
                                    {"location", {0, 1.0f * size, 0}}, {"color", background.empty() ? "#dedad3" : background}});
    } else if (setting == "desk") {
        const float width = std::max(1.4f, 6.0f * r), depth = std::max(0.7f, 4.0f * r), back = 0.5f * depth;
        wall(back + 0.02f, "#cfd4cf", size);
        run.add("create_primitive", {{"shape", "box"}, {"name", "Desk"}, {"dimensions", {width, depth, 0.03f}}, {"bevel", 0.003},
                                     {"location", {0, 0, kDeskHeight - 0.015f}}, {"material", "oak"}});
        if (r < 0.3f) {  // things of a known size, so the model's own can be seen
            run.add("create_primitive", {{"shape", "box"}, {"name", "Notebook"}, {"dimensions", {0.148f, 0.21f, 0.014f}}, {"bevel", 0.002}, {"rotation", {0, 0, 12}},
                                         {"location", {r + 0.13f, 0.03f, kDeskHeight + 0.007f}}, {"color", "#2f4a4f"}, {"roughness", 0.8}});
            run.add("create_lathe", {{"name", "Mug"}, {"segments", 64}, {"location", {0.0f, std::min(r + 0.1f, back - 0.06f), kDeskHeight}}, {"material", "ceramic"}, {"color", "#e9e4da"},
                                     {"profile", {{0, 0}, {0.034, 0}, {0.039, 0.004}, {0.041, 0.09}, {0.0395, 0.092}, {0.038, 0.09}, {0.036, 0.008}, {0, 0.008}}}});
        }
    } else if (setting == "shelf") {
        const float width = std::max(1.0f, 5.0f * r), depth = std::max(0.24f, 2.4f * r), back = 0.5f * depth;
        wall(back, "#c8cec6", size);
        run.add("create_primitive", {{"shape", "box"}, {"name", "Shelf"}, {"dimensions", {width, depth, 0.028f}}, {"bevel", 0.002},
                                     {"location", {0, 0, kShelfHeight - 0.014f}}, {"material", "walnut"}});
        if (width * 0.5f - r > 0.2f) add_books(run, r + 0.03f, back, kShelfHeight);
    } else {  // wall
        wall(0.0f, "#d6d8d2", size);
    }
}

struct Suggestion {
    glm::vec3 rotation;
    std::string why;
};

// How a model should rather be turned, when it lies on a wall as it lay on the printer's bed, or would fall over.
std::optional<Suggestion> better_position(const Scene& scene, const Subject& s, const std::string& setting) {
    // For each side of its box (+X, -X, +Y, ...): how much of it is flat surface of the model, 0 to 1.
    std::array<float, 6> flat{};
    glm::vec3 middle(0.0f);
    float area = 0.0f;
    const glm::vec3 size = glm::max(s.bounds.size(), glm::vec3(1e-6f));
    std::vector<glm::vec3> points;
    for (const ObjectId id : s.parts) {
        const Object& o = *scene.find(id);
        const glm::mat4 world = scene.world_matrix(o);
        const Mesh& m = *o.shown_mesh();
        const std::size_t first = points.size();
        for (const glm::vec3& p : m.positions) points.emplace_back(world * glm::vec4(p, 1.0f));
        for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
            const glm::vec3 a = points[first + m.indices[i]], b = points[first + m.indices[i + 1]], c = points[first + m.indices[i + 2]];
            const glm::vec3 n = 0.5f * glm::cross(b - a, c - a), at = (a + b + c) / 3.0f;
            const float share = glm::length(n);
            middle += share * at;
            area += share;
            for (int axis = 0; axis < 3; ++axis) {
                if (std::abs(n[axis]) < 0.99f * share) continue;
                const bool low = std::abs(at[axis] - s.bounds.min[axis]) < 0.02f * size[axis];
                const bool high = std::abs(at[axis] - s.bounds.max[axis]) < 0.02f * size[axis];
                const float face = size[(axis + 1) % 3] * size[(axis + 2) % 3];
                if (low || high) flat[static_cast<std::size_t>(2 * axis + (high ? 0 : 1))] += std::abs(n[axis]) / face;
            }
        }
    }
    if (!(area > 0.0f)) return std::nullopt;
    middle /= area;
    const auto side = [](int k) {
        glm::vec3 d(0.0f);
        d[k / 2] = k % 2 == 0 ? 1.0f : -1.0f;
        return d;
    };
    // The angles that bring `from` to `to` and `up` to +Z, with `to` level.
    const auto turned = [](const glm::vec3& from, const glm::vec3& to, const glm::vec3& up) {
        const glm::mat3 now(from, up, glm::cross(from, up)), then(to, glm::vec3(0, 0, 1), glm::cross(to, glm::vec3(0, 0, 1)));
        const glm::mat3 r = then * glm::transpose(now);  // columns: where X, Y and Z go; r = Rz * Ry * Rx
        const float y = std::asin(std::clamp(-r[0][2], -1.0f, 1.0f));
        const bool locked = std::abs(r[0][2]) > 0.999f;
        const glm::vec3 angles(locked ? std::atan2(-r[2][1], r[1][1]) : std::atan2(r[1][2], r[2][2]), y, locked ? 0.0f : std::atan2(r[0][1], r[0][0]));
        return glm::round(glm::degrees(angles)) + 0.0f;
    };
    const auto text = [](const glm::vec3& v) {
        const auto n = [](float x) { return std::to_string(static_cast<int>(x)); };
        return "[" + n(v.x) + ", " + n(v.y) + ", " + n(v.z) + "]";
    };

    if (setting == "wall") {
        if (size.z >= 0.7f * std::max(size.x, size.y)) return std::nullopt;  // it stands up already
        // It lies. Its back is its flattest side, the longest measure along that goes up (Y of the file if in doubt).
        std::vector<std::pair<float, Suggestion>> found;
        for (int k = 0; k < 6; ++k) {
            if (k == 4 || flat[static_cast<std::size_t>(k)] < 0.3f) continue;  // its top on the bed is what is seen
            const int one = k / 2 == 1 ? 0 : 1, other = k / 2 == 2 ? 0 : 2;
            const int up = size[one] >= 0.95f * size[other] ? one : other;
            found.push_back({flat[static_cast<std::size_t>(k)] + (k == 5 ? 0.05f : 0.0f), {turned(side(k), {0, 1, 0}, side(2 * up)), k == 5 ? "its underside" : "a flat side of it"}});
        }
        if (found.empty()) return std::nullopt;
        std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string why = "the model lies against the wall as it lay on the printer's bed. To hang it with " + found.front().second.why +
                          " to the wall give rotation " + text(found.front().second.rotation);
        for (std::size_t i = 1; i < std::min<std::size_t>(found.size(), 3); ++i) why += (i == 1 ? "; other ways: " : ", ") + text(found[i].second.rotation);
        return Suggestion{found.front().second.rotation, why};
    }

    // Standing: would it fall over with a side down? Its middle has to be above what it stands on, seen from every way.
    const auto falls = [&](const glm::vec3& down) {
        const glm::vec3 u = std::abs(down.x) > 0.5f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0), v = glm::cross(down, u);
        float lowest = -1e30f, highest = 1e30f;
        for (const glm::vec3& p : points) {
            lowest = std::max(lowest, glm::dot(p, down));
            highest = std::min(highest, glm::dot(p, down));
        }
        const float band = std::max(0.0003f, 0.01f * (lowest - highest));
        float beyond = -1e30f;
        for (int i = 0; i < 48; ++i) {
            const float a = glm::two_pi<float>() * static_cast<float>(i) / 48.0f;
            const glm::vec3 d = std::cos(a) * u + std::sin(a) * v;
            float reach = -1e30f;
            for (const glm::vec3& p : points) {
                if (glm::dot(p, down) >= lowest - band) reach = std::max(reach, glm::dot(p, d));
            }
            beyond = std::max(beyond, glm::dot(middle, d) - reach);
        }
        return beyond > 0.02f * s.size;
    };
    if (points.size() > 2'000'000 || !falls({0, 0, -1})) return std::nullopt;
    int best = -1;
    for (int k = 0; k < 6; ++k) {
        if (k != 5 && flat[static_cast<std::size_t>(k)] > 0.05f && (best < 0 || flat[static_cast<std::size_t>(k)] > flat[static_cast<std::size_t>(best)]) && !falls(side(k))) best = k;
    }
    if (best < 0) return std::nullopt;
    const glm::vec3 up = -side(best);
    const glm::vec3 back = best / 2 == 1 ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);  // what was its top or its back stays behind
    const glm::vec3 rotation = turned(back, {0, 1, 0}, up);
    return Suggestion{rotation, "the model would fall over as it stands: rotation " + text(rotation) + " stands it on its largest flat side"};
}

// A soft key light from the front left, a rim from the back right and fill, as far away as the model is large.
void light_setting(const Runner& run, const std::string& setting, const Subject& s) {
    const bool room = setting != "studio";
    const float k = std::max(s.size, room ? 0.14f : 0.0f);
    const glm::vec3 middle = s.bounds.center();
    const glm::vec3 key = middle + k * (setting == "wall" ? glm::vec3(-3.4f, -3.2f, 3.0f) : glm::vec3(-3.0f, -3.0f, 3.8f));
    run.add("create_light", {{"type", "area"}, {"name", "Key light"}, {"location", {key.x, key.y, key.z}}, {"look_at", {middle.x, middle.y, middle.z}},
                             {"size", (room ? 2.6f : 3.4f) * k}, {"power", (setting == "shelf" || setting == "wall" ? 625.0f : 475.0f) * k * k}, {"color", "#fff6ea"}});
    if (setting == "studio" || setting == "desk") {
        const glm::vec3 rim = middle + k * (room ? glm::vec3(3.2f, -0.6f, 2.6f) : glm::vec3(3.0f, 1.2f, 2.6f));
        run.add("create_light", {{"type", "area"}, {"name", "Rim light"}, {"location", {rim.x, rim.y, rim.z}}, {"look_at", {middle.x, middle.y, middle.z}},
                                 {"size", 2.0f * k}, {"power", 330.0f * k * k}, {"color", "#e6eeff"}});
    }
    // "standard" shows a filament in its own color; "agx" would wash bright ones out.
    run("set_environment", {{"sky", "studio"}, {"sun_strength", 0}, {"ambient", room ? 0.3 : 0.35}, {"view_transform", "standard"}, {"exposure", 0},
                            {"background", "#b9b6b0"}, {"fog", 0}});
}

void add_camera(const Runner& run, Scene& scene, const char* name, const glm::vec3& at, const glm::vec3& back, float lens, float size, bool active) {
    const glm::vec3 to = at - back;
    run.add("create_camera", {{"name", name}, {"location", {at.x, at.y, at.z}}, {"look_at", {to.x, to.y, to.z}}, {"lens", lens},
                              {"clip_start", std::clamp(0.02f * size, 0.0001f, 0.1f)}, {"clip_end", std::max(100.0f, 200.0f * size)}, {"active", active}});
    if (scene.find_by_name(name) == nullptr) throw std::logic_error("the camera got another name");
}

void set_cameras(const Runner& run, Scene& scene, const std::string& setting, const Subject& s, const Shape& shape) {
    const bool hung = setting == "wall";
    const float elevation = setting == "shelf" ? 8.0f : hung ? 4.0f : setting == "desk" ? 22.0f : 18.0f;
    const float lens = 70.0f, side = hung ? -28.0f : -26.0f;
    const float margin = setting == "studio" ? 0.1f : hung ? 0.2f : 0.22f;
    const glm::vec3 back = view_from(side, elevation);
    const std::array<glm::vec3, 8> box = corners(s.bounds);
    const std::vector<glm::vec3> all(box.begin(), box.end());
    add_camera(run, scene, kPictureCamera, stand_back(all, back, lens, shape.aspect, margin), back, lens, s.size, true);
    if (setting != "studio") {  // the room a little out of focus
        Object& camera = *scene.find_by_name(kPictureCamera);
        const float distance = glm::distance(glm::vec3(scene.world_matrix(camera)[3]), s.bounds.center());
        camera.camera.focus_object = s.largest;
        camera.camera.fstop = fstop_for(2.5f * s.size, distance, lens);
    }

    // The close-up: a third of the model, around what is seen of its upper front.
    const glm::vec3 near_back = view_from(24.0f, elevation + 6.0f);
    glm::vec3 target = s.bounds.center() + glm::vec3(0, 0, 0.18f * s.bounds.size().z);
    const std::set<ObjectId> parts(s.parts.begin(), s.parts.end());
    const ops::SceneGeometry geometry(scene, [&](const Object& o) { return parts.count(o.id) != 0; });
    if (const auto hit = geometry.cast(target + near_back * (4.0f * s.size), -near_back, 8.0f * s.size)) target = hit->point;
    const float reach = 0.42f * s.size, close_lens = 85.0f;
    const float distance = 0.5f * reach * close_lens / 18.0f * std::max(1.0f, 1.0f / shape.aspect);
    add_camera(run, scene, kCloseCamera, target + near_back * distance, near_back, close_lens, s.size, false);
    Object& close = *scene.find_by_name(kCloseCamera);
    close.camera.focus_distance = distance;
    close.camera.fstop = fstop_for(0.45f * s.size, distance, close_lens);

    // The turn: far enough that nothing leaves the picture on the way around. What hangs on a wall is passed by instead.
    std::vector<glm::vec3> around;
    if (hung) {
        around = all;
    } else {
        for (int i = 0; i < 24; ++i) {
            const float a = glm::two_pi<float>() * static_cast<float>(i) / 24.0f;
            for (const float z : {s.bounds.min.z, s.bounds.max.z}) around.emplace_back(s.radius * std::cos(a), s.radius * std::sin(a), z);
        }
    }
    const glm::vec3 turn_back = view_from(0.0f, elevation);
    const glm::vec3 turn_at = stand_back(around, turn_back, lens, shape.aspect, margin);
    add_camera(run, scene, kTurnCamera, turn_at, turn_back, lens, s.size, false);
    if (hung) {
        const glm::vec3 center = s.bounds.center();
        const float far = glm::distance(turn_at, center) * 1.1f;
        constexpr int kKeys = 32;
        for (int i = 0; i <= kKeys; ++i) {
            const float part = static_cast<float>(i) / kKeys;
            const glm::vec3 at = center + far * view_from(-38.0f * std::cos(glm::two_pi<float>() * part), elevation);
            Object probe = *scene.find_by_name(kTurnCamera);
            probe.transform.translation = at;
            apply_look_at(scene, probe, {{"look_at", {center.x, center.y, center.z}}});
            Object& camera = *scene.find_by_name(kTurnCamera);
            camera.animation.location.push_back({part * kTurnSeconds, at, Interpolation::Linear});
            camera.animation.rotation.push_back({part * kTurnSeconds, probe.transform.rotation, Interpolation::Linear});
        }
    }
}

// Takes away the stage of an earlier call and gives the model back as it was; returns the model's topmost objects.
// `turn`: how it was turned from how its file has it.
std::vector<ObjectId> strike_stage(Scene& scene, glm::vec3& turn) {
    std::vector<ObjectId> model, stage;
    for (const Object& o : scene.objects()) {
        if (o.collection != kStage) continue;
        stage.push_back(o.id);
        if (o.name == kHolder) turn = o.transform.rotation;
    }
    const std::set<ObjectId> staged(stage.begin(), stage.end());
    for (const ObjectId id : stage) {
        if (scene.find(id)->kind != "group") continue;
        for (const ObjectId child : scene.children(id)) {
            if (staged.count(child) == 0) model.push_back(child);
        }
    }
    for (const ObjectId id : model) {
        scene.set_parent(id, 0, false);
        for (const ObjectId part : ops::with_descendants(scene, id)) scene.find(part)->animation.location.clear();  // the exploded view's keys
    }
    for (const ObjectId id : stage) scene.remove(id);
    return model;
}

// Makes these parts look printed, in their own colors; `color` paints them all.
void finish_parts(Scene& scene, const std::vector<ObjectId>& parts, const std::string& filament, const json& color) {
    for (const ObjectId id : parts) {
        Material& m = scene.find(id)->material;
        if (filament != "none") {
            const Material was = m;
            apply_material_args(m, {{"material", filament}});
            m.base_color = was.base_color;
            m.image = was.image;
            m.image_tint = was.image_tint;
            m.image_mapping = was.image_mapping;
            m.image_wrap = was.image_wrap;
            m.image_scale = was.image_scale;
        }
        if (!color.is_null()) {
            m.image.reset();
            apply_material_args(m, {{"color", color}});
        }
    }
}

// A name for files, from the model's.
std::string file_stem(const std::string& name) {
    std::string out;
    for (const char c : name) {
        const auto u = static_cast<unsigned char>(c);
        if (std::isalnum(u) != 0 || u >= 0x80) out.push_back(c);
        else if (!out.empty() && out.back() != '_') out.push_back('_');
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out.empty() ? "model" : out.substr(0, 80);
}

struct Wanted {
    bool picture = false, closeup = false, turntable = false, exploded = false;
};

Wanted wanted_pictures(const json& args, std::size_t parts) {
    Wanted w;
    if (!args.contains("pictures")) return {true, true, false, false};
    for (const std::string& name : required_names(args, "pictures")) {
        if (name == "picture") w.picture = true;
        else if (name == "closeup") w.closeup = true;
        else if (name == "turntable") w.turntable = true;
        else if (name == "exploded") w.exploded = true;
        else throw std::invalid_argument("'pictures' takes picture, closeup, turntable and exploded");
    }
    if (w.exploded && parts < 2) throw std::invalid_argument("an exploded view needs a model of several parts, and this one is a single part");
    return w;
}

// Renders what is wanted into `folder`. The frames of the videos are only kept until those are made.
void render_all(const Runner& run, const Wanted& wanted, const Shape& shape, const std::filesystem::path& folder, const std::string& stem,
                const json& args, CommandResult& result) {
    const bool overwrite = args.value("overwrite", false);
    const bool video = io::video_supported();
    const bool draft = args.value("draft", false);  // to see the motion and framing: half the size, half the frames
    const int smaller = draft ? 2 : 1;
    const float fps = draft ? 12.0f : kFps;
    const std::string movie = video ? ".mp4" : ".gif";
    struct Job {
        const char* name;
        const char* camera;
        float start, end;  // seconds; equal for a still
    };
    std::vector<Job> jobs;
    if (wanted.picture) jobs.push_back({"picture", kPictureCamera, 0, 0});
    if (wanted.closeup) jobs.push_back({"closeup", kCloseCamera, 0, 0});
    if (wanted.turntable) jobs.push_back({"turntable", kTurnCamera, 0, kTurnSeconds});
    if (wanted.exploded) jobs.push_back({"exploded", kApartCamera, kApartStart, kApartStart + 2.0f * kApartSeconds + kApartHold});
    std::error_code error;
    std::filesystem::create_directories(folder, error);
    if (!std::filesystem::is_directory(folder, error)) throw std::invalid_argument("the folder '" + utf8(folder) + "' could not be made");
    const auto file_of = [&](const Job& job) {
        const std::string name = stem + "_" + job.name + (draft ? "_draft" : "") + (job.end > job.start ? movie : ".png");
        return folder / std::filesystem::path(std::u8string(name.begin(), name.end()));
    };
    for (const Job& job : jobs) {
        if (!overwrite && std::filesystem::exists(file_of(job), error)) {
            throw std::invalid_argument("'" + utf8(file_of(job)) + "' already exists; pass overwrite: true to replace it");
        }
    }
    json files = json::object();
    double seconds = 0.0;
    for (const Job& job : jobs) {
        const std::filesystem::path file = file_of(job);
        json call = {{"camera", job.camera}};
        if (args.contains("device")) call["device"] = args["device"];
        CommandResult rendered;
        if (job.end > job.start) {
            // Frames go in a folder of their own, which must be new: it is deleted afterwards.
            std::filesystem::path frames;
            for (int n = 1; n < 1000 && frames.empty(); ++n) {
                const std::string name = stem + "_" + job.name + "_frames" + (n > 1 ? "_" + std::to_string(n) : "");
                const std::filesystem::path candidate = folder / std::filesystem::path(std::u8string(name.begin(), name.end()));
                if (std::filesystem::create_directory(candidate, error)) frames = candidate;
            }
            if (frames.empty()) throw std::runtime_error("no folder for the frames could be made in '" + utf8(folder) + "'");
            struct Cleaner {
                const std::filesystem::path& folder;
                ~Cleaner() {
                    std::error_code ignored;
                    std::filesystem::remove_all(folder, ignored);
                }
            } const cleaner{frames};
            call.update({{"width", shape.video_width / smaller}, {"height", shape.video_height / smaller}, {"samples", args.value("samples", draft ? 4 : 16)}, {"max_seconds", draft ? 5 : 20},
                         {"path", utf8(frames / "f_####.png")}, {"fps", fps}, {"frame_start", std::lround(job.start * fps)},
                         // The turn's last frame would be its first again.
                         {"frame_end", std::lround(job.end * fps) - (job.start == 0.0f ? 1 : 0)}, {video ? "video" : "gif", true}});
            rendered = run("render_image", call);
            std::filesystem::rename(frames / ("f" + movie), file, error);
            if (error) throw std::runtime_error("could not write '" + utf8(file) + "': " + error.message());
        } else {
            call.update({{"width", shape.width / smaller}, {"height", shape.height / smaller}, {"samples", args.value("samples", draft ? 16 : 64)}, {"max_seconds", draft ? 20 : 180},
                         {"path", utf8(file)}, {"overwrite", overwrite}, {"time", 0}});
            rendered = run("render_image", call);
        }
        files[job.name] = utf8(file);
        seconds += rendered.data.value("seconds", 0.0);
        for (const json& w : rendered.data.value("warnings", json::array())) result.data["warnings"].push_back(std::string(job.name) + ": " + w.get<std::string>());
        for (ImageResult& image : rendered.images) result.images.push_back(std::move(image));
    }
    result.data["files"] = std::move(files);
    result.data["render_seconds"] = std::round(seconds * 10.0) / 10.0;
    if (!video && (wanted.turntable || wanted.exploded)) result.data["note"] = "videos were saved as GIF: .mp4 needs the ffmpeg program here";
}

CommandResult present_model(CommandProcessor& processor, Scene& scene, const json& args) {
    const Runner run(processor, scene);
    const std::string setting = optional_string(args, "setting").value_or("studio");
    if (setting != "studio" && setting != "desk" && setting != "shelf" && setting != "wall") throw std::invalid_argument("'setting' must be studio, desk, shelf or wall");
    const Shape shape = shape_named(optional_string(args, "shape").value_or("landscape"));
    const std::string background = optional_string(args, "background").value_or("");
    if (args.contains("path") && args.contains("names")) throw std::invalid_argument("give 'path' or 'names', not both");
    if (args.contains("scale") && !args.contains("path")) throw std::invalid_argument("'scale' goes with 'path': it says what the file's numbers mean");
    json warnings = json::array();
    std::optional<Suggestion> suggested;
    ops::evaluate_modifiers(scene);

    glm::vec3 turn(0.0f);
    // What to present: what an earlier call presented, a file, objects by name, or all there is.
    std::vector<ObjectId> model = strike_stage(scene, turn);
    const bool again = !model.empty();
    bool from_file = false;
    std::string title;
    if (args.contains("path")) {
        json call = {{"path", args["path"]}};
        if (args.contains("scale")) call["scale"] = args["scale"];
        const std::string given = required_string(args, "path");
        const std::u8string name = std::filesystem::path(std::u8string(given.begin(), given.end())).filename().u8string();
        const std::string file(name.begin(), name.end());
        const bool known = std::any_of(scene.objects().begin(), scene.objects().end(), [&](const Object& o) { return o.source && o.source->file == file; });
        if (known) call["update"] = true;  // a new version of a file that is here already
        const CommandResult imported = run("import_mesh", call);
        for (const json& w : imported.data.value("warnings", json::array())) warnings.push_back(w);
        model.clear();
        for (const Object& o : scene.objects()) {
            if (o.source && o.source->file == file) model.push_back(o.id);
        }
        from_file = !known;
        if (!known) turn = glm::vec3(0.0f);
    } else if (args.contains("names")) {
        model.clear();
        turn = glm::vec3(0.0f);
        for (const std::string& name : required_names(args, "names")) model.push_back(require_object(scene, name).id);
    } else if (model.empty()) {
        for (const Object& o : scene.objects()) {
            if (o.type == ObjectType::Mesh && o.visible && o.parent == 0) model.push_back(o.id);
        }
    }
    std::set<ObjectId> roots(model.begin(), model.end());
    for (const ObjectId id : model) {  // those that hang on another of them come along by themselves
        const Object* o = scene.find(id);
        if (o->parent != 0 && within(scene, o->parent, roots)) roots.erase(id);
    }
    if (roots.empty()) throw std::invalid_argument("there is no model to present: give the 'path' of its file, or the 'names' of its objects");
    {
        const Object& first = *scene.find(*roots.begin());
        title = first.source ? first.source->file.substr(0, first.source->file.rfind('.')) : first.name;
    }
    if (args.contains("path")) {
        const std::string given = required_string(args, "path");
        const std::u8string stem = std::filesystem::path(std::u8string(given.begin(), given.end())).stem().u8string();
        title.assign(stem.begin(), stem.end());
    }

    // Everything else is put out of sight, not deleted.
    json hidden = json::array();
    for (Object& o : scene.objects_for_update()) {
        if (o.visible && (o.type == ObjectType::Mesh || o.type == ObjectType::Light) && !within(scene, o.id, roots)) {
            o.visible = false;
            hidden.push_back(o.name);
        }
    }

    // The model on its turntable: turned as asked, its middle on the axis, its lowest point at the foot.
    Object pivot;
    pivot.name = kTurntable;
    pivot.kind = "group";
    pivot.collection = kStage;
    const ObjectId pivot_id = scene.add(std::move(pivot));
    if (scene.find(pivot_id)->name != kTurntable) throw std::invalid_argument(std::string("an object here is called '") + kTurntable + "', a name present_model needs: rename it first");
    for (const char* name : {kPictureCamera, kCloseCamera, kTurnCamera, kApartCamera}) {
        if (scene.find_by_name(name) != nullptr) throw std::invalid_argument(std::string("an object here is called '") + name + "', a name present_model needs: rename it first");
    }
    Object holder;
    holder.name = kHolder;
    holder.kind = "group";
    holder.collection = kStage;
    holder.parent = pivot_id;
    const ObjectId holder_id = scene.add(std::move(holder));
    for (const ObjectId id : roots) {
        Object& o = *scene.find(id);
        o.relations.clear();  // it stands here now, not where it stood
        o.nudge = glm::vec3(0.0f);
        o.visible = true;
        scene.set_parent(id, holder_id, true);
    }
    ops::evaluate_modifiers(scene);
    if (!args.contains("rotation") && turn == glm::vec3(0.0f)) suggested = better_position(scene, measure_subject(scene, pivot_id, roots), setting);
    scene.find(holder_id)->transform.rotation = optional_vec3(args, "rotation").value_or(turn);
    Subject subject = measure_subject(scene, pivot_id, roots);
    const glm::vec3 center = subject.bounds.center();
    const float foot = setting == "studio" ? 0.0f : setting == "desk" ? kDeskHeight : setting == "shelf" ? kShelfHeight : kWallHeight - 0.5f * subject.bounds.size().z;
    scene.find(holder_id)->transform.translation = {-center.x, -center.y, -subject.bounds.min.z};
    scene.find(pivot_id)->transform.translation = {0, setting == "wall" ? -0.5f * subject.bounds.size().y : 0.0f, foot};
    subject = measure_subject(scene, pivot_id, roots);
    if (subject.size > 5.0f || subject.size < 0.003f) {
        warnings.push_back("the model is " + std::to_string(static_cast<int>(std::lround(subject.size * 1000.0f))) + " mm across: if that is not right, give 'scale' (meters per unit of the file)");
    }

    const std::string filament = optional_string(args, "filament").value_or(from_file ? "pla" : "none");
    static const std::set<std::string> filaments = {"none", "pla", "matte_pla", "silk_pla", "petg", "clear_petg"};
    if (filaments.count(filament) == 0) throw std::invalid_argument("'filament' must be pla, matte_pla, silk_pla, petg, clear_petg or none");
    finish_parts(scene, subject.parts, filament, args.value("color", json()));

    build_setting(run, setting, subject, background);
    light_setting(run, setting, subject);
    set_cameras(run, scene, setting, subject, shape);

    if (setting != "wall") {
        std::vector<Keyframe>& keys = scene.find(pivot_id)->animation.rotation;
        keys.push_back({0.0f, glm::vec3(0.0f), Interpolation::Linear});
        keys.push_back({kTurnSeconds, glm::vec3(0, 0, 360), Interpolation::Linear});
    }
    const Wanted wanted = wanted_pictures(args, subject.parts.size());
    json cameras = {kPictureCamera, kCloseCamera, kTurnCamera};
    if (subject.parts.size() > 1) {
        json names = json::array();
        for (const ObjectId id : subject.parts) names.push_back(scene.find(id)->name);
        run("explode_objects", {{"names", names}, {"start", kApartStart}, {"seconds", kApartSeconds}, {"back", true}, {"hold", kApartHold}});
        const Scene apart = posed(scene, kApartStart + kApartSeconds);
        std::vector<glm::vec3> points;
        for (const ObjectId id : subject.parts) {
            for (const glm::vec3& p : corners(apart.world_bounds(*apart.find(id)))) points.push_back(p);
        }
        const glm::vec3 back = view_from(-26.0f, setting == "wall" ? 4.0f : 16.0f);
        add_camera(run, scene, kApartCamera, stand_back(points, back, 70.0f, shape.aspect, 0.08f), back, 70.0f, subject.size, false);
        cameras.push_back(kApartCamera);
    }
    scene.set_time(0.0f);

    json parts = json::array();
    for (const ObjectId id : subject.parts) parts.push_back(scene.find(id)->name);
    const glm::vec3 mm = subject.bounds.size() * 1000.0f;
    const auto tenth = [](float v) { return std::round(static_cast<double>(v) * 10.0) / 10.0; };
    CommandResult result = CommandResult::success({{"model", title}, {"parts", parts}, {"size_mm", {tenth(mm.x), tenth(mm.y), tenth(mm.z)}}, {"setting", setting},
                                                   {"filament", filament}, {"cameras", cameras}});
    if (again) result.data["restaged"] = true;
    if (!hidden.empty()) {
        if (hidden.size() > 20) hidden = std::to_string(hidden.size()) + " objects";
        result.data["hidden"] = hidden;
    }
    if (suggested) {
        warnings.push_back(suggested->why);
        result.data["suggested_rotation"] = {suggested->rotation.x, suggested->rotation.y, suggested->rotation.z};
    }
    if (!warnings.empty()) result.data["warnings"] = warnings;

    if (const auto folder = optional_string(args, "folder")) {
        std::filesystem::path path(std::u8string(folder->begin(), folder->end()));
        if (path.is_relative()) path = processor.export_directory() / path;
        render_all(run, wanted, shape, path.lexically_normal(), file_stem(title), args, result);
    } else if (args.value("preview", true)) {
        json call = {{"camera", kPictureCamera}, {"width", shape.width / 2}, {"height", shape.height / 2}, {"samples", 32}, {"max_seconds", 12}};
        if (args.contains("device")) call["device"] = args["device"];
        CommandResult rendered = run("render_image", call);
        result.images = std::move(rendered.images);
        result.data["next"] = "this is a quick look; call it again with 'folder' to save the finished pictures, or render_image through any of the cameras";
    }
    return result;
}

}  // namespace

void register_present_commands(CommandProcessor& processor) {
    CommandSpec c;
    c.name = "present_model";
    c.description =
        "Turn a 3D print design into finished pictures in one call: a 3MF or STL file from Claude's 3D Builds, a slicer or CAD, or objects "
        "already in the scene. It gives the parts a printed look with visible layers, stands the model at its true size in a studio, on a desk, "
        "on a shelf or against a wall, lights it, and sets up cameras for a main picture, a close-up, a turntable and, with several parts, "
        "an exploded view. Without 'folder' it returns a quick look; with 'folder' it saves the finished main picture and close-up there, for a shop "
        "listing or a post, in about a minute. 'pictures' asks for the videos too; each can take several minutes, so look at one with \"draft\": true first. Call it again to change the setting, filament or shape: "
        "the old stage is replaced and the model kept. With the path of a new version of the same file the new design takes the old one's place. "
        "Other objects in the scene are hidden, not deleted. Everything it adds is ordinary objects in the collection 'Presentation', to adjust as you like.";
    c.input_schema = json::parse(R"({
        "type": "object",
        "properties": {
            "path": {"type": "string", "description": "The model's file: .3mf, .stl, .obj or .ply. Without it: 'names', what was presented last, or else all visible objects."},
            "names": {"type": "array", "items": {"type": "string"}, "minItems": 1, "description": "Objects in the scene to present, instead of a file."},
            "scale": {"type": "number", "description": "With 'path': meters per unit of the file, as in import_mesh, if the size comes out wrong."},
            "setting": {"type": "string", "enum": ["studio", "desk", "shelf", "wall"], "description": "Where it is shown: studio (default), a seamless backdrop; desk, beside a mug and a notebook; shelf, beside books; wall, hung with its back (+Y) to a wall."},
            "filament": {"type": "string", "enum": ["pla", "matte_pla", "silk_pla", "petg", "clear_petg", "none"], "description": "What it looks printed in, keeping the parts' colors; the layers go up the way the file has it. none keeps the materials as they are. Default: pla for a file, none for objects in the scene."},
            "color": {"type": "string", "description": "sRGB hex color for all of it. Default: the colors it has."},
            "background": {"type": "string", "description": "sRGB hex color of the backdrop or wall."},
            "rotation": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "[x, y, z] degrees to turn the model from how the file has it: a hook printed on its side stands up with [90, 0, 0]. Its front is -Y. Default: as it was, and then the result may have a suggested_rotation to give here."},
            "shape": {"type": "string", "enum": ["landscape", "wide", "square", "portrait"], "description": "Of the pictures: landscape 4:3 (default), wide 16:9, square or portrait 3:4."},
            "folder": {"type": "string", "description": "Render the finished pictures and videos into this folder (made if needed)."},
            "pictures": {"type": "array", "items": {"type": "string", "enum": ["picture", "closeup", "turntable", "exploded"]}, "minItems": 1, "description": "With 'folder': which to render. Default: picture and closeup. turntable (4 s) and exploded (3.5 s) are videos and take minutes."},
            "samples": {"type": "integer", "minimum": 1, "maximum": 4096, "description": "With 'folder': samples per pixel. Default 64 for pictures, 16 for videos."},
            "device": {"type": "string", "enum": ["cpu", "gpu", "auto"], "description": "Where to render, as in render_image. Default cpu; gpu is usually much faster for the videos."},
            "draft": {"type": "boolean", "description": "With 'folder': small, grainy and quick versions, videos at 12 frames per second, to check framing and motion before the finished ones. Default false."},
            "overwrite": {"type": "boolean", "description": "Replace files already in 'folder'. Default false."},
            "preview": {"type": "boolean", "description": "Without 'folder': return a quick picture. Default true."}
        },
        "additionalProperties": false
    })");
    c.run = [&processor](Scene& scene, const json& args) { return present_model(processor, scene, args); };
    processor.add(std::move(c));
}

}  // namespace shapeword::detail

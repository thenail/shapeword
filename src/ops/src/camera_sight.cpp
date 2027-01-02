#include "shapeword/ops/camera_sight.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <utility>

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/vec4.hpp>

#include "shapeword/ops/scene_query.hpp"

namespace shapeword::ops {
namespace {

constexpr int kLongSide = 192;        // rays along the picture's longer side
constexpr float kMargin = 0.25f;      // of the picture on each side: looked at too, for what the frame cuts off
constexpr std::size_t kSides = 24;    // flat sides told apart on one object; one with more is not flat
constexpr std::size_t kBareMost = 3;
constexpr std::size_t kLookedFor = 300;  // things no ray met that are looked for one by one
constexpr int kTries = 24;               // rays at each of them
constexpr float kLittle = 0.002f;        // of the picture: less, and it is looked at whether other things hide it

bool seen_through(const Object& o) {
    return o.material.transmission > 0.5f || o.material.volume_only() || (o.material.alpha_mode == AlphaMode::Blend && o.material.opacity < 0.5f);
}

struct Cells {
    int left = 0, top = 0, right = 0, bottom = 0;  // right and bottom are one past the end
    int count() const { return (right - left) * (bottom - top); }
};

// The largest rectangle of cells that all have the same label (0 or more).
Cells largest_rectangle(const std::vector<int>& labels, int width, int height) {
    Cells best;
    std::vector<int> run(static_cast<std::size_t>(width), 0);  // cells of the same label straight up from here
    std::vector<std::pair<int, int>> open;                     // left end and height of rectangles that go on
    const auto label = [&](int x, int y) { return labels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)]; };
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            int& up = run[static_cast<std::size_t>(x)];
            up = label(x, y) < 0 ? 0 : (y > 0 && label(x, y - 1) == label(x, y) ? up + 1 : 1);
        }
        open.clear();
        for (int x = 0; x <= width; ++x) {
            const bool ends = x == width || (x > 0 && label(x, y) != label(x - 1, y));
            const int up = x == width ? 0 : run[static_cast<std::size_t>(x)];
            int left = x;
            while (!open.empty() && (ends || open.back().second >= up)) {
                left = open.back().first;
                const Cells cells{left, y + 1 - open.back().second, x, y + 1};
                if (cells.count() > best.count()) best = cells;
                open.pop_back();
            }
            if (ends) left = x;
            if (up > 0) open.emplace_back(left, up);
        }
    }
    return best;
}

}  // namespace

CameraSight camera_sight(const Scene& scene, const Object& camera, float aspect, float least_bare) {
    CameraSight sight;
    if (camera.type != ObjectType::Camera || !(aspect > 0.0f)) return sight;
    const SceneGeometry geometry(scene, [](const Object& o) { return !seen_through(o); });
    if (geometry.empty()) return sight;
    glm::mat4 world = scene.world_matrix(camera);
    for (int axis = 0; axis < 3; ++axis) {
        const float length = glm::length(glm::vec3(world[axis]));
        if (length > 0.0f) world[axis] /= length;
    }
    const glm::vec3 eye(world[3]);
    const glm::mat3 basis(world);
    const float tan_half = std::tan(vertical_fov(camera.camera, aspect) * 0.5f);

    const int width = std::max(8, aspect >= 1.0f ? kLongSide : static_cast<int>(std::lround(kLongSide * aspect)));
    const int height = std::max(8, aspect >= 1.0f ? static_cast<int>(std::lround(kLongSide / aspect)) : kLongSide);
    const int beside = static_cast<int>(std::lround(kMargin * static_cast<float>(width)));
    const int above = static_cast<int>(std::lround(kMargin * static_cast<float>(height)));

    struct Count {
        int in = 0, out = 0;
        SeenThing thing;
    };
    std::unordered_map<ObjectId, Count> counts;
    std::unordered_map<ObjectId, ObjectId> things;  // part -> the whole it belongs to
    for (const Object& o : scene.objects()) {
        if (o.visible && o.type == ObjectType::Mesh && o.shown_mesh() && !o.shown_mesh()->indices.empty()) things[o.id] = family_of(scene, o);
    }
    std::vector<int> labels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), -1);  // which flat side shows
    std::vector<ObjectId> label_objects;
    std::unordered_map<ObjectId, std::vector<std::pair<glm::vec3, int>>> sides;  // per object: normal, label

    for (int y = -above; y < height + above; ++y) {
        for (int x = -beside; x < width + beside; ++x) {
            const float across = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const float down = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
            const glm::vec3 d = glm::normalize(basis * glm::vec3((2.0f * across - 1.0f) * tan_half * aspect, (1.0f - 2.0f * down) * tan_half, -1.0f));
            const std::optional<SceneHit> hit = geometry.cast(eye + d * camera.camera.clip_start, d, camera.camera.clip_end);
            if (!hit) continue;
            Count& count = counts[things[hit->object]];
            const bool in = x >= 0 && x < width && y >= 0 && y < height;
            if (!in) {
                ++count.out;
                // Beyond exactly one edge, so a corner does not count as two.
                if (y >= 0 && y < height) (x < 0 ? count.thing.cut_left : count.thing.cut_right) = true;
                if (x >= 0 && x < width) (y < 0 ? count.thing.cut_top : count.thing.cut_bottom) = true;
                continue;
            }
            ++count.in;
            PictureBox& box = count.thing.box;
            box.left = std::min(box.left, static_cast<float>(x) / static_cast<float>(width));
            box.right = std::max(box.right, static_cast<float>(x + 1) / static_cast<float>(width));
            box.top = std::min(box.top, static_cast<float>(y) / static_cast<float>(height));
            box.bottom = std::max(box.bottom, static_cast<float>(y + 1) / static_cast<float>(height));
            std::vector<std::pair<glm::vec3, int>>& flat = sides[hit->object];
            const auto same = std::find_if(flat.begin(), flat.end(), [&](const auto& side) { return glm::dot(side.first, hit->normal) > 0.9998f; });
            int label = -1;
            if (same != flat.end()) {
                label = same->second;
            } else if (flat.size() < kSides) {
                label = static_cast<int>(label_objects.size());
                label_objects.push_back(hit->object);
                flat.emplace_back(hit->normal, label);
            }
            labels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = label;
        }
    }

    const float all = static_cast<float>(width * height);
    for (auto& [id, count] : counts) {
        if (count.in == 0) continue;
        count.thing.object = id;
        count.thing.share = static_cast<float>(count.in) / all;
        count.thing.inside = static_cast<float>(count.in) / static_cast<float>(count.in + count.out);
        sight.seen.push_back(count.thing);
    }
    // What the rays passed by may be small: look at spots on it before calling it unseen.
    // And where little of a thing shows: whether it is small, or something stands before it.
    std::vector<ObjectId> missed;
    std::unordered_map<ObjectId, std::pair<int, int>> spots;  // those in the picture, and those of them nothing else hides
    for (const SeenThing& thing : sight.seen) {
        if (thing.share < kLittle && spots.size() < kLookedFor) spots[thing.object] = {0, 0};
    }
    for (const Object& o : scene.objects()) {
        const auto thing = things.find(o.id);
        if (thing == things.end() || seen_through(o)) continue;
        const auto count = counts.find(thing->second);
        if (count != counts.end() && count->second.in > 0) continue;
        if (std::find(missed.begin(), missed.end(), thing->second) == missed.end()) missed.push_back(thing->second);
    }
    // Where a spot on a thing is in the picture, if it is; and whether the thing is what one sees there.
    const auto spot_at = [&](const glm::vec3& to, float& across, float& down) {
        const glm::vec3 local = glm::transpose(basis) * to;
        if (!(-local.z > camera.camera.clip_start)) return false;
        across = 0.5f + 0.5f * local.x / (-local.z * tan_half * aspect);
        down = 0.5f - 0.5f * local.y / (-local.z * tan_half);
        return across >= 0.0f && across <= 1.0f && down >= 0.0f && down <= 1.0f;
    };
    const auto open_to = [&](const glm::vec3& to, ObjectId thing) {
        const float distance = glm::length(to);
        const std::optional<SceneHit> hit = geometry.cast(eye, to / distance, distance * 1.001f);
        return hit && things[hit->object] == thing;
    };
    const auto middle_of = [](const Mesh& mesh, std::size_t triangle) {
        glm::vec3 middle(0.0f);
        for (std::size_t c = 0; c < 3; ++c) middle += mesh.positions[mesh.indices[3 * triangle + c]] / 3.0f;
        return middle;
    };
    if (!spots.empty()) {
        for (const Object& o : scene.objects()) {
            const auto thing = things.find(o.id);
            if (thing == things.end() || seen_through(o)) continue;
            const auto tried = spots.find(thing->second);
            if (tried == spots.end()) continue;
            const Mesh& mesh = *o.shown_mesh();
            const glm::mat4 place = scene.world_matrix(o);
            const std::size_t triangles = mesh.indices.size() / 3;
            const std::size_t step = std::max<std::size_t>(1, triangles / kTries);
            for (std::size_t t = 0; t < triangles; t += step) {
                const glm::vec3 to = glm::vec3(place * glm::vec4(middle_of(mesh, t), 1.0f)) - eye;
                float across = 0.0f, down = 0.0f;
                if (!spot_at(to, across, down)) continue;
                ++tried->second.first;
                if (open_to(to, thing->second)) ++tried->second.second;
            }
        }
        for (SeenThing& thing : sight.seen) {
            const auto tried = spots.find(thing.object);
            if (tried != spots.end() && tried->second.first > 0) thing.open = static_cast<float>(tried->second.second) / static_cast<float>(tried->second.first);
        }
    }
    for (std::size_t k = 0; k < missed.size(); ++k) {
        bool shows = false;
        PictureBox box;
        for (const Object& o : scene.objects()) {
            if (k >= kLookedFor || shows) break;
            const auto thing = things.find(o.id);
            if (thing == things.end() || thing->second != missed[k] || seen_through(o)) continue;
            const Mesh& mesh = *o.shown_mesh();
            const glm::mat4 place = scene.world_matrix(o);
            const std::size_t triangles = mesh.indices.size() / 3;
            const std::size_t step = std::max<std::size_t>(1, triangles / kTries);
            for (std::size_t t = 0; t < triangles && !shows; t += step) {
                const glm::vec3 to = glm::vec3(place * glm::vec4(middle_of(mesh, t), 1.0f)) - eye;
                float across = 0.0f, down = 0.0f;
                if (!spot_at(to, across, down) || !open_to(to, missed[k])) continue;
                shows = true;
                box = {across, down, across, down};
            }
        }
        if (shows) {
            SeenThing thing;
            thing.object = missed[k];
            thing.box = box;
            sight.seen.push_back(thing);
        } else if (k < kLookedFor) {
            sight.unseen.push_back(missed[k]);
        }
    }
    std::sort(sight.seen.begin(), sight.seen.end(), [](const SeenThing& a, const SeenThing& b) { return a.share != b.share ? a.share > b.share : a.object < b.object; });

    while (sight.bare.size() < kBareMost) {
        const Cells cells = largest_rectangle(labels, width, height);
        const float share = static_cast<float>(cells.count()) / all;
        if (cells.count() == 0 || share < least_bare) break;
        const int label = labels[static_cast<std::size_t>(cells.top) * static_cast<std::size_t>(width) + static_cast<std::size_t>(cells.left)];
        sight.bare.push_back({label_objects[static_cast<std::size_t>(label)], share,
                              {static_cast<float>(cells.left) / static_cast<float>(width), static_cast<float>(cells.top) / static_cast<float>(height),
                               static_cast<float>(cells.right) / static_cast<float>(width), static_cast<float>(cells.bottom) / static_cast<float>(height)}});
        for (int y = cells.top; y < cells.bottom; ++y) {
            for (int x = cells.left; x < cells.right; ++x) labels[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = -1;
        }
    }
    return sight;
}

}  // namespace shapeword::ops

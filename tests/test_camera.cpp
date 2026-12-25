// The viewer's orbit camera: scrolling goes toward what is under the cursor, which stays there.

#include <glm/glm.hpp>

#include <memory>
#include <string>

#include "camera.hpp"
#include "check.hpp"
#include "follow.hpp"
#include "shapeword/core/scene.hpp"
#include "shapeword/ops/primitives.hpp"

using namespace shapeword;

namespace {

glm::vec2 seen_at(const detail::OrbitCamera& camera, const glm::vec3& point, float aspect) {
    const glm::vec4 clip = camera.projection(aspect) * camera.view() * glm::vec4(point, 1.0f);
    return glm::vec2(clip) / clip.w;
}

ObjectId box(Scene& scene, const std::string& name, const glm::vec3& size, const glm::vec3& at) {
    Transform t;
    t.translation = at;
    return scene.add(name, std::make_shared<const Mesh>(ops::make_box(size)), t);
}

bool in_picture(const detail::OrbitCamera& camera, const Bounds& b, float aspect) {
    for (int i = 0; i < 8; ++i) {
        const glm::vec2 at = seen_at(camera, {(i & 1) ? b.max.x : b.min.x, (i & 2) ? b.max.y : b.min.y, (i & 4) ? b.max.z : b.min.z}, aspect);
        if (std::abs(at.x) > 1.0f || std::abs(at.y) > 1.0f) return false;
    }
    return true;
}

// The watch window's view goes to what is being built, and past what hides it.
void test_follow() {
    constexpr float kAspect = 16.0f / 9.0f;
    detail::BuildFollower follower;
    detail::OrbitCamera view;
    Scene scene;
    const auto built = [&](const char* name) { return scene.world_bounds(*scene.find_by_name(name)); };

    // The room: all of it, from the usual side.
    box(scene, "Floor", {4.0f, 3.5f, 0.1f}, {0.0f, 0.0f, -0.05f});
    box(scene, "Wall back", {4.0f, 0.12f, 2.8f}, {0.0f, 1.7f, 1.4f});
    auto next = follower.next(scene, view, kAspect);
    CHECK(next.has_value());
    CHECK(in_picture(*next, scene.world_bounds(), kAspect));
    CHECK(test::approx(next->yaw, view.yaw));
    view = *next;
    const float whole = view.distance;

    // A table, and with it a wall between it and the view: the view turns to see the table.
    box(scene, "Wall side", {0.12f, 3.5f, 2.8f}, {2.0f, 0.0f, 1.4f});
    box(scene, "Table", {1.4f, 0.8f, 0.75f}, {0.4f, 0.8f, 0.375f});
    CHECK(detail::seen_share(scene, built("Table"), view) < 0.5f);
    next = follower.next(scene, view, kAspect);
    if (next) view = *next;
    box(scene, "Pancakes", {0.16f, 0.16f, 0.08f}, {0.4f, 0.8f, 0.79f});
    box(scene, "Cup", {0.08f, 0.08f, 0.09f}, {0.7f, 0.9f, 0.795f});
    next = follower.next(scene, view, kAspect);
    CHECK(next.has_value());
    view = *next;
    CHECK(detail::seen_share(scene, built("Pancakes"), view) > 0.7f);
    CHECK(in_picture(view, built("Pancakes"), kAspect) && in_picture(view, built("Cup"), kAspect));
    CHECK(view.distance < 0.5f * whole);  // close
    CHECK(view.distance > 0.8f);          // but not on top of it: the table stays around it

    // A nudge, a new color, something taken away and something beside it: the view rests.
    scene.find_by_name("Cup")->transform.translation.x += 0.001f;
    scene.find_by_name("Cup")->material.roughness = 0.2f;
    CHECK(!follower.next(scene, view, kAspect));
    box(scene, "Spoon", {0.02f, 0.12f, 0.01f}, {0.55f, 0.75f, 0.755f});
    CHECK(!follower.next(scene, view, kAspect));
    scene.remove(scene.find_by_name("Spoon")->id);
    CHECK(!follower.next(scene, view, kAspect));

    // Something elsewhere: there. A ground the size of a field: not all of it.
    box(scene, "Lamp", {0.3f, 0.3f, 1.6f}, {-1.6f, -1.3f, 0.8f});
    next = follower.next(scene, view, kAspect);
    CHECK(next.has_value() && in_picture(*next, built("Lamp"), kAspect));
    view = *next;
    box(scene, "Ground", {300.0f, 300.0f, 0.1f}, {0.0f, 0.0f, -0.2f});
    CHECK(!follower.next(scene, view, kAspect));
    box(scene, "Hidden", {9.0f, 9.0f, 9.0f}, {30.0f, 0.0f, 0.0f});
    scene.find_by_name("Hidden")->visible = false;
    CHECK(!follower.next(scene, view, kAspect));

    // Another scene: as a whole again, its ground left out. An empty one is no trouble.
    follower.reset();
    next = follower.next(scene, view, kAspect);
    CHECK(next.has_value() && in_picture(*next, built("Table"), kAspect) && next->distance < 30.0f);
    follower.reset();
    CHECK(follower.next(Scene{}, view, kAspect).has_value());
    CHECK(!follower.next(Scene{}, view, kAspect));

    // A closed box around it hides it from every side: no turning in vain.
    Scene closed;
    box(closed, "House", {8.0f, 8.0f, 6.0f}, {0.0f, 0.0f, 3.0f});
    follower.reset();
    view = *follower.next(closed, view, kAspect);
    box(closed, "Chair", {0.5f, 0.5f, 0.9f}, {0.0f, 0.0f, 0.5f});
    next = follower.next(closed, view, kAspect);
    CHECK(!next || test::approx(next->yaw, view.yaw));

    // A garden outside the window: what is put on the table is still seen from close by.
    Scene garden;
    box(garden, "Floor", {5.0f, 4.0f, 0.05f}, {0.0f, 0.0f, -0.025f});
    box(garden, "Wall", {5.0f, 0.12f, 2.8f}, {0.0f, 1.5f, 1.4f});
    box(garden, "Lawn", {24.0f, 24.0f, 0.05f}, {0.0f, 13.6f, -0.1f});
    box(garden, "Tree", {3.0f, 3.0f, 5.0f}, {5.0f, 8.0f, 2.5f});
    box(garden, "Table", {1.4f, 0.8f, 0.75f}, {0.0f, 1.0f, 0.375f});
    follower.reset();
    view = *follower.next(garden, detail::OrbitCamera{}, kAspect);
    box(garden, "Plate", {0.26f, 0.26f, 0.1f}, {0.0f, 0.9f, 0.8f});
    next = follower.next(garden, view, kAspect);
    CHECK(next.has_value());
    view = *next;
    CHECK(in_picture(view, garden.world_bounds(*garden.find_by_name("Plate")), kAspect));
    CHECK(view.distance < 4.0f && view.distance > 0.8f);
    // Something tiny on the same table: not on top of it.
    box(garden, "Crumb", {0.01f, 0.01f, 0.01f}, {-0.6f, 0.65f, 0.755f});
    next = follower.next(garden, view, kAspect);
    if (next) view = *next;
    CHECK(view.distance > 0.8f);
    // Something far away changed: the view stays. A wall shifted together with something new: to what is new.
    garden.find_by_name("Tree")->transform.translation.x += 2.0f;
    CHECK(!follower.next(garden, view, kAspect));
    view.distance *= 6.0f;
    garden.find_by_name("Wall")->transform.translation.y += 0.3f;
    box(garden, "Cup", {0.08f, 0.08f, 0.09f}, {0.4f, 0.9f, 0.8f});
    next = follower.next(garden, view, kAspect);
    CHECK(next.has_value() && next->distance < 4.0f);

    // The way there starts and ends where it should.
    detail::OrbitCamera far_off = view;
    far_off.distance *= 9.0f;
    far_off.yaw += 1.0f;
    CHECK(test::approx(detail::between(view, far_off, 0.0f).distance, view.distance));
    CHECK(test::approx(detail::between(view, far_off, 0.5f).distance, view.distance * 3.0f, 1e-2f));
    CHECK(test::approx(detail::between(view, far_off, 1.0f).yaw, far_off.yaw));
}

}  // namespace

void run_camera_tests() {
    test_follow();
    constexpr float kAspect = 1.6f;
    detail::OrbitCamera start;
    start.target = {1.0f, -2.0f, 0.5f};

    // The point at a place in the picture is seen at that place.
    const glm::vec2 cursor(0.6f, -0.4f);
    const glm::vec3 beside = start.point_at(cursor, kAspect);
    CHECK(glm::length(seen_at(start, beside, kAspect) - cursor) < 1e-3f);
    CHECK(glm::length(start.point_at({0.0f, 0.0f}, kAspect) - start.target) < 1e-4f);

    // Zooming in and out keeps it there, also when it is a surface in front of or behind the target.
    const glm::vec3 nearer = start.eye() + (beside - start.eye()) * 0.4f;
    const glm::vec3 farther = start.eye() + (beside - start.eye()) * 2.5f;
    for (const glm::vec3& point : {beside, nearer, farther}) {
        for (const float steps : {1.0f, 8.0f, -5.0f}) {
            detail::OrbitCamera camera = start;
            camera.zoom(steps, point);
            CHECK((camera.distance < start.distance) == (steps > 0.0f));
            CHECK((glm::distance(camera.eye(), point) < glm::distance(start.eye(), point)) == (steps > 0.0f));
            CHECK(glm::length(seen_at(camera, point, kAspect) - cursor) < 1e-2f);
            CHECK(camera.yaw == start.yaw && camera.pitch == start.pitch);
        }
    }

    // Turning keeps what it goes around in its place in the picture and as far away, up to the poles.
    for (const glm::vec3& point : {beside, nearer, farther}) {
        detail::OrbitCamera camera = start;
        for (const glm::vec2& drag : {glm::vec2(120.0f, 0.0f), glm::vec2(-300.0f, 40.0f), glm::vec2(5.0f, 900.0f), glm::vec2(80.0f, -2000.0f)}) {
            camera.orbit(drag.x, drag.y, point);
            CHECK(glm::length(seen_at(camera, point, kAspect) - cursor) < 1e-2f);
            CHECK(test::approx(glm::distance(camera.eye(), point), glm::distance(start.eye(), point), 1e-3f));
        }
        CHECK(camera.distance == start.distance && camera.yaw != start.yaw);
    }
    detail::OrbitCamera around = start;
    around.orbit(50.0f, 20.0f, around.target);
    CHECK(glm::length(around.target - start.target) < 1e-5f);

    // A scene that is all in the picture turns around its middle, also when it was dragged aside; its ground does not
    // count. One that is only partly there does not.
    Scene scene;
    box(scene, "Ground", {300.0f, 300.0f, 0.1f}, {0.0f, 0.0f, -0.05f});
    box(scene, "Left", {1.0f, 1.0f, 2.0f}, {-1.0f, 0.0f, 1.0f});
    box(scene, "Right", {1.0f, 1.0f, 2.0f}, {1.0f, 0.0f, 1.0f});
    detail::OrbitCamera view;
    view.pan(150.0f, 60.0f, 900.0f);
    const auto middle = detail::middle_in_view(scene, view, kAspect);
    CHECK(middle && glm::distance(*middle, glm::vec3(0.0f, 0.0f, 1.0f)) < 1e-4f);
    view.distance = 1.5f;
    CHECK(!detail::middle_in_view(scene, view, kAspect));
    CHECK(!detail::middle_in_view(Scene{}, view, kAspect));

    // Toward the target it is a plain zoom.
    detail::OrbitCamera plain = start;
    plain.zoom(3.0f, plain.target);
    CHECK(glm::length(plain.target - start.target) < 1e-5f);

    // At the closest it stops, and does not slide on.
    detail::OrbitCamera close = start;
    close.zoom(1000.0f, beside);
    const glm::vec3 stopped = close.target;
    close.zoom(5.0f, beside);
    CHECK(glm::length(close.target - stopped) < 1e-5f);
}

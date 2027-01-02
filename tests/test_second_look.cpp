// The critical second look: the first final picture of a scene is a small one with what can be measured in it and
// questions, saved nowhere; the next one is the real one. And what a camera sees of a scene.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/ops/camera_sight.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

CommandResult run(CommandProcessor& p, const char* tool, const json& args) {
    CommandResult r = p.execute(tool, args);
    CHECK(r.ok);
    if (!r.ok) std::printf("    %s %s\n", tool, r.data.dump().c_str());
    return r;
}

bool near(float a, float b, float apart) {
    if (std::abs(a - b) > apart) std::printf("    %.4f, not %.4f\n", a, b);
    return std::abs(a - b) <= apart;
}

json box(const char* name, const json& size, const json& at) {
    return {{"shape", "box"}, {"name", name}, {"dimensions", size}, {"location", at}};
}

const ops::SeenThing* seen(const ops::CameraSight& sight, const Scene& scene, const char* name) {
    const Object* o = scene.find_by_name(name);
    for (const ops::SeenThing& s : sight.seen) {
        if (o != nullptr && s.object == o->id) return &s;
    }
    return nullptr;
}

bool missing(const ops::CameraSight& sight, const Scene& scene, const char* name) {
    const Object* o = scene.find_by_name(name);
    return o != nullptr && std::find(sight.unseen.begin(), sight.unseen.end(), o->id) != sight.unseen.end();
}

// Looks along +Y from 10 m away with a 36 mm lens: 10 m wide there, and 6.667 m high at 3:2.
void add_camera(CommandProcessor& p) {
    run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -10, 0}}, {"rotation", {90, 0, 0}}, {"lens", 36}, {"active", true}});
}

void test_sight() {
    CommandProcessor p;
    add_camera(p);
    run(p, "create_primitive", box("Middle", {2, 0.02, 2}, {0, 0.01, 0}));
    run(p, "create_primitive", box("Edge", {2, 2, 2}, {5, 1, 0}));  // its middle on the right edge of the picture
    run(p, "create_primitive", box("Behind", {0.5, 0.5, 0.5}, {0, 2, 0}));
    run(p, "create_primitive", box("Beside", {1, 1, 1}, {40, 0, 0}));
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Bead"}, {"radius", 0.003}, {"location", {-2.013, 0, 1.017}}});
    run(p, "create_primitive", box("Pane", {3, 0.01, 3}, {0, -1, 0}));
    run(p, "set_material", {{"names", {"Pane"}}, {"material", "glass"}});
    const ops::CameraSight sight = ops::camera_sight(p.scene(), *p.scene().find_by_name("Cam"), 1.5f);

    const ops::SeenThing* middle = seen(sight, p.scene(), "Middle");  // through the glass
    CHECK(middle != nullptr);
    if (middle != nullptr) {
        CHECK(near(middle->share, 0.2f * 0.3f, 0.002f));
        CHECK(near(middle->box.left, 0.4f, 0.006f));
        CHECK(near(middle->box.right, 0.6f, 0.006f));
        CHECK(near(middle->box.top, 0.35f, 0.01f));
        CHECK(near(middle->inside, 1.0f, 1e-6f));
        CHECK(!middle->cut_left && !middle->cut_right && !middle->cut_top && !middle->cut_bottom);
    }
    const ops::SeenThing* edge = seen(sight, p.scene(), "Edge");
    CHECK(edge != nullptr);
    if (edge != nullptr) {
        CHECK(edge->cut_right && !edge->cut_left && !edge->cut_top && !edge->cut_bottom);
        CHECK(edge->inside > 0.4f && edge->inside < 0.65f);
    }
    CHECK(seen(sight, p.scene(), "Bead") != nullptr);  // smaller than the gap between two rays
    CHECK(missing(sight, p.scene(), "Behind"));
    CHECK(missing(sight, p.scene(), "Beside"));
    CHECK(!missing(sight, p.scene(), "Pane"));
    CHECK(sight.bare.empty());

    // A wall fills all but what stands before it: the bare part is the larger side of the picture.
    run(p, "create_primitive", box("Wall", {30, 0.1, 30}, {0, 5, 0}));
    const ops::CameraSight walled = ops::camera_sight(p.scene(), *p.scene().find_by_name("Cam"), 1.5f);
    CHECK(!walled.bare.empty());
    if (!walled.bare.empty()) {
        CHECK(walled.bare.front().object == p.scene().find_by_name("Wall")->id);
        CHECK(near(walled.bare.front().share, 0.4f, 0.03f));
    }
}

void test_light_faults() {
    const auto of = [](const std::vector<std::vector<std::uint8_t>>& colors) {
        std::vector<std::uint8_t> rgb;
        for (int i = 0; i < 1000; ++i) {
            const auto& c = colors[static_cast<std::size_t>(i) % colors.size()];
            rgb.insert(rgb.end(), c.begin(), c.end());
        }
        return light_faults(rgb.data(), 1000);
    };
    CHECK(of({{40, 40, 40}, {220, 220, 220}, {120, 120, 130}}).empty());
    CHECK(of({{250, 250, 250}, {240, 240, 240}}).empty());  // a product before white: no color at all, so not one color
    CHECK(of({{30, 30, 30}, {40, 40, 45}, {250, 250, 250}}).front().rfind("dim", 0) == 0);
    CHECK(of({{90, 90, 90}, {100, 110, 100}}).front().rfind("flat", 0) == 0);
    CHECK(of({{200, 130, 60}, {180, 117, 54}, {100, 65, 30}, {250, 250, 250}}).front().rfind("one color", 0) == 0);
    CHECK(light_faults(nullptr, 0).empty());
}

std::string text_of(const json& list) {
    std::string all;
    for (const json& item : list) all += item.get<std::string>() + "\n";
    return all;
}

void test_once() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "shapeword_second_look";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    CommandProcessor p;
    p.set_export_directory(folder);
    add_camera(p);
    run(p, "create_primitive", box("Wall", {30, 0.1, 30}, {0, 5, 0}));
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Plant"}, {"radius", 1}, {"location", {-2, 0, 0}}});
    run(p, "create_primitive", {{"shape", "uv_sphere"}, {"name", "Head"}, {"radius", 1}, {"location", {2, 0, 0}}});  // of two parts
    run(p, "create_primitive", {{"shape", "cone"}, {"name", "Hat"}, {"radius", 1}, {"depth", 1}, {"location", {2, 0, 1.2}}});
    run(p, "set_parent", {{"names", {"Hat"}}, {"parent", "Head"}});
    run(p, "create_primitive", box("Lost", {1, 1, 1}, {0, 40, 0}));
    const json call = {{"purpose", "final"}, {"path", "final.png"}, {"width", 96}, {"height", 64}, {"samples", 4}};
    const std::size_t undo = p.undo_depth();

    const CommandResult first = run(p, "render_image", call);
    CHECK(!std::filesystem::exists(folder / "final.png"));
    CHECK(first.images.size() == 1);
    CHECK(first.data.value("saved", true) == false);
    CHECK(first.data.contains("second_look"));
    if (first.data.contains("second_look")) {
        const std::string found = text_of(first.data["second_look"]["found"]);
        CHECK(found.find("'Plant' (a ball)") != std::string::npos);
        CHECK(found.find("'Head'") == std::string::npos);
        CHECK(found.find("not in the picture at all: Lost") != std::string::npos);
        CHECK(found.find("is nothing but 'Wall'") != std::string::npos);
        CHECK(first.data["second_look"]["questions"].size() == 4);
        CHECK(first.data["second_look"]["in_picture"].get<std::string>().rfind("Wall ", 0) == 0);
    }
    CHECK(p.undo_depth() == undo);

    // The correction, and then the real one; after that no second look, also not for a change.
    run(p, "delete_objects", {{"names", {"Lost"}}});
    CHECK(!p.execute("render_image", call).ok);  // not without the list
    CHECK(!std::filesystem::exists(folder / "final.png"));
    json answered = call;
    answered["corrected"] = {"a box behind the wall: deleted"};
    const CommandResult second = run(p, "render_image", answered);
    CHECK(!second.data.contains("second_look"));
    CHECK(std::filesystem::exists(folder / "final.png"));
    json again = call;
    again["overwrite"] = true;
    run(p, "set_material", {{"names", {"Plant"}}, {"color", "#208040"}});
    CHECK(!run(p, "render_image", again).data.contains("second_look"));
    json review = again;
    review["purpose"] = "review";
    const CommandResult reviewed = run(p, "render_image", review);  // unless it is asked for
    CHECK(reviewed.data.contains("second_look"));
    CHECK(reviewed.data["next"].get<std::string>().find("purpose \"final\"") != std::string::npos);  // a review again would save nothing

    CHECK(!p.execute("render_image", again).ok);
    CHECK(run(p, "render_image", {{"purpose", "draft"}, {"width", 32}, {"height", 24}, {"samples", 1}}).ok);  // only the final one waits for it
    again["corrected"] = {"nothing"};
    run(p, "render_image", again);
    again.erase("corrected");
    CHECK(run(p, "render_image", again).ok);

    // Opened from a file it counts as looked at; another scene made in its place does not.
    run(p, "save_scene", {{"path", "room.shapeword"}});
    CommandProcessor q;
    q.set_export_directory(folder);
    run(q, "open_scene", {{"path", "room.shapeword"}});
    CHECK(!run(q, "render_image", again).data.contains("second_look"));
    run(q, "clear_scene", json::object());
    add_camera(q);
    run(q, "create_primitive", box("Wall", {30, 0.1, 30}, {0, 5, 0}));
    CHECK(run(q, "render_image", again).data.contains("second_look"));

    // Nothing is given a second look unasked, nor where nobody looks; an animation is, before its first frame.
    CommandProcessor r;
    r.set_export_directory(folder);
    add_camera(r);
    run(r, "create_primitive", box("Wall", {30, 0.1, 30}, {0, 5, 0}));
    json plain = again;
    plain.erase("purpose");
    CHECK(!run(r, "render_image", plain).data.contains("second_look"));
    r.set_rendering(CommandProcessor::Rendering::Unattended);
    CHECK(!run(r, "render_image", again).data.contains("second_look"));
    r.set_rendering(CommandProcessor::Rendering::Attended);
    json frames = {{"purpose", "final"}, {"path", "walk_####.png"}, {"width", 48}, {"height", 32}, {"samples", 2}, {"frame_start", 0}, {"frame_end", 2}};
    CHECK(run(r, "render_image", frames).data.contains("second_look"));
    CHECK(!std::filesystem::exists(folder / "walk_0000.png"));
    frames["corrected"] = {"nothing"};
    CHECK(!run(r, "render_image", frames).data.contains("second_look"));
    CHECK(std::filesystem::exists(folder / "walk_0002.png"));
    CHECK(!r.execute("render_image", {{"purpose", "best"}}).ok);
    std::filesystem::remove_all(folder);
}

// A thing on a backdrop or a room without a look: the second look says that there is one.
void test_look_missed() {
    const auto found = [](CommandProcessor& p) {
        const CommandResult r = run(p, "render_image", {{"purpose", "review"}, {"width", 60}, {"height", 40}, {"samples", 2}});
        return r.data.contains("second_look") ? text_of(r.data["second_look"]["found"]) : std::string("none");
    };
    json objects;
    objects["Backdrop"] = {{"make", {{"backdrop", 4}}}};
    objects["Vase"] = {{"make", {{"shape", "cylinder"}, {"radius", 0.2}, {"depth", 0.6}}}, {"on", "ground"}};
    objects["Softbox"] = {{"light", {{"type", "area"}, {"power", 30}}}, {"location", {-1, -1, 1}}, {"look_at", {0, 0, 0.3}}};
    objects["Cam"] = {{"camera", {{"lens", 85}, {"active", true}}}, {"frames", {"Vase"}}, {"location", {0, -3, 1}}};
    CommandProcessor p;
    run(p, "apply_scene", {{"objects", objects}, {"environment", {{"sun_strength", 0}}}, {"capture", false}});
    const std::string by_hand = found(p);
    CHECK(by_hand.find("\"look\": \"product\"") != std::string::npos && by_hand.find("'Softbox'") != std::string::npos);
    run(p, "apply_scene", {{"objects", {{"Softbox", nullptr}}}, {"environment", {{"look", "product"}, {"light_from", "left"}}}, {"capture", false}});
    CHECK(found(p).find("\"look\"") == std::string::npos);

    json walls;
    walls["Floor"] = {{"make", {{"shape", "box"}, {"dimensions", {5, 4, 0.1}}}}, {"location", {0, 0, -0.05}}};
    walls["Back"] = {{"make", {{"shape", "box"}, {"dimensions", {5, 0.1, 2.6}}}}, {"location", {0, 2.05, 1.3}}};
    walls["Cam"] = {{"camera", {{"lens", 24}, {"active", true}}}, {"location", {0, -4, 1.5}}, {"look_at", {0, 1.5, 1}}};
    CommandProcessor q;
    run(q, "apply_scene", {{"objects", walls}, {"environment", {{"sky", "sky"}, {"sun_direction", {-1, -0.5, 0.1}}}}, {"capture", false}});
    CHECK(found(q).find("\"look\": \"evening\"") != std::string::npos);
    run(q, "set_environment", {{"sun_direction", {-1, -0.5, 1}}});
    CHECK(found(q).find("\"look\": \"interior\"") != std::string::npos);
    run(q, "set_environment", {{"sun_strength", 0}});  // night
    CHECK(found(q).find("\"look\"") == std::string::npos);
    CommandProcessor field;  // neither
    add_camera(field);
    run(field, "create_primitive", box("Stone", {1, 1, 1}, {0, 0, 0}));
    CHECK(found(field).find("\"look\"") == std::string::npos);
}

// The final picture says when its main thing is cut off, and not when it is whole, a close-up or nothing in particular.
void test_cut_subject() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "shapeword_cut_subject";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const auto warned = [&](double height, double z) {
        CommandProcessor p;
        p.set_export_directory(folder);
        add_camera(p);
        run(p, "create_primitive", box("Jar", {2, 1, height}, {0, 0, z}));
        run(p, "render_image", {{"purpose", "review"}, {"width", 60}, {"height", 40}, {"samples", 1}});
        const CommandResult r = run(p, "render_image", {{"purpose", "final"}, {"corrected", {"nothing"}}, {"path", "cut.png"}, {"overwrite", true}, {"width", 60}, {"height", 40}, {"samples", 2}});
        for (const json& w : r.data.value("warnings", json::array())) {
            if (w.get<std::string>().rfind("'Jar', the main thing", 0) == 0) return w.get<std::string>();
        }
        return std::string();
    };
    CHECK(warned(4, 0).empty());
    CHECK(warned(5, 1.5).find("cut off by its top edge") != std::string::npos);
    CHECK(warned(5, -1.5).find("cut off by its bottom edge") != std::string::npos);
    CHECK(warned(12, 0).empty());
    std::filesystem::remove_all(folder);
}

// Copies keep out of the camera's way, some are placed where it sees them, and few in the picture are said.
void test_scattered_in_view() {
    const auto field = [](CommandProcessor& p, bool camera, const json& more) {
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Field"}, {"size", 60}});
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Post"}, {"dimensions", {0.6, 0.6, 5}}, {"location", {0, 80, 2.5}}});
        run(p, "create_primitive", {{"shape", "box"}, {"name", "Stone"}, {"dimensions", {0.6, 0.5, 0.4}}, {"location", {5, 80, 0.2}}});
        if (camera) run(p, "create_camera", {{"name", "Cam"}, {"location", {0, -8, 1.6}}, {"look_at", {0, 4, 1.2}}, {"lens", 28}, {"active", true}});
        json scatter = {{"scatter", "Post"}, {"over", "Field"}, {"count", 110}, {"seed", 3}, {"min_distance", 2}};
        run(p, "apply_scene", {{"objects", {{"Posts", {{"make", scatter}}}}}, {"capture", false}});
        scatter = {{"scatter", "Stone"}, {"over", "Field"}, {"count", 60}, {"seed", 5}};
        scatter.update(more);
        return run(p, "apply_scene", {{"objects", {{"Stones", {{"make", scatter}}}}}, {"capture", false}});
    };
    const auto places = [](const Scene& scene, const char* group) {
        std::vector<glm::vec3> out;
        for (const Object& o : scene.objects()) {
            if (o.scattered_from != 0 && o.parent == scene.find_by_name(group)->id) out.push_back(o.transform.translation);
        }
        return out;
    };
    CommandProcessor without, with, open, seeing;
    field(without, false, json::object());
    const CommandResult plain = field(with, true, json::object());
    field(open, true, {{"clear_view", false}});
    const CommandResult asked = field(seeing, true, {{"in_view", 12}});
    // The same places with and without a camera, but for those in its way.
    const std::vector<glm::vec3> all = places(without.scene(), "Posts"), kept = places(with.scene(), "Posts");
    CHECK(all.size() == 110 && kept.size() == 110);
    const auto both = std::count_if(kept.begin(), kept.end(), [&](const glm::vec3& at) {
        return std::any_of(all.begin(), all.end(), [&](const glm::vec3& other) { return glm::distance(at, other) < 1e-3f; });
    });
    std::printf("  %d of 110 posts stand where they do without a camera\n", static_cast<int>(both));
    CHECK(both >= 100);
    for (const glm::vec3& at : kept) CHECK(glm::distance(glm::vec2(at), glm::vec2(0, -8)) > 1.0f && !(at.y > -8.0f && at.y < -4.5f && std::abs(at.x) < 1.5f));
    // As many in view as asked for, and more than by chance.
    const int by_chance = plain.data["scattered"]["Stones"]["in_view"], in_view = asked.data["scattered"]["Stones"]["in_view"];
    std::printf("  stones in view: %d by chance, %d with 12 asked for\n", by_chance, in_view);
    CHECK(in_view >= 12 && in_view > by_chance);
    CHECK(asked.data["scattered"]["Stones"]["placed"] == 60);
    // The second look names a group of which hardly any show.
    const auto found = [](CommandProcessor& p) {
        const CommandResult r = run(p, "render_image", {{"purpose", "review"}, {"width", 300}, {"height", 200}, {"samples", 1}});
        return r.data["second_look"]["found"].dump();
    };
    CHECK(found(seeing).find("copies in 'Stones'") == std::string::npos);
    run(with, "set_transform", {{"name", "Cam"}, {"location", {0, 29, 1.6}}, {"rotation", {90, 0, 0}}});  // looks out of the field
    CHECK(found(with).find("of the 60 copies in 'Stones' can be seen") != std::string::npos);
    // Without a camera nothing can be in view: said, not refused.
    CommandProcessor blind;
    CHECK(field(blind, false, {{"in_view", 5}}).data.dump().find("no active camera") != std::string::npos);
}

// A camera changes only the places in its way: none when it is elsewhere or the call says so, and none in a saved scene.
void test_scatter_and_camera() {
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "shapeword_scatter_camera";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const auto camera = [](CommandProcessor& p, const json& at, const json& to) {
        run(p, "create_camera", {{"name", "Cam"}, {"location", at}, {"look_at", to}, {"lens", 28}, {"active", true}});
    };
    const auto posts = [](CommandProcessor& p, const json& more) {
        run(p, "create_primitive", {{"shape", "plane"}, {"name", "Field"}, {"size", 40}});
        run(p, "create_primitive", box("Post", {0.6, 0.6, 5}, {0, 80, 2.5}));
        json scatter = {{"source", "Post"}, {"target", "Field"}, {"group", "Posts"}, {"count", 120}, {"seed", 3}, {"min_distance", 1.5}};
        scatter.update(more);
        return run(p, "scatter_objects", scatter);
    };
    const auto places = [](const Scene& scene) {
        std::vector<glm::vec3> out;
        for (const Object& o : scene.objects()) {
            if (o.scattered_from != 0) out.push_back(o.transform.translation);
        }
        return out;
    };
    const auto in_the_way = [&](const Scene& scene) {  // within 2 m of the camera and before it
        int n = 0;
        for (const glm::vec3& at : places(scene)) n += glm::distance(glm::vec2(at), glm::vec2(0, -8)) < 2.0f && at.y > -8.0f ? 1 : 0;
        return n;
    };
    CommandProcessor none, away, inside, asked;
    posts(none, json::object());
    const std::vector<glm::vec3> all = places(none.scene());
    CHECK(all.size() == 120);
    CHECK(in_the_way(none.scene()) > 0);  // or the rest proves nothing
    camera(away, {0, -70, 2}, {0, -100, 2});
    CHECK(!posts(away, json::object()).data.contains("kept_clear_of_camera"));
    CHECK(places(away.scene()) == all);
    camera(inside, {0, -8, 1.6}, {0, 4, 1.2});
    CHECK(posts(inside, json::object()).data.value("kept_clear_of_camera", 0) > 0);
    CHECK(in_the_way(inside.scene()) == 0);
    camera(asked, {0, -8, 1.6}, {0, 4, 1.2});
    CHECK(!posts(asked, {{"clear_view", false}}).data.contains("kept_clear_of_camera"));
    CHECK(places(asked.scene()) == all);

    // Copies that stood in the way before there was a camera stay there, also in a file.
    camera(none, {0, -8, 1.6}, {0, 4, 1.2});
    none.set_export_directory(folder);
    run(none, "save_scene", {{"path", "field.shapeword"}});
    CommandProcessor opened;
    opened.set_export_directory(folder);
    run(opened, "open_scene", {{"path", "field.shapeword"}});
    CHECK(places(opened.scene()) == all);
    std::filesystem::remove_all(folder);
}

// What fills almost nothing of the picture is named, unless it is small by nature and clearly in view.
void test_hardly_shows() {
    const auto found = [](CommandProcessor& p) {
        const CommandResult r = run(p, "render_image", {{"purpose", "review"}, {"width", 60}, {"height", 40}, {"samples", 1}});
        return text_of(r.data["second_look"]["found"]);
    };
    const auto says = [](const std::string& text, const char* part) {
        const bool there = text.find(part) != std::string::npos;
        if (!there) std::printf("    no \"%s\" in:\n%s", part, text.c_str());
        return there;
    };
    const auto quiet = [](const std::string& text, const char* name) {
        const bool named = text.find(name) != std::string::npos;
        if (named) std::printf("    '%s' is named in:\n%s", name, text.c_str());
        return !named;
    };
    CommandProcessor p;
    add_camera(p);
    run(p, "create_primitive", box("Sliver", {2, 0.17, 2}, {5.97, 0.085, 0}));  // 3 cm of it at the right edge
    run(p, "create_primitive", box("Barn", {4, 4, 4}, {-60, 400, 0}));        // large, and a dot from here
    run(p, "create_primitive", box("Screen", {1.5, 0.1, 1.5}, {-3, 0, 0}));
    run(p, "create_primitive", box("Chest", {1.4, 1, 1.4}, {-3.43, 2, 0}));   // all but a strip of it behind the screen
    run(p, "create_primitive", box("Wire", {0.004, 0.004, 4}, {1, 0, 0}));    // thin, and in plain view
    run(p, "create_primitive", box("Cup", {0.08, 0.08, 0.1}, {2, 0, 0}));     // small, and in plain view
    const std::string one = found(p);
    CHECK(says(one, "a sliver at its edge: 'Sliver' (right edge)"));
    CHECK(says(one, "too far away to make out: Barn"));
    CHECK(says(one, "almost hidden behind other things: Chest"));
    CHECK(quiet(one, "Wire"));
    CHECK(quiet(one, "Cup"));

    const auto field = [](CommandProcessor& q, const json& size, int count, double ground) {
        run(q, "create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", ground}});
        run(q, "create_primitive", box("Bit", size, {0, -80, 1}));
        run(q, "create_camera", {{"name", "Cam"}, {"location", {0, -9, 3}}, {"look_at", {0, 0, 0}}, {"lens", 36}, {"active", true}});
        run(q, "scatter_objects", {{"source", "Bit"}, {"target", "Ground"}, {"group", "Bits"}, {"count", count}, {"seed", 2}});
    };
    CommandProcessor few;  // a handful counts too
    field(few, {1, 1, 1}, 6, 10);
    const std::string shown = found(few);
    CHECK(quiet(shown, "'Bits'"));
    CHECK(quiet(shown, "at all"));  // what they were made from stands aside
    run(few, "set_transform", {{"name", "Cam"}, {"location", {0, 30, 1}}, {"rotation", {90, 0, 0}}});
    CHECK(says(found(few), "none of the 6 copies in 'Bits'"));
    CommandProcessor pebbles;
    field(pebbles, {0.04, 0.04, 0.03}, 200, 6);
    CHECK(quiet(found(pebbles), "'Bits'"));
}

}  // namespace

void run_second_look_tests() {
    test_scatter_and_camera();
    test_hardly_shows();
    test_scattered_in_view();
    test_sight();
    test_light_faults();
    test_once();
    test_look_missed();
    test_cut_subject();
}

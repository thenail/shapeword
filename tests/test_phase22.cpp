// Phase 22: ready-made furniture takes material presets, check_scene finds objects buried under
// uneven ground and cameras whose view is blocked, place_on names what an object was inside, and a
// render that runs out of time says how long it would need.

#include <cstdio>
#include <string>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/ops/scene_check.hpp"

using namespace shapeword;

namespace {

bool has_issue(const Scene& scene, const std::string& kind, const std::string& first_object) {
    for (const ops::SceneIssue& issue : ops::check_scene(scene).issues) {
        if (issue.kind != kind || issue.objects.empty()) continue;
        const Object* object = scene.find(issue.objects.front());
        if (object && object->name == first_object) return true;
    }
    return false;
}

void test_furniture_material() {
    test::context = "furniture material";
    CommandProcessor p;
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Oak table"}}).ok);
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Walnut table"}, {"material", "walnut"}, {"location", {3, 0, 0}}}).ok);
    const Material& oak = p.scene().find_by_name("Oak table")->material;
    const Material& walnut = p.scene().find_by_name("Walnut table")->material;
    CHECK(walnut.pattern == Pattern::Timber);
    CHECK(walnut.base_color.r < oak.base_color.r);  // walnut is darker

    // A sofa's cushions follow the frame, unless an accent color is given for them.
    CHECK(p.execute("create_furniture", {{"kind", "sofa"}, {"name", "Sofa"}, {"material", "leather"}, {"location", {0, 4, 0}}}).ok);
    const Material& frame = p.scene().find_by_name("Sofa")->material;
    const Material& cushions = p.scene().find_by_name("Sofa cushions")->material;
    CHECK(frame.roughness < 0.6f && cushions.roughness < 0.6f);
    CHECK(p.execute("create_furniture", {{"kind", "sofa"}, {"name", "Two-tone"}, {"material", "leather"}, {"accent_color", "#2050a0"}, {"location", {0, 8, 0}}}).ok);
    const Material& accent = p.scene().find_by_name("Two-tone cushions")->material;
    CHECK(accent.base_color.b > accent.base_color.r);

    // A tint goes with the preset; an unknown preset is refused.
    CHECK(p.execute("create_furniture", {{"kind", "floor_lamp"}, {"name", "Lamp"}, {"material", "brass"}, {"location", {4, 4, 0}}}).ok);
    CHECK(p.scene().find_by_name("Lamp")->material.metallic > 0.9f);
    CHECK(!p.execute("create_furniture", {{"kind", "table"}, {"material", "cheese"}}).ok);
}

void test_plaster_grain() {
    test::context = "plaster preset";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Wall"}, {"material", "plaster"}}).ok);
    const Material& m = p.scene().find_by_name("Wall")->material;
    CHECK(m.pattern == Pattern::Noise);
    // Hardly any difference in color, so it needs no repeat small enough to see as scales.
    CHECK(m.pattern_scale >= 1.0f);
    for (int c = 0; c < 3; ++c) CHECK(m.pattern_color[c] > 0.9f * m.base_color[c]);
}

void test_buried() {
    test::context = "buried";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 40}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ground"}, {"type", "subdivision"}, {"levels", 5}}).ok);
    CHECK(p.execute("add_modifier", {{"name", "Ground"}, {"type", "displace"}, {"strength", 1.2}, {"size", 8}, {"seed", 3}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Path"}, {"dimensions", {1.4, 30, 0.05}}, {"location", {0, 0, 0}}}).ok);
    CHECK(has_issue(p.scene(), "buried", "Path"));
    const CommandResult listed = p.execute("check_scene");
    CHECK(listed.ok && listed.data.dump().find("buried under 'Ground'") != std::string::npos);

    // Raised well above the ground it is not buried.
    CHECK(p.execute("set_transform", {{"name", "Path"}, {"location", {0, 0, 3}}}).ok);
    CHECK(!has_issue(p.scene(), "buried", "Path"));
}

void test_not_buried() {
    test::context = "not buried";
    CommandProcessor p;
    // A sink sunk into a worktop, its rim flush with the top: nothing lies above it.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Worktop"}, {"dimensions", {2, 0.6, 0.04}}, {"location", {0, 0, 0.9}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Sink"}, {"dimensions", {0.5, 0.4, 0.2}}, {"location", {0, 0, 0.82}}}).ok);
    // A light strip under a wall cabinet, touching its underside.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Cabinet"}, {"dimensions", {1, 0.35, 0.7}}, {"location", {0, 0, 1.85}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Strip"}, {"dimensions", {0.9, 0.03, 0.01}}, {"location", {0, 0, 1.495}}}).ok);
    // A table standing on a flat floor; a tree whose trunk reaches into its own crown.
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 10}}).ok);
    CHECK(p.execute("create_furniture", {{"kind", "table"}, {"name", "Table"}, {"location", {3, 0, 0}}}).ok);
    CHECK(p.execute("create_tree", {{"name", "Tree"}, {"location", {-3, 2, 0}}}).ok);
    for (const ops::SceneIssue& issue : ops::check_scene(p.scene()).issues) {
        CHECK(issue.kind != "buried");
        if (issue.kind == "buried") std::fprintf(stderr, "  %s\n", issue.message.c_str());
    }
}

void test_view_blocked() {
    test::context = "view blocked";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -8, 1.5}}, {"look_at", {0, 0, 1}}, {"active", true}}).ok);
    const Object& cam = *p.scene().find_by_name("Cam");
    CHECK(!ops::check_view(p.scene(), cam, 4.0f / 3.0f).has_value());

    // A big box right in front of the lens.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Crate"}, {"location", {0, -6.5, 1.5}}}).ok);
    const std::optional<ops::SceneIssue> blocked = ops::check_view(p.scene(), *p.scene().find_by_name("Cam"), 4.0f / 3.0f);
    CHECK(blocked.has_value() && blocked->kind == "view_blocked" && blocked->message.find("'Crate'") != std::string::npos);
    const CommandResult listed = p.execute("check_scene");
    CHECK(listed.ok && listed.data.dump().find("view_blocked") != std::string::npos);
    const CommandResult rendered = p.execute("render_image", {{"width", 32}, {"height", 24}, {"samples", 1}});
    CHECK(rendered.ok && rendered.data.contains("warnings") && rendered.data["warnings"].dump().find("'Crate'") != std::string::npos);

    // A product close up in front of a backdrop is what the camera is meant to see.
    CommandProcessor q;
    CHECK(q.execute("create_primitive", {{"shape", "box"}, {"name", "Backdrop"}, {"dimensions", {6, 0.1, 4}}, {"location", {0, 2, 2}}}).ok);
    CHECK(q.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Bottle"}, {"radius", 0.1}, {"depth", 0.5}, {"location", {0, 0, 0.25}}}).ok);
    CHECK(q.execute("create_camera", {{"name", "Cam"}, {"location", {0, -1.2, 0.4}}, {"look_at", {0, 0, 0.25}}, {"active", true}}).ok);
    CHECK(!ops::check_view(q.scene(), *q.scene().find_by_name("Cam"), 4.0f / 3.0f).has_value());
}

void test_crowded_view() {
    test::context = "crowded view";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Ground"}, {"size", 40}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cone"}, {"name", "Pine"}, {"radius", 0.8}, {"depth", 5}, {"location", {0, 0, 2.5}}}).ok);
    CHECK(p.execute("scatter_objects", {{"source", "Pine"}, {"target", "Ground"}, {"count", 200}, {"min_distance", 1.8}, {"hide_source", true}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -14, 1.6}}, {"look_at", {0, 0, 1.6}}, {"active", true}}).ok);
    const std::optional<ops::SceneIssue> blocked = ops::check_view(p.scene(), *p.scene().find_by_name("Cam"), 4.0f / 3.0f);
    CHECK(blocked.has_value());
    if (blocked) CHECK(blocked->message.find("stands among the copies") != std::string::npos || blocked->message.find("fills about") != std::string::npos);
}

void test_place_on_names() {
    test::context = "place_on names";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Plinth"}, {"dimensions", {1, 1, 1}}, {"location", {0, 0, 0.5}}}).ok);
    // The bottle reaches down into the plinth; dropping it onto the floor below moves it out.
    CHECK(p.execute("create_primitive", {{"shape", "cylinder"}, {"name", "Bottle"}, {"radius", 0.15}, {"depth", 0.6}, {"location", {0, 0, 1.2}}}).ok);
    const CommandResult placed = p.execute("place_on", {{"names", {"Bottle"}}});
    CHECK(placed.ok);
    const std::string text = placed.data.dump();
    if (text.find("inside") != std::string::npos) {
        CHECK(text.find("inside 'Plinth'") != std::string::npos);
        CHECK(text.find("inside ''") == std::string::npos);
    }
}

void test_out_of_time() {
    test::context = "out of time";
    CommandProcessor p;
    // A floor lit by one small lamp stays grainy, so every pixel wants all its samples.
    CHECK(p.execute("set_environment", {{"ambient", 0}, {"sun_strength", 0}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 10}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"location", {0, 0, 1}}}).ok);
    CHECK(p.execute("create_light", {{"type", "point"}, {"name", "Lamp"}, {"location", {1, -1, 3}}, {"power", 200}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, -6, 2}}, {"look_at", {0, 0, 0.5}}, {"active", true}}).ok);
    // A second of rendering does not fit 4096 samples: the warning says what it would need.
    const CommandResult r = p.execute("render_image", {{"width", 320}, {"height", 240}, {"samples", 4096}, {"max_seconds", 1}});
    CHECK(r.ok && r.data.contains("warnings"));
    if (r.ok && r.data.contains("warnings")) {
        const std::string w = r.data["warnings"][0].get<std::string>();
        CHECK(w.find("would take about") != std::string::npos);
        CHECK(w.find("max_seconds") != std::string::npos);
    }
}

}  // namespace

void run_phase22_tests() {
    test_furniture_material();
    test_plaster_grain();
    test_buried();
    test_not_buried();
    test_view_blocked();
    test_crowded_view();
    test_place_on_names();
    test_out_of_time();
}

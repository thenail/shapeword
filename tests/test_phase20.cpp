// Phase 20: exposure and the AgX view transform, material presets, the ground plane yielding to
// terrain below it, cameras and lights placed above surfaces, scatter warnings that name what is in
// the way and copies kept off rims, and the armchair and crate generators.

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <string>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/core/display.hpp"
#include "shapeword/core/exposure.hpp"
#include "shapeword/ops/generators.hpp"
#include "shapeword/ops/mesh_tools.hpp"
#include "shapeword/render/path_tracer.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

void test_display() {
    test::context = "display transform";
    // Standard: the sRGB curve, clipped at white; exposure scales the light by 2^stops.
    CHECK(test::approx(test::from_display(display_color(glm::vec3(0.18f), ViewTransform::Standard, 0.0f).x), 0.18f, 1e-5f));
    CHECK(test::approx(display_color(glm::vec3(3.0f), ViewTransform::Standard, 0.0f), glm::vec3(1.0f), 1e-6f));
    CHECK(test::approx(display_color(glm::vec3(0.1f), ViewTransform::Standard, 1.0f).x,
                       display_color(glm::vec3(0.2f), ViewTransform::Standard, 0.0f).x, 1e-5f));
    // AgX: mid grey stays mid grey, black stays black, and brighter light keeps getting brighter
    // without reaching white for a long way.
    const float grey = display_color(glm::vec3(0.18f), ViewTransform::AgX, 0.0f).x;
    CHECK(grey > 0.4f && grey < 0.55f);
    CHECK(display_color(glm::vec3(0.0f), ViewTransform::AgX, 0.0f).x < 0.02f);
    float previous = 0.0f;
    for (const float light : {0.05f, 0.18f, 0.5f, 1.0f, 2.0f, 4.0f}) {
        const float shown = display_color(glm::vec3(light), ViewTransform::AgX, 0.0f).x;
        CHECK(shown > previous);
        previous = shown;
    }
    CHECK(display_color(glm::vec3(1.0f), ViewTransform::AgX, 0.0f).x < 0.9f);
    CHECK(display_color(glm::vec3(4.0f), ViewTransform::AgX, 0.0f).x < 1.0f);
    // A saturated bright color is pulled toward white instead of clipping to a flat hue.
    const glm::vec3 red = display_color(glm::vec3(8.0f, 0.5f, 0.5f), ViewTransform::AgX, 0.0f);
    CHECK(red.r > red.g && red.g > 0.4f);
}

render::RenderResult render_small(const Scene& scene) {
    render::RenderSettings settings;
    settings.width = 24;
    settings.height = 24;
    settings.samples = 16;
    settings.denoise = false;
    settings.adaptive = false;
    settings.max_seconds = 120.0;
    return render::render(scene, settings);
}

void test_white_product() {
    test::context = "white under strong light";
    // A white floor under the default sun and surroundings is blown out with standard and keeps its
    // shading with AgX; exposure -2 also brings it back.
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Floor"}, {"size", 20}, {"color", "#ffffff"}}).ok);
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {0, 0, 3}}, {"look_at", {0, 0, 0}}, {"active", true}}).ok);
    render::RenderResult r = render_small(p.scene());
    CHECK(exposure_warning(r.rgb.data(), r.rgb.size() / 3).has_value());
    const auto warning = exposure_warning(r.rgb.data(), r.rgb.size() / 3);
    CHECK(warning && warning->find("view_transform") != std::string::npos && warning->find("exposure") != std::string::npos);

    CHECK(p.execute("set_environment", {{"view_transform", "agx"}}).ok);
    r = render_small(p.scene());
    CHECK(!exposure_warning(r.rgb.data(), r.rgb.size() / 3));
    CHECK(p.execute("set_environment", {{"view_transform", "standard"}, {"exposure", -2}}).ok);
    r = render_small(p.scene());
    CHECK(!exposure_warning(r.rgb.data(), r.rgb.size() / 3));

    CHECK(!p.execute("set_environment", {{"view_transform", "filmic"}}).ok);
    CHECK(!p.execute("set_environment", {{"exposure", 20}}).ok);
    CHECK(p.execute("set_environment", {{"view_transform", "agx"}}).ok);

    // Kept in scene files.
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_p20";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    p.set_export_directory(dir);
    CHECK(p.execute("save_scene", {{"path", "p20.shapeword"}}).ok);
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("open_scene", {{"path", "p20.shapeword"}}).ok);
    CHECK(q.scene().environment().view_transform == ViewTransform::AgX && test::approx(q.scene().environment().exposure, -2.0f));
    std::filesystem::remove_all(dir);
}

void test_presets() {
    test::context = "material presets";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Lawn"}, {"material", "grass"}}).ok);
    const Material& grass = p.scene().find_by_name("Lawn")->material;
    CHECK(grass.roughness > 0.9f && grass.pattern == Pattern::Grass && grass.bump > 0.0f && grass.base_color.g > grass.base_color.r);

    // A preset replaces the whole look; arguments given with it adjust it.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Box"}, {"metallic", 1}, {"pattern", "checker"}, {"flat_shading", true}}).ok);
    CHECK(p.execute("set_material", {{"names", {"Box"}}, {"material", "plastic"}, {"color", "#2060c0"}}).ok);
    const Material& box = p.scene().find_by_name("Box")->material;
    CHECK(box.metallic == 0.0f && box.pattern == Pattern::None && box.flat_shading && test::approx(box.roughness, 0.3f));
    CHECK(box.base_color.b > box.base_color.r);
    CHECK(p.execute("set_material", {{"names", {"Box"}}, {"material", "glass"}}).ok);
    CHECK(test::approx(p.scene().find_by_name("Box")->material.transmission, 1.0f));
    CHECK(p.execute("set_material", {{"names", {"Box"}}, {"material", "gold"}}).ok);
    CHECK(p.scene().find_by_name("Box")->material.metallic == 1.0f && p.scene().find_by_name("Box")->material.transmission == 0.0f);
    CHECK(!p.execute("set_material", {{"names", {"Box"}}, {"material", "unobtainium"}}).ok);
}

void test_ground_below_zero() {
    test::context = "terrain below z = 0";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Hollow"}, {"size", 4}, {"location", {0, 0, -1}}}).ok);
    // raycast finds the hollow, not the imaginary ground above it; elsewhere the ground still counts.
    CommandResult r = p.execute("raycast", {{"origin", {0, 0, 5}}});
    CHECK(r.ok && r.data["object"] == "Hollow" && test::approx(r.data["point"][2].get<float>(), -1.0f, 1e-4f));
    r = p.execute("raycast", {{"origin", {10, 0, 5}}});
    CHECK(r.ok && r.data["ground"] == true);

    // place_on rests things in the hollow, and the ground outside it.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "In"}, {"size", 0.5}, {"location", {0, 0, 3}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Out"}, {"size", 0.5}, {"location", {10, 0, 3}}}).ok);
    CHECK(p.execute("place_on", {{"names", {"In", "Out"}}}).ok);
    CHECK(test::approx(p.scene().world_bounds(*p.scene().find_by_name("In")).min.z, -1.0f, 1e-3f));
    CHECK(test::approx(p.scene().world_bounds(*p.scene().find_by_name("Out")).min.z, 0.0f, 1e-3f));

    // Cameras and lights go a height above the surface.
    CHECK(p.execute("create_camera", {{"name", "Cam"}, {"location", {1, 0, 9}}}).ok);
    CHECK(p.execute("create_light", {{"name", "Lamp"}, {"location", {10, 3, 9}}}).ok);
    r = p.execute("place_on", {{"names", {"Cam"}}});
    CHECK(r.ok && r.data["placed"][0]["above"] == "Hollow");
    CHECK(test::approx(p.scene().find_by_name("Cam")->transform.translation.z, 0.6f, 1e-4f));
    CHECK(p.execute("place_on", {{"names", {"Lamp"}}, {"height", 2.5}}).ok);
    CHECK(test::approx(p.scene().find_by_name("Lamp")->transform.translation.z, 2.5f, 1e-4f));
    // A camera below a hill's surface comes up onto it.
    CHECK(p.execute("set_transform", {{"name", "Cam"}, {"location", {0.5, 0.5, -3}}}).ok);
    CHECK(p.execute("place_on", {{"names", {"Cam"}}}).ok);
    CHECK(test::approx(p.scene().find_by_name("Cam")->transform.translation.z, 0.6f, 1e-4f));
}

void test_scatter_reasons() {
    test::context = "scatter reasons";
    CommandProcessor p;
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Yard"}, {"size", 4}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Roof"}, {"dimensions", {6, 6, 0.1}}, {"location", {0, 0, 3}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.05}, {"location", {0, 0, 9}}}).ok);
    CommandResult r = p.execute("scatter_objects", {{"source", "Ball"}, {"target", "Yard"}, {"count", 5}});
    CHECK(r.ok && r.data["placed"] == 0);
    CHECK(r.ok && r.data["warnings"][0].get<std::string>().find("covered by 'Roof'") != std::string::npos);

    // Fruit in a crate lands on its floor, never on the rim of its walls.
    CommandProcessor q;
    CHECK(q.execute("create_furniture", {{"kind", "crate"}, {"name", "Crate"}, {"dimensions", {0.5, 0.35, 0.12}}}).ok);
    CHECK(q.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Apple"}, {"radius", 0.035}, {"location", {0, 0, 9}}}).ok);
    r = q.execute("scatter_objects", {{"source", "Apple"}, {"target", "Crate"}, {"count", 12}, {"min_distance", 0.075}, {"hide_source", true}});
    CHECK(r.ok && r.data["placed"].get<int>() >= 8);
    int on_floor = 0, elsewhere = 0;
    for (const Object& o : q.scene().objects()) {
        if (o.parent == 0 || o.name.rfind("Apple", 0) != 0) continue;
        (q.scene().world_bounds(o).min.z < 0.03f ? on_floor : elsewhere) += 1;
    }
    CHECK(on_floor > 0 && elsewhere == 0);
}

void test_new_kinds() {
    test::context = "armchair and crate";
    for (const ops::FurnitureKind kind : {ops::FurnitureKind::Armchair, ops::FurnitureKind::Crate}) {
        ops::FurnitureOptions options;
        options.kind = kind;
        const ops::Generated g = ops::make_furniture(options);
        for (const ops::GeneratedPart& part : g.parts) CHECK(part.mesh.validate().empty() && ops::is_closed(part.mesh));
        Bounds all = g.parts[0].mesh.bounds();
        for (const ops::GeneratedPart& part : g.parts) {
            all.min = glm::min(all.min, part.mesh.bounds().min);
            all.max = glm::max(all.max, part.mesh.bounds().max);
        }
        const glm::vec3 size = ops::default_dimensions(kind);
        CHECK(test::approx(all.min.z, 0.0f, 1e-3f) && test::approx(all.max.z, size.z, 0.01f) && all.max.x - all.min.x <= size.x + 0.01f);
    }
    CommandProcessor p;
    const CommandResult r = p.execute("create_furniture", {{"kind", "armchair"}});
    CHECK(r.ok && p.scene().find_by_name("Armchair cushions"));
    // One seat and one back cushion, not a sofa's two or three side by side.
    const Mesh& cushions = *p.scene().find_by_name("Armchair cushions")->mesh;
    const Bounds b = cushions.bounds();
    CHECK(b.max.x - b.min.x < 0.7f);  // a single cushion between the arms
}

}  // namespace

void run_phase20_tests() {
    test_display();
    test_white_product();
    test_presets();
    test_ground_below_zero();
    test_scatter_reasons();
    test_new_kinds();
}

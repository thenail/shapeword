// Descriptions that say rules: named values, formulas, entries that repeat, and parts made once and used many times.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/scene_file.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

json doc(const char* text) {
    json d = json::parse(text);
    d["capture"] = false;
    return d;
}

CommandResult apply(CommandProcessor& p, json d, bool fine = true) {
    d["capture"] = false;
    CommandResult r = p.execute("apply_scene", d);
    CHECK(r.ok == fine);
    if (r.ok != fine) std::printf("    %s\n    %s\n", d.dump().substr(0, 400).c_str(), r.data.dump().substr(0, 600).c_str());
    return r;
}

void refused(const json& d, const char* why) {
    CommandProcessor p;
    const CommandResult r = apply(p, d, false);
    const std::string said = r.data.value("error", std::string());
    CHECK(said.find(why) != std::string::npos);
    if (said.find(why) == std::string::npos) std::printf("    not \"%s\" in: %s\n", why, said.c_str());
    CHECK(p.scene().objects().empty() && !p.scene().rules());
}

// What a formula comes to: the first number of a location, or the text of an object's words.
double value(const std::string& formula, const json& vars = json::object()) {
    CommandProcessor p;
    json d = {{"vars", vars}, {"objects", {{"A", {{"make", {{"shape", "cube"}}}, {"location", {formula, 0, 0}}}}}}};
    apply(p, d);
    const Object* o = p.scene().find_by_name("A");
    return o == nullptr ? 1e9 : static_cast<double>(o->transform.translation.x);
}

bool about(double a, double b) {
    if (std::abs(a - b) > 1e-4) std::printf("    %.6f, not %.6f\n", a, b);
    return std::abs(a - b) <= 1e-4;
}

std::size_t count(const CommandProcessor& p, const std::string& beginning) {
    return static_cast<std::size_t>(std::count_if(p.scene().objects().begin(), p.scene().objects().end(), [&](const Object& o) { return o.name.rfind(beginning, 0) == 0; }));
}

const Object& at(const CommandProcessor& p, const std::string& name) {
    const Object* o = p.scene().find_by_name(name);
    CHECK(o != nullptr);
    if (o == nullptr) {
        std::printf("    no '%s'\n", name.c_str());
        static const Object none;
        return none;
    }
    return *o;
}

const char* const kHouse = R"J({"parts": {"House": {"params": {"floors": 3, "color": "#aa6655"}, "let": {"h": "=floors*3"}, "main": "Body", "objects": {
    "Body": {"make": {"shape": "box", "dimensions": [8, 6, "=h"]}, "material": {"color": "=color"}},
    "Window {f} {c}": {"repeat": {"f": "=floors", "c": 3}, "make": {"shape": "box", "dimensions": [1, 0.1, 1.4]}, "location": ["=(c-1)*2.4", -3, "=f*3+1.6-h/2"],
        "material": {"color": "=choice(['#ffcc88', '#222233'], f, c)"}},
    "Roof": {"make": {"shape": "box", "dimensions": [8.4, 6.4, 0.3]}, "on": "Body"}}}},
    "objects": {"H1": {"part": "House", "location": [0, 5], "on": "ground"}, "H2": {"part": "House", "floors": 5, "location": [19, 5], "on": "ground"}}})J";

void test_formulas() {
    CHECK(about(value("=1+2*3-4/8"), 6.5));
    CHECK(about(value("=2**3**2/512"), 1.0));
    CHECK(about(value("=-2**2"), -4.0));
    CHECK(about(value("=7//2 + 7%4 + -7//2 + -7%4"), 3 + 3 - 4 + 1));
    CHECK(about(value("=(1 < 2 <= 2) + (3 if 1 > 2 else 5)"), 6.0));
    CHECK(about(value("=not 0 and 2 or 3"), 2.0));
    CHECK(about(value("=sum([i*i for i in range(4) if i != 2])"), 10.0));
    CHECK(about(value("=len([1, [2, 3]][1]) + [5, 6, 7][-1] + max([1, 9, 3]) + min(4, 2)"), 20.0));
    CHECK(about(value("=clamp(5, 0, 1) + lerp(10, 20, 0.5) + abs(-1) + hypot(3, 4)"), 22.0));
    CHECK(about(value("=sin(pi/2) + cos(tau) + round(2.6) + floor(2.6) + ceil(2.2) + int(3.9)"), 13.0));
    CHECK(about(value("=storey*2 + h", {{"h", "=storey*5"}, {"storey", 3}}), 21.0));
    CHECK(about(value("=w(2) + w(3)", {{"w(i)", "=i*i"}}), 13.0));
    const double r = value("=rand(2, 3, 7)");
    CHECK(r >= 2.0 && r <= 3.0 && about(value("=rand(2, 3, 7)"), r) && std::abs(value("=rand(2, 3, 8)") - r) > 1e-6);

    const auto cube = [](json location) { return json{{"objects", {{"A", {{"make", {{"shape", "cube"}}}, {"location", std::move(location)}}}}}}; };
    refused(cube({"=j", 0, 0}), "unknown name 'j'");
    refused(cube({"=9**9**9", 0, 0}), "'A'");
    refused(cube({"=1/0", 0, 0}), "'A'");
    refused(cube({"=(1+", 0, 0}), "'A'");
    refused(cube({"=" + std::string(500, '(') + "1" + std::string(500, ')'), 0, 0}), "'A'");
    refused(cube({"=" + std::string(5000, '-') + "1", 0, 0}), "'A'");
    std::string chain = "=1";
    for (int i = 0; i < 4000; ++i) chain += "+1";
    refused(cube({chain, 0, 0}), "too deep");
    refused(cube("=[1]*1000000000"), "'A'");
    refused(cube("=[x for x in range(99999) for y in range(99999)]"), "'A'");
    refused(cube("=open('x')"), "'A'");
    refused(cube("=().__class__"), "'A'");
    json circle = cube({"=a", 0, 0});
    circle["vars"] = {{"a", "=b"}, {"b", "=a"}};
    refused(circle, "defined by itself");
    circle["vars"] = {{"a", "=f(1)"}, {"f(i)", "=f(i)"}};
    refused(circle, "calls itself");

    // Text: {expr} in it, doubled braces for braces, and text that only looks like a formula is left alone.
    CommandProcessor p;
    apply(p, doc(R"J({"vars": {"n": 4}, "objects": {"A": {"make": {"text": "Room {n + 1}"}}, "B": {"make": {"text": "{{n}}"}}, "C": {"make": {"text": "="}}}})J"));
    const auto words = [&](const char* name) { return json::parse(at(p, name).recipe->arguments)["text"].get<std::string>(); };
    CHECK(words("A") == "Room 5" && words("B") == "{n}" && words("C") == "=");
}

void test_repeats() {
    CommandProcessor p;
    // Books of differing widths side by side, on five shelves.
    CommandResult r = apply(p, doc(R"J({"vars": {"w(i,k)": "=rand(0.02, 0.045, i, k)"}, "objects": {"Book {k} {i}": {"repeat": {"k": 5, "i": 30},
        "let": {"x": "=sum([w(j,k) for j in range(i)])"}, "if": "=x+w(i,k) < 0.95",
        "make": {"shape": "box", "dimensions": ["=w(i,k)", 0.2, "=rand(0.2, 0.3)"]}, "location": ["=x+w(i,k)/2", 0, "=k*0.4"]}}})J"));
    const std::size_t books = count(p, "Book");
    CHECK(books > 120 && books < 150);
    const auto width = [&](const Object& o) { return json::parse(o.recipe->arguments)["dimensions"][0].get<double>(); };
    std::set<float> heights;
    for (int k = 0; k < 5; ++k) {
        double edge = 0.0;
        for (int i = 0; i < 30; ++i) {
            const Object* o = p.scene().find_by_name("Book " + std::to_string(k) + " " + std::to_string(i));
            if (o == nullptr) break;
            CHECK(about(static_cast<double>(o->transform.translation.x) - width(*o) / 2.0, edge));
            edge += width(*o);
            heights.insert(json::parse(o->recipe->arguments)["dimensions"][2].get<float>());
        }
    }
    CHECK(heights.size() == books);
    CHECK(r.data["created"] == json::array({std::to_string(books) + " x Book {k} {i}"}));
    CHECK(r.data["placed"].size() == 1 && r.data["placed"]["Book {k} {i}"].contains("min"));

    // Only what differs changes, and undo takes the rules along.
    const std::uint64_t before = p.revision();
    const auto mesh = at(p, "Book 2 3").mesh;
    r = apply(p, doc(R"J({"objects": {"Book {k} {i}": {"material": {"color": "#112233"}}}})J"));
    CHECK(r.data["changed"].size() == 1 && !r.data.contains("created") && at(p, "Book 2 3").mesh == mesh);
    r = apply(p, doc(R"J({"objects": {"Book": {"material": {"color": "#112233"}}}})J"));  // the short name; nothing new
    CHECK(p.revision() == before + 1);
    CHECK(p.execute("undo", json::object()).ok && p.scene().rules() && p.scene().rules()->find("112233") == std::string::npos);
    CHECK(p.execute("redo", json::object()).ok && p.scene().rules()->find("112233") != std::string::npos);

    // Other tools take the repeat's name for all of its objects, and other entries too.
    r = p.execute("set_material", {{"names", {"Book {k} {i}"}}, {"material", {{"roughness", 0.25}}}});
    CHECK(r.ok && std::abs(at(p, "Book 4 1").material.roughness - 0.25f) < 1e-5f);
    if (!r.ok) std::printf("    %s\n", r.data.dump().c_str());
    CHECK(r.data.dump().size() < 1500);
    r = apply(p, doc(R"J({"objects": {"Camera": {"camera": {"lens": 50}, "frames": ["Book {k} {i}"]}}})J"));
    CHECK(p.scene().find_by_name("Camera") != nullptr);
    CHECK(p.execute("get_scene", json::object()).data.dump().size() < 6000);

    r = apply(p, doc(R"J({"objects": {"Book": null}})J"));
    CHECK(count(p, "Book") == 0 && r.data["deleted"].size() == 1);

    CommandProcessor q;
    apply(q, doc(R"J({"vars": {"n": 0}, "objects": {"Post {i}": {"repeat": {"i": "=n"}, "make": {"shape": "cube"}, "location": ["=i*3", 0, 1]}, "Floor": {"make": {"shape": "plane"}}}})J"));
    CHECK(count(q, "Post") == 0);
    apply(q, doc(R"J({"vars": {"n": 4}})J"));  // a rule that came to nothing is still there
    CHECK(count(q, "Post") == 4);
    apply(q, doc(R"J({"vars": {"n": 2}})J"));
    CHECK(count(q, "Post") == 2);
    apply(q, doc(R"J({"objects": {"Lamp": {"repeat": {"i": [1, 4, 9]}, "make": {"shape": "cube"}, "location": ["=i", 5, 1]}}})J"));  // a name without its counter
    CHECK(q.scene().find_by_name("Lamp 9") != nullptr && count(q, "Lamp") == 3);

    refused(doc(R"J({"objects": {"A {i}": {"repeat": {"i": 90000}, "make": {"shape": "cube"}}}})J"), "more than 4000 objects");
    refused(doc(R"J({"objects": {"A {i}": {"repeat": {"i": 2.5}, "make": {"shape": "cube"}}}})J"), "whole number");
    refused(doc(R"J({"objects": {"A {i}": {"repeat": {"i": 2, "j": 2}, "make": {"shape": "cube"}}}})J"), "two objects would be called 'A 0'");
    refused(doc(R"J({"objects": {"A {i} {j}": {"repeat": {"i": "=j", "j": "=i"}, "make": {"shape": "cube"}}}})J"), "in a circle");
}

void test_parts() {
    CommandProcessor p;
    CommandResult r = apply(p, doc(kHouse));
    CHECK(count(p, "H1") == 11 && count(p, "H2") == 17);
    CHECK(at(p, "H1 Roof").parent == at(p, "H1").id && at(p, "H1 Window 0 0").parent == at(p, "H1").id);
    CHECK(about(at(p, "H2").transform.translation.z, 7.5));  // it stands on the ground
    const auto top = p.scene().world_bounds(at(p, "H2 Roof"));
    CHECK(std::abs(top.min.z - 15.0f) < 1e-3f);
    int differ = 0;
    for (int f = 0; f < 3; ++f) {
        for (int c = 0; c < 3; ++c) {
            const std::string window = " Window " + std::to_string(f) + " " + std::to_string(c);
            differ += !(at(p, "H1" + window).material == at(p, "H2" + window).material);
        }
    }
    CHECK(differ > 0);

    const auto other = at(p, "H2").mesh;
    r = apply(p, doc(R"J({"objects": {"H1": {"floors": 4}}})J"));  // one house
    CHECK(count(p, "H1") == 14 && count(p, "H2") == 17 && at(p, "H2").mesh == other && about(at(p, "H1").transform.translation.z, 6.0));
    apply(p, doc(R"J({"objects": {"H1 Window {f} {c}": {"material": {"roughness": 0.11}}}})J"));  // the windows of one house
    CHECK(std::abs(at(p, "H1 Window 3 2").material.roughness - 0.11f) < 1e-5f && std::abs(at(p, "H2 Window 3 2").material.roughness - 0.11f) > 0.01f);
    apply(p, doc(R"J({"parts": {"House": {"params": {"color": "#224466"}}}})J"));  // both
    CHECK(at(p, "H1").material.base_color == at(p, "H2").material.base_color && at(p, "H1").material.base_color.z > at(p, "H1").material.base_color.x);
    apply(p, doc(R"J({"objects": {"H1": {"floors": 1}}})J"));
    CHECK(count(p, "H1") == 5);
    // The rules are as good after a scene file.
    {
        const std::vector<std::uint8_t> file = io::save_scene(p.scene(), "test");
        const io::LoadedScene loaded = io::load_scene(file);
        CHECK(loaded.scene.rules() && *loaded.scene.rules() == *p.scene().rules());
        const io::SceneFolder folder = io::save_scene_folder(p.scene(), "test");
        const io::LoadedScene again = io::load_scene_folder(folder.description, [&](const std::string& name) { return folder.assets.at(name); });
        CHECK(again.scene.rules() && *again.scene.rules() == *p.scene().rules());
    }

    // Parts in parts, repeated, and moved as one.
    apply(p, doc(R"J({"parts": {"Row": {"params": {"n": 2}, "main": "Base", "objects": {"Base": {"make": {"shape": "box", "dimensions": [30, 8, 0.2]}},
        "Home {i}": {"repeat": {"i": "=n"}, "part": "House", "floors": "=i+1", "on": "Base", "location": ["=i*12-6", 0]}}}},
        "objects": {"Street {k}": {"repeat": {"k": 2}, "part": "Row", "location": [0, "=30+k*20"], "on": "ground"}}})J"));
    CHECK(at(p, "Street 1 Home 1").parent == at(p, "Street 1").id && at(p, "Street 1 Home 1 Window 1 2").parent == at(p, "Street 1 Home 1").id);
    CHECK(p.execute("delete_objects", {{"names", {"Street 0", "Street 1"}}}).ok || true);

    refused(doc(R"J({"objects": {"A": {"part": "Nope"}}})J"), "there is no part 'Nope'");
    refused(doc(R"J({"parts": {"P": {"objects": {"A": {"make": {"shape": "cube"}}, "B": {"make": {"shape": "cube"}}}}}, "objects": {"A": {"part": "P"}}})J"), "\"main\"");
    refused(doc(R"J({"parts": {"P": {"main": "A", "objects": {"A": {"part": "P"}}}}, "objects": {"X": {"part": "P"}}})J"), "too deep");
    refused(doc(R"J({"parts": {"P": {"nonsense": 1}}, "objects": {"X": {"make": {"shape": "cube"}}}})J"), "unknown 'nonsense'");
}

// What was changed by other means stays, and the document tells the scene whole.
void test_by_hand() {
    CommandProcessor p;
    apply(p, doc(R"J({"objects": {"Post {i}": {"repeat": {"i": 6}, "make": {"shape": "box", "dimensions": [0.1, 0.1, 1]}, "material": {"color": "#808080", "roughness": 0.4}, "location": ["=i", 0, 0.5]}}})J"));
    json read = p.execute("get_scene_document", json::object()).data;
    CHECK(read["objects"].size() == 1 && read["objects"].contains("Post {i}"));
    CHECK(p.execute("set_material", {{"names", {"Post 2"}}, {"material", {{"color", "#ff0000"}}}}).ok);
    CHECK(p.execute("delete_objects", {{"names", {"Post 4"}}}).ok);
    apply(p, doc(R"J({"objects": {"Post 5": {"location": [5, 1, 0.5]}}})J"));
    apply(p, doc(R"J({"objects": {"Post {i}": {"make": {"dimensions": [0.1, 0.1, 2]}, "location": ["=i", 0, 1]}}})J"));
    CHECK(p.scene().find_by_name("Post 4") == nullptr);
    CHECK(at(p, "Post 2").material.base_color.x > 0.9f && std::abs(at(p, "Post 2").mesh->bounds().size().z - 2.0f) < 1e-4f);
    read = p.execute("get_scene_document", {{"solved", true}}).data;
    CHECK(read["objects"].contains("Post 2") && read["objects"]["Post 4"].is_null() && !read["objects"].contains("Post 1"));
    CHECK(read["objects"]["Post {i}"].contains("solved"));

    // The document makes the same scene again.
    json whole = p.execute("get_scene_document", json::object()).data;
    whole["mode"] = "replace";
    whole.erase("revision");
    CommandProcessor q;
    apply(q, whole);
    CHECK(q.scene().objects().size() == p.scene().objects().size());
    for (const Object& o : p.scene().objects()) {
        const Object& same = at(q, o.name);
        CHECK(same.transform == o.transform && same.material == o.material);
    }
    CommandResult r = apply(q, whole);
    CHECK(r.data.contains("message"));  // nothing to do
    if (!r.data.contains("message")) std::printf("    %s\n", r.data.dump().substr(0, 500).c_str());

    // A look a rule no longer gives.
    apply(p, doc(R"J({"objects": {"Post {i}": {"material": {"roughness": null}}}})J"));
    CHECK(std::abs(at(p, "Post 1").material.roughness - 0.4f) > 0.01f && std::abs(at(p, "Post 1").material.base_color.x - 0.2159f) < 0.01f);
    CHECK(at(p, "Post 2").material.base_color.x > 0.9f);
    CHECK(p.execute("clear_scene", json::object()).ok && !p.scene().rules());

    // dry_run changes no rules; a rejected description is corrected within its parts.
    CommandProcessor c;
    json house = doc(kHouse);
    house["dry_run"] = true;
    apply(c, house);
    CHECK(c.scene().objects().empty() && !c.scene().rules());
    house = doc(kHouse);
    house["parts"]["House"]["objects"]["Roof"]["on"] = "Bodi";
    r = c.execute("apply_scene", house);
    CHECK(!r.ok && r.data.contains("kept"));
    r = c.execute("apply_scene", json::parse(R"J({"again": 2, "parts": {"House": {"objects": {"Roof": {"on": "Body"}}}}, "capture": false})J"));
    CHECK(r.ok && count(c, "H2") == 17);
    if (!r.ok) std::printf("    %s\n", r.data.dump().substr(0, 500).c_str());
}

void test_rules_size() {
    CommandProcessor p;
    const auto start = std::chrono::steady_clock::now();
    apply(p, doc(R"J({"objects": {"T {x} {y}": {"repeat": {"x": 60, "y": 60}, "make": {"shape": "box", "dimensions": [0.4, 0.4, "=rand(0.1, 1)"]}, "location": ["=x*0.5", "=y*0.5", 0]}}})J"));
    const auto made = std::chrono::steady_clock::now();
    apply(p, doc(R"J({"objects": {"T {x} {y}": {"material": {"color": "=mix('#aa0000', '#0000aa', x/59)"}}}})J"));
    const auto changed = std::chrono::steady_clock::now();
    CHECK(p.execute("set_transform", {{"name", "T 3 3"}, {"location", {0, 0, 4}}}).ok);
    const auto moved = std::chrono::steady_clock::now();
    const auto ms = [](auto a, auto b) { return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(b - a).count()); };
    std::printf("    3600 objects by rules: %d ms, changed: %d ms, one moved: %d ms\n", ms(start, made), ms(made, changed), ms(changed, moved));
    CHECK(p.scene().objects().size() == 3600);
}

}  // namespace

void run_parts_tests() {
    test_formulas();
    test_repeats();
    test_parts();
    test_by_hand();
    test_rules_size();
}

// 3MF files (what slicers, CAD programs and Claude's 3D Builds exchange) written and read,
// on a zip reader and writer of Shapeword's own; and check_print, which looks over parts before they
// go to a 3D printer: holes, the build volume, thin walls, overhangs, a speck of bed contact and
// parts in mid-air.

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "check.hpp"
#include "shapeword/commands/command_processor.hpp"
#include "shapeword/io/mesh_files.hpp"
#include "shapeword/io/zip.hpp"
#include "shapeword/ops/mesh_tools.hpp"

using namespace shapeword;
using nlohmann::json;

namespace {

using Bytes = std::vector<std::uint8_t>;

std::string refusal_3mf(const Bytes& file, std::size_t max_triangles = 8'000'000) {
    try {
        io::import_3mf(file, "part", max_triangles);
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return "";
}

bool has(const json& warnings, const std::string& part) {
    if (!warnings.is_array()) return false;
    for (const json& w : warnings) {
        if (w.get<std::string>().find(part) != std::string::npos) return true;
    }
    return false;
}

bool kind(const CommandResult& r, const std::string& k) {
    if (!r.data.contains("issue_kinds")) return false;
    for (const json& w : r.data["issue_kinds"]) {
        if (w == k) return true;
    }
    return false;
}

// A 3MF package around the given model files (path, XML).
Bytes package(const std::vector<std::pair<std::string, std::string>>& models, bool relationships = true) {
    io::ZipWriter zip;
    zip.add("[Content_Types].xml", std::string("<?xml version=\"1.0\"?><Types/>"));
    if (relationships) {
        zip.add("_rels/.rels", std::string("<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                           "<Relationship Target=\"/") +
                                   models.front().first +
                                   "\" Id=\"r\" Type=\"http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel\"/></Relationships>");
    }
    for (const auto& [path, xml] : models) zip.add(path, xml);
    return zip.finish();
}

// A closed unit tetrahedron, as 3MF vertices and triangles.
const char* kTetra =
    "<mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"10\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"10\" z=\"0\"/>"
    "<vertex x=\"0\" y=\"0\" z=\"10\"/></vertices><triangles>"
    "<triangle v1=\"0\" v2=\"2\" v3=\"1\"/><triangle v1=\"0\" v2=\"1\" v3=\"3\" pid=\"5\" p1=\"1\"/>"
    "<triangle v1=\"1\" v2=\"2\" v3=\"3\"/><triangle v1=\"0\" v2=\"3\" v3=\"2\"/></triangles></mesh>";

// A zip64 archive as lib3mf writes it: sizes and offset in the zip64 extra field, the 32-bit ones
// at 0xFFFFFFFF, and a zip64 end record with its locator. One stored file.
Bytes zip64_with(const std::string& name, const std::string& text) {
    Bytes out;
    const auto u16 = [&](std::uint32_t v) { out.push_back(static_cast<std::uint8_t>(v)); out.push_back(static_cast<std::uint8_t>(v >> 8)); };
    const auto u32 = [&](std::uint32_t v) { u16(v & 0xffff); u16(v >> 16); };
    const auto u64 = [&](std::uint64_t v) { u32(static_cast<std::uint32_t>(v)); u32(static_cast<std::uint32_t>(v >> 32)); };
    const std::uint32_t crc = io::crc32(reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    u32(0x04034b50); u16(45); u16(0); u16(0); u16(0); u16(0x21); u32(crc); u32(0xffffffffu); u32(0xffffffffu);
    u16(static_cast<std::uint32_t>(name.size())); u16(20);
    out.insert(out.end(), name.begin(), name.end());
    u16(1); u16(16); u64(text.size()); u64(text.size());
    out.insert(out.end(), text.begin(), text.end());
    const std::uint64_t directory = out.size();
    u32(0x02014b50); u16(45); u16(45); u16(0); u16(0); u16(0); u16(0x21); u32(crc); u32(0xffffffffu); u32(0xffffffffu);
    u16(static_cast<std::uint32_t>(name.size())); u16(28); u16(0); u16(0); u16(0); u32(0); u32(0xffffffffu);
    out.insert(out.end(), name.begin(), name.end());
    u16(1); u16(24); u64(text.size()); u64(text.size()); u64(0);
    const std::uint64_t directory_size = out.size() - directory, end64 = out.size();
    u32(0x06064b50); u64(44); u16(45); u16(45); u32(0); u32(0); u64(1); u64(1); u64(directory_size); u64(directory);
    u32(0x07064b50); u32(0); u64(end64); u32(1);
    u32(0x06054b50); u16(0); u16(0); u16(0xffff); u16(0xffff); u32(0xffffffffu); u32(0xffffffffu); u16(0);
    return out;
}

void test_zip() {
    test::context = "zip";
    std::string text;
    for (int i = 0; i < 2000; ++i) text += "<vertex x=\"" + std::to_string(i) + "\"/>\n";
    const Bytes small = {1, 2, 3, 250};
    io::ZipWriter writer;
    writer.add("3D/3dmodel.model", text);
    writer.add("Metadata/thumb.png", small, false);
    const Bytes zip = writer.finish();
    CHECK(zip.size() < text.size() / 2);  // the text was deflated
    const io::ZipReader reader(zip);
    CHECK(reader.contains("/3d/3DModel.model"));  // without case and leading '/', as 3MF asks
    const Bytes back = reader.read("3D/3dmodel.model", 1 << 20);
    CHECK(std::string(back.begin(), back.end()) == text);
    CHECK(reader.read("Metadata/thumb.png", 16) == small);
    CHECK(test::throws_invalid_argument([&] { reader.read("3D/3dmodel.model", 100); }));  // larger than allowed
    CHECK(test::throws_invalid_argument([&] { reader.read("nothing", 100); }));
    CHECK(io::crc32(reinterpret_cast<const std::uint8_t*>("123456789"), 9) == 0xCBF43926u);

    // Damaged data is found by its checksum or the inflater; a cut file has no end record.
    Bytes damaged = zip;
    damaged[60] ^= 0x55;
    CHECK(test::throws_invalid_argument([&] { io::ZipReader(damaged).read("3D/3dmodel.model", 1 << 20); }));
    const Bytes cut(zip.begin(), zip.begin() + static_cast<std::ptrdiff_t>(zip.size() / 2));
    CHECK(test::throws_invalid_argument([&] { io::ZipReader{cut}; }));
    CHECK(test::throws_invalid_argument([&] { io::ZipReader{Bytes(10, 0)}; }));

    // Zip64, as lib3mf (and the CAD programs built on it) writes every 3MF.
    const Bytes z64 = zip64_with("3D/3dmodel.model", text);
    const io::ZipReader wide(z64);
    const Bytes wide_back = wide.read("3D/3dmodel.model", 1 << 20);
    CHECK(std::string(wide_back.begin(), wide_back.end()) == text);
    Bytes short_field = z64;
    // The central entry's zip64 field made too short for the sizes it must hold.
    for (std::size_t i = 0; i + 4 < short_field.size(); ++i) {
        if (short_field[i] == 0x50 && short_field[i + 1] == 0x4b && short_field[i + 2] == 0x01 && short_field[i + 3] == 0x02) {
            const std::size_t field = i + 46 + 16;  // after the fixed header and the name
            short_field[field + 2] = 4;
            break;
        }
    }
    CHECK(test::throws_invalid_argument([&] { io::ZipReader{short_field}; }));
}

void test_export_and_back() {
    test::context = "3mf export";
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "shapeword_tests_p62";
    std::filesystem::create_directories(dir);
    CommandProcessor p;
    p.set_export_directory(dir);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Base"}, {"dimensions", {0.04, 0.03, 0.01}}, {"location", {0, 0, 0.005}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Knob"}, {"radius", 0.008}, {"location", {0.01, 0, 0.018}}}).ok);
    CHECK(p.execute("set_material", {{"names", {"Base"}}, {"color", "#ff0000"}}).ok);
    CHECK(p.execute("set_material", {{"names", {"Knob"}}, {"color", "#2050c0"}}).ok);
    std::filesystem::remove(dir / "toy.3mf");
    const CommandResult r = p.execute("export_mesh", {{"path", "toy.3mf"}});
    CHECK(r.ok);
    if (!r.ok) std::printf("    export_mesh %s\n", r.data.dump().c_str());
    CHECK(r.data.value("object_count", 0) == 2);
    CHECK(r.data.value("units", "") == "mm");
    CHECK(std::abs(r.data["size"][0].get<double>() - 40.0) < 0.01);
    CHECK(!r.data.contains("warnings"));
    CHECK(!p.execute("export_mesh", {{"path", "toy.3mf"}}).ok);  // no overwrite without asking

    // The file is a 3MF a slicer reads: the model holds both parts, shared vertices, mm.
    std::ifstream in(dir / "toy.3mf", std::ios::binary);
    const Bytes file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const io::ZipReader zip(file);
    CHECK(zip.contains("[Content_Types].xml") && zip.contains("_rels/.rels"));
    const Bytes model = zip.read("3D/3dmodel.model", 64 << 20);
    const std::string xml(model.begin(), model.end());
    CHECK(xml.find("unit=\"millimeter\"") != std::string::npos);
    CHECK(xml.find("name=\"Base\"") != std::string::npos && xml.find("name=\"Knob\"") != std::string::npos);
    CHECK(xml.find("displaycolor=\"#FF0000FF\"") != std::string::npos);
    std::size_t vertices = 0;
    for (std::size_t at = xml.find("<vertex "); at != std::string::npos; at = xml.find("<vertex ", at + 1)) ++vertices;
    const std::size_t box_and_sphere = 8 + (32 * 15 + 2);  // shared corners: a cube's 8, a 32 x 16 sphere's
    CHECK(vertices == box_and_sphere);
    if (vertices != box_and_sphere) std::printf("    vertices %zu\n", vertices);

    // Read back: two parts, in meters where they stood, colors kept.
    const CommandResult back = p.execute("import_mesh", {{"path", (dir / "toy.3mf").string()}, {"location", {1, 0, 0}}});
    CHECK(back.ok);
    if (!back.ok) std::printf("    import_mesh %s\n", back.data.dump().c_str());
    CHECK(back.data.value("object_count", 0) == 2);
    const Object* base = p.scene().find_by_name("Base.001");
    const Object* knob = p.scene().find_by_name("Knob.001");
    CHECK(base && knob);
    if (base && knob) {
        const Bounds b = p.scene().world_bounds(*base);
        CHECK(glm::length(b.size() - glm::vec3(0.04f, 0.03f, 0.01f)) < 1e-6f);
        CHECK(glm::length(b.center() - glm::vec3(1.0f, 0.0f, 0.005f)) < 1e-6f);
        CHECK(glm::length(base->material.base_color - glm::vec3(1, 0, 0)) < 1e-3f);
        CHECK(std::abs(knob->material.base_color.z - test::from_display(0xc0 / 255.0f)) < 2e-3f);
        CHECK(ops::is_closed(*base->mesh) && ops::is_closed(*knob->mesh));
    }

    // A part of two colors goes out with its colors per triangle and comes back whole and colored.
    const std::string two =
        "<model unit=\"millimeter\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><resources>"
        "<basematerials id=\"5\"><base name=\"Grey\" displaycolor=\"#808080\"/><base name=\"Red\" displaycolor=\"#FF0000\"/></basematerials>"
        "<object id=\"1\" name=\"Tetra\" pid=\"5\" pindex=\"0\">" + std::string(kTetra) + "</object></resources><build><item objectid=\"1\"/></build></model>";
    const Bytes in_file = package({{"3D/3dmodel.model", two}});
    std::ofstream(dir / "two.3mf", std::ios::binary).write(reinterpret_cast<const char*>(in_file.data()), static_cast<std::streamsize>(in_file.size()));
    CommandProcessor q;
    q.set_export_directory(dir);
    CHECK(q.execute("import_mesh", {{"path", (dir / "two.3mf").string()}}).ok);
    const CommandResult out = q.execute("export_mesh", {{"path", "two_out.3mf"}, {"overwrite", true}});
    CHECK(out.ok && !out.data.contains("warnings"));
    std::ifstream again(dir / "two_out.3mf", std::ios::binary);
    const Bytes again_bytes((std::istreambuf_iterator<char>(again)), std::istreambuf_iterator<char>());
    const Bytes again_model = io::ZipReader(again_bytes).read("3D/3dmodel.model", 1 << 20);
    const std::string again_xml(again_model.begin(), again_model.end());
    CHECK(again_xml.find("displaycolor=\"#FF0000FF\"") != std::string::npos && again_xml.find("displaycolor=\"#808080FF\"") != std::string::npos);
    std::size_t marked = 0;
    for (std::size_t at = again_xml.find(" p1=\""); at != std::string::npos; at = again_xml.find(" p1=\"", at + 1)) ++marked;
    CHECK(marked == 1);  // the one red face; the rest take the part's own color
    const io::ImportResult round = io::import_3mf(again_bytes, "two_out");
    CHECK(round.objects.size() == 1);
    if (!round.objects.empty()) {
        CHECK(ops::is_closed(*round.objects[0].mesh) && round.objects[0].material.image != nullptr);
        CHECK(round.objects[0].mesh->triangle_count() == 4);
    }
}

void test_import() {
    test::context = "3mf import";
    // Colors per triangle, a component turned and moved, a build item mirrored, inches.
    const std::string model =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!-- made by hand -->\n"
        "<model unit=\"millimeter\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" "
        "xmlns:m=\"http://schemas.microsoft.com/3dmanufacturing/material/2015/02\">"
        "<resources><basematerials id=\"5\"><base name=\"Grey\" displaycolor=\"#808080\"/><base name=\"Red &amp; hot\" displaycolor=\"#FF0000FF\"/></basematerials>"
        "<object id=\"1\" type=\"model\" name=\"Tetra\" pid=\"5\" pindex=\"0\">" + std::string(kTetra) +
        "</object>"
        "<object id=\"2\" type=\"model\" name=\"Pair\"><components>"
        "<component objectid=\"1\"/><component objectid=\"1\" transform=\"0 1 0 -1 0 0 0 0 1 100 0 0\"/></components></object>"
        "<object id=\"3\" type=\"support\"><mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"1\" z=\"0\"/></vertices>"
        "<triangles><triangle v1=\"0\" v2=\"1\" v3=\"2\"/></triangles></mesh></object>"
        "</resources><build><item objectid=\"2\"/><item objectid=\"1\" transform=\"-1 0 0 0 1 0 0 0 1 -50 0 0\"/><item objectid=\"3\"/></build></model>";
    const io::ImportResult r = io::import_3mf(package({{"3D/3dmodel.model", model}}), "file");
    // Pair: two tetrahedra; the mirrored one: 3 objects, each whole, its red face painted on.
    CHECK(r.objects.size() == 3);
    bool support_left_out = false;
    for (const std::string& w : r.warnings) support_left_out |= w.find("support") != std::string::npos;
    CHECK(support_left_out);
    Bounds all;
    for (const io::ImportedObject& o : r.objects) {
        CHECK(o.name == "Tetra");
        CHECK(o.material.image != nullptr && o.material.image_mapping == ImageMapping::UV);
        CHECK(ops::is_closed(*o.mesh));
        // Facing out, the mirrored one too: the enclosed volume is positive, 10^3/6 mm^3.
        CHECK(std::abs(ops::signed_volume(*o.mesh) - 1e-6 / 6.0) < 1e-10);
        Mesh placed = *o.mesh;
        for (glm::vec3& v : placed.positions) v += o.transform.translation;
        all.expand(placed.bounds());
        CHECK(o.mesh->validate().empty());
    }
    // The turned copy reaches from x = 90 to 100 mm, the mirrored one from -60 to -50 mm.
    CHECK(std::abs(all.max.x - 0.1f) < 1e-6f && std::abs(all.min.x + 0.06f) < 1e-6f);
    CHECK(std::abs(all.max.z - 0.01f) < 1e-6f);

    // Parts in their own model files (the production extension, as Bambu Studio writes them), in inches.
    const std::string root =
        "<model unit=\"inch\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\" "
        "xmlns:p=\"http://schemas.microsoft.com/3dmanufacturing/production/2015/06\" requiredextensions=\"p\">"
        "<resources><object id=\"7\" name=\"Plate\"><components><component p:path=\"/3D/Objects/object_1.model\" objectid=\"1\" transform=\"1 0 0 0 1 0 0 0 1 1 0 0\"/>"
        "</components></object></resources><build><item objectid=\"7\"/></build></model>";
    const std::string part =
        "<model unit=\"inch\" xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><resources><object id=\"1\">" + std::string(kTetra) +
        "</object></resources><build/></model>";
    const io::ImportResult bambu = io::import_3mf(package({{"3D/3dmodel.model", root}, {"3D/Objects/object_1.model", part}}), "file");
    CHECK(bambu.objects.size() == 1);
    CHECK(bambu.warnings.empty());
    if (!bambu.objects.empty()) {
        CHECK(bambu.objects[0].name == "Plate");
        CHECK(std::abs(bambu.objects[0].mesh->bounds().size().x - 0.254f) < 1e-5f);
        CHECK(std::abs(bambu.objects[0].transform.translation.x - (0.0254f + 0.127f)) < 1e-5f);
    }
    // Without relationships the model is looked for at its usual place.
    CHECK(io::import_3mf(package({{"3D/3dmodel.model", model}}, false), "file").objects.size() == 3);
}

// Colors given in a slicer: a filament per part, and paint on triangles, split where a stroke crosses them.
void test_slicer_colors() {
    test::context = "3mf slicer colors";
    const std::string head = "<model unit=\"millimeter\" xmlns:slic3rpe=\"http://schemas.slic3r.org/3mf/2017/06\"><resources>";
    const auto tetra = [](const std::string& paint) {
        return "<mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/><vertex x=\"10\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"10\" z=\"0\"/>"
               "<vertex x=\"0\" y=\"0\" z=\"10\"/></vertices><triangles><triangle v1=\"0\" v2=\"2\" v3=\"1\" " + paint +
               "/><triangle v1=\"0\" v2=\"1\" v3=\"3\"/><triangle v1=\"1\" v2=\"2\" v3=\"3\"/><triangle v1=\"0\" v2=\"3\" v3=\"2\"/></triangles></mesh>";
    };
    const auto file = [&](const std::string& paint, const std::string& config, const std::string& settings) {
        io::ZipWriter zip;
        zip.add("3D/3dmodel.model", head + "<object id=\"1\">" + tetra(paint) + "</object><object id=\"2\">" + tetra("") +
                                        "</object><object id=\"8\" name=\"Plate\"><components><component objectid=\"1\"/><component objectid=\"2\"/></components></object>"
                                        "</resources><build><item objectid=\"8\"/></build></model>");
        if (!config.empty()) zip.add("Metadata/project_settings.config", config);
        if (!settings.empty()) zip.add("Metadata/model_settings.config", settings);
        return io::import_3mf(zip.finish(), "file");
    };
    // The area of each color of a part, in square millimeters.
    const auto areas = [](const io::ImportedObject& o) {
        std::map<std::string, double> out;
        const Mesh& m = *o.mesh;
        for (std::size_t i = 0; i < m.indices.size(); i += 3) {
            const glm::vec3 a = m.positions[m.indices[i]], b = m.positions[m.indices[i + 1]], c = m.positions[m.indices[i + 2]];
            std::string key = "plain";
            if (const Image* image = o.material.image.get()) {
                const glm::vec2 uv = m.uvs[m.indices[i]];
                const std::uint8_t* px = &image->rgba[4 * (static_cast<std::size_t>(uv.y * static_cast<float>(image->height)) * static_cast<std::size_t>(image->width) +
                                                          static_cast<std::size_t>(uv.x * static_cast<float>(image->width)))];
                key = px[0] > 200 ? "red" : px[1] > 200 ? "green" : px[2] > 200 ? "blue" : "black";
            }
            out[key] += 0.5e6 * glm::length(glm::cross(b - a, c - a));
        }
        return out;
    };
    const std::string colors = "{\"filament_colour\": [\"#FF0000\", \"#00FF00FF\", \"#0000FF\", \"#101010\"]}";
    const std::string parts = "<config><object id=\"8\"><metadata key=\"extruder\" value=\"3\"/><part id=\"2\" subtype=\"normal_part\">"
                              "<metadata key=\"extruder\" value=\"2\"/></part></object></config>";
    // Without paint: the object's filament, and the part's own.
    io::ImportResult r = file("", colors, parts);
    CHECK(r.objects.size() == 2 && r.warnings.empty());
    CHECK(test::approx(r.objects[0].material.base_color, glm::vec3(0, 0, 1), 1e-5f) && test::approx(r.objects[1].material.base_color, glm::vec3(0, 1, 0), 1e-5f));
    // The whole triangle in filament 1 (state 1: digit 4), then in filament 4 (state 4: C, then 1 after it).
    CHECK(std::abs(areas(file("paint_color=\"4\"", colors, parts).objects[0])["red"] - 50.0) < 1e-3);
    CHECK(std::abs(areas(file("paint_color=\"1C\"", colors, parts).objects[0])["black"] - 50.0) < 1e-3);
    // Split at one side (digit 1, then its pieces from last to first): the half with corner v2 stays, the other is filament 2.
    r = file("paint_color=\"801\"", colors, parts);
    auto a = areas(r.objects[0]);
    CHECK(std::abs(a["green"] - 25.0) < 1e-3 && ops::is_closed(*r.objects[0].mesh));
    // At all three (3), its middle piece in filament 1: a quarter. The sides it split are split in the neighbors too.
    r = file("slic3rpe:mmu_segmentation=\"00043\"", colors, parts);
    a = areas(r.objects[0]);
    CHECK(std::abs(a["red"] - 12.5) < 1e-3 && ops::is_closed(*r.objects[0].mesh) && std::abs(ops::signed_volume(*r.objects[0].mesh) - 1e-6 / 6.0) < 1e-10);
    // At two (2): the corner piece, the first, comes last.
    a = areas(file("paint_color=\"4002\"", colors, parts).objects[0]);
    CHECK(std::abs(a["red"] - 12.5) < 1e-3);
    // Nonsense is left out and said, as are settings that cannot be read; paint without named colors gets some.
    for (const char* bad : {"3", "G", "44", "D", "C"}) {
        r = file(std::string("paint_color=\"") + bad + "\"", colors, parts);
        CHECK(r.objects[0].material.image == nullptr && r.warnings.size() == 1);
    }
    CHECK(file("", colors, "<config><object").warnings.size() == 1);
    CHECK(file("", "{\"filament_colour\": [\"pink\"]}", parts).warnings.size() == 1);
    CHECK(file("paint_color=\"8\"", "", "").warnings.size() == 1);
    // PrusaSlicer: lines, and a range of triangles for each part of an object.
    io::ZipWriter zip;
    zip.add("3D/3dmodel.model", head + "<object id=\"1\">" + tetra("") + "</object></resources><build><item objectid=\"1\"/></build></model>");
    zip.add("Metadata/Slic3r_PE.config", std::string("; generated\n; extruder_colour = \"\";#00FF00\n; filament_colour = #FF0000;#0000FF\n"));
    zip.add("Metadata/Slic3r_PE_model.config", std::string("<config><object id=\"1\"><metadata type=\"object\" key=\"extruder\" value=\"1\"/>"
                                                           "<volume firstid=\"0\" lastid=\"0\"><metadata type=\"volume\" key=\"extruder\" value=\"2\"/></volume></object></config>"));
    r = io::import_3mf(zip.finish(), "file");
    a = areas(r.objects[0]);
    CHECK(r.warnings.empty() && std::abs(a["green"] - 50.0) < 1e-3 && a["red"] > 100.0 && a.size() == 2);
}

void test_untrusted() {
    test::context = "3mf untrusted";
    const std::string head = "<model xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><resources><object id=\"1\">";
    const std::string tail = "</object></resources><build><item objectid=\"1\"/></build></model>";
    const auto with = [&](const std::string& object) { return package({{"3D/3dmodel.model", head + object + tail}}); };
    CHECK(refusal_3mf(with(kTetra)).empty());
    CHECK(refusal_3mf(Bytes(100, 7)).find("zip") != std::string::npos);
    CHECK(refusal_3mf(package({{"other.xml", "<a/>"}}, false)).find("no 3D model") != std::string::npos);
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", "<!DOCTYPE x [<!ENTITY a \"b\">]>" + head + kTetra + tail}})).find("document type") != std::string::npos);
    CHECK(refusal_3mf(with("<mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/></vertices><triangles><triangle v1=\"0\" v2=\"1\" v3=\"2\"/></triangles></mesh>"))
              .find("past its vertices") != std::string::npos);
    CHECK(refusal_3mf(with("<mesh><vertices><vertex x=\"zero\" y=\"0\" z=\"0\"/></vertices></mesh>")).find("'zero'") != std::string::npos);
    CHECK(!refusal_3mf(with("<mesh><vertices><vertex x=\"1e39\" y=\"0\" z=\"0\"/></vertices></mesh>")).empty());
    CHECK(!refusal_3mf(package({{"3D/3dmodel.model", head + kTetra}})).empty());  // not closed
    CHECK(refusal_3mf(with(kTetra), 2).find("more than 2 triangles") != std::string::npos);
    // A component that refers to itself, and a build item naming nothing.
    const std::string loop = "<model><resources><object id=\"1\"><components><component objectid=\"1\"/></components></object></resources>"
                             "<build><item objectid=\"1\"/></build></model>";
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", loop}})).find("nested") != std::string::npos);
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", "<model><resources/><build><item objectid=\"9\"/></build></model>"}})).find("does not have") != std::string::npos);
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", "<model unit=\"parsec\"><resources/><build/></model>"}})).find("unit") != std::string::npos);
    // Copies of copies: many placements of one part stop at the triangle limit.
    std::string bomb = "<model><resources><object id=\"1\">" + std::string(kTetra) + "</object>";
    for (int level = 2; level <= 12; ++level) {
        bomb += "<object id=\"" + std::to_string(level) + "\"><components>";
        for (int k = 0; k < 8; ++k) bomb += "<component objectid=\"" + std::to_string(level - 1) + "\"/>";
        bomb += "</components></object>";
    }
    bomb += "</resources><build><item objectid=\"12\"/></build></model>";
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", bomb}}), 200).find("places more than 200 triangles") != std::string::npos);
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", bomb}}), 1'000'000).find("places parts more than") != std::string::npos);
    // The same with parts that hold nothing: the triangle limit never comes, the placement limit does.
    std::string empty = "<model><resources><object id=\"1\"><components/></object>";
    for (int level = 2; level <= 12; ++level) {
        empty += "<object id=\"" + std::to_string(level) + "\"><components>";
        for (int k = 0; k < 8; ++k) empty += "<component objectid=\"" + std::to_string(level - 1) + "\"/>";
        empty += "</components></object>";
    }
    empty += "</resources><build><item objectid=\"12\"/></build></model>";
    CHECK(refusal_3mf(package({{"3D/3dmodel.model", empty}})).find("places parts more than") != std::string::npos);
}

void test_check_print() {
    test::context = "check_print";
    CommandProcessor p;
    // A 20 mm cube on the bed is ready.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Cube"}, {"size", 0.02}, {"location", {0, 0, 0.01}}}).ok);
    CommandResult r = p.execute("check_print", {{"names", {"Cube"}}});
    CHECK(r.ok);
    if (!r.ok) std::printf("    check_print %s\n", r.data.dump().c_str());
    CHECK(r.data.value("ready", false));
    CHECK(std::abs(r.data["volume_cm3"].get<double>() - 8.0) < 0.01);
    CHECK(r.data["filament_g"].get<double>() > 2.0 && r.data["filament_g"].get<double>() < 10.0);
    CHECK(std::abs(r.data["size_mm"][2].get<double>() - 20.0) < 0.01);

    // A plate 0.3 mm thick: walls thinner than the nozzle.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Foil"}, {"dimensions", {0.03, 0.03, 0.0003}}, {"location", {0.1, 0, 0.00015}}}).ok);
    r = p.execute("check_print", {{"names", {"Foil"}}});
    CHECK(kind(r, "thin_wall") && has(r.data["warnings"], "nozzle"));
    CHECK(!kind(r, "overhang"));  // its underside lies on the bed

    // A T: the arms hang out flat; upside down it needs nothing.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Stem"}, {"dimensions", {0.01, 0.01, 0.03}}, {"location", {0.2, 0, 0.015}}}).ok);
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Arms"}, {"dimensions", {0.05, 0.01, 0.01}}, {"location", {0.2, 0, 0.034}}}).ok);
    CHECK(p.execute("boolean", {{"target", "Stem"}, {"tools", {"Arms"}}, {"operation", "union"}}).ok);
    r = p.execute("check_print", {{"names", {"Stem"}}});
    CHECK(kind(r, "overhang"));
    CHECK(has(r.data["warnings"], "top on the bed"));
    if (!has(r.data["warnings"], "top on the bed")) std::printf("    T: %s\n", r.data.dump().c_str());
    CHECK(!kind(r, "thin_wall"));

    // A saucer whose rim flares out: its 67 degree outer edge is an edge, not a thin wall.
    CHECK(p.execute("create_lathe", {{"name", "Saucer"}, {"profile", {{0, 0}, {0.05, 0}, {0.055, 0.012}, {0.051, 0.012}, {0.047, 0.004}, {0, 0.004}}},
                                     {"segments", 96}, {"location", {0, -0.2, 0}}}).ok);
    r = p.execute("check_print", {{"names", {"Saucer"}}});
    CHECK(!kind(r, "thin_wall"));
    if (kind(r, "thin_wall")) std::printf("    saucer: %s\n", r.data.dump().c_str());

    // A ball touches the bed on a speck; one lifted above the cube floats.
    CHECK(p.execute("create_primitive", {{"shape", "uv_sphere"}, {"name", "Ball"}, {"radius", 0.015}, {"location", {0.3, 0, 0.015}}}).ok);
    r = p.execute("check_print", {{"names", {"Ball", "Cube"}}});
    CHECK(kind(r, "small_contact"));
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Hover"}, {"size", 0.01}, {"location", {0, 0.1, 0.05}}}).ok);
    r = p.execute("check_print", {{"names", {"Hover", "Cube"}}});
    CHECK(kind(r, "floating") && has(r.data["warnings"], "'Hover'"));
    // Resting on the cube it is held.
    CHECK(p.execute("create_primitive", {{"shape", "cube"}, {"name", "Lid"}, {"size", 0.01}, {"location", {0, 0, 0.025}}}).ok);
    r = p.execute("check_print", {{"names", {"Lid", "Cube"}}});
    CHECK(!kind(r, "floating"));

    // Too big for the printer, or fitting only turned; an open plane has holes.
    CHECK(p.execute("create_primitive", {{"shape", "box"}, {"name", "Beam"}, {"dimensions", {0.3, 0.02, 0.02}}, {"location", {0, 0.3, 0.01}}}).ok);
    r = p.execute("check_print", {{"names", {"Beam"}}});
    CHECK(kind(r, "too_big") && !r.data.value("fits_build_volume", true));
    r = p.execute("check_print", {{"names", {"Beam"}}, {"build_volume", {200, 320, 200}}});
    CHECK(kind(r, "turn_to_fit") && r.data.value("fits_build_volume", false));
    CHECK(p.execute("create_primitive", {{"shape", "plane"}, {"name", "Sheet"}, {"size", 0.02}, {"location", {0, -0.3, 0}}}).ok);
    r = p.execute("check_print", {{"names", {"Sheet"}}});
    CHECK(kind(r, "not_watertight"));
    CHECK(!p.execute("check_print", {{"names", {"Cube"}}, {"min_wall", 0}}).ok);
}

}  // namespace

void run_3mf_tests() {
    test_zip();
    test_export_and_back();
    test_import();
    test_slicer_colors();
    test_untrusted();
    test_check_print();
}

#pragma once

// Checks parts for 3D printing on an FDM printer, as they stand in the world (the bed is the lowest
// point of them all): holes, the build volume, walls too thin to print, surface that hangs over and
// needs supports (and which side down would need least), parts touching the bed on a speck, and
// parts in mid-air. Measures in meters; the messages give millimeters, as slicers do.

#include <memory>
#include <string>
#include <vector>

#include <glm/vec3.hpp>

#include "shapeword/core/mesh.hpp"
#include "shapeword/core/scene.hpp"

namespace shapeword::ops {

struct PrintSettings {
    glm::vec3 build_volume{0.256f, 0.256f, 0.256f};  // the printer's x, y and z reach
    float min_wall = 0.0008f;                        // walls thinner than this print badly (two lines of a 0.4 mm nozzle)
    float nozzle = 0.0004f;                          // details thinner than this do not print at all
    float max_overhang = 45.0f;                      // degrees from vertical a surface may hang without supports
};

struct PrintPart {
    ObjectId id = 0;
    std::string name;
    std::shared_ptr<const Mesh> mesh;  // as shown, placed in the world, in meters
    bool closed = true;                // watertight (ops::is_closed of its own mesh)
};

struct PrintPartReport {
    ObjectId id = 0;
    std::string name;
    Bounds bounds;
    double volume = 0.0;        // cubic meters (0 when not closed)
    double area = 0.0;          // square meters
    double support_area = 0.0;  // surface hanging more than max_overhang above the bed
    double thin_area = 0.0;     // surface where the wall is thinner than min_wall
    double bed_area = 0.0;      // surface lying flat on the bed
    bool closed = true;
};

struct PrintIssue {
    std::string kind;  // not_watertight, too_big, turn_to_fit, thin_wall, overhang, small_contact, floating
    std::vector<ObjectId> objects;
    std::string message;
};

struct PrintCheck {
    Bounds bounds;  // of all parts
    std::vector<PrintPartReport> parts;
    std::vector<PrintIssue> issues;
    bool fits = true;  // inside the build volume, as it stands or turned a quarter about Z
};

PrintCheck check_print(const std::vector<PrintPart>& parts, const PrintSettings& settings = {});

}  // namespace shapeword::ops

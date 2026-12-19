#pragma once

#include <vector>

#include <glm/vec3.hpp>

namespace shapeword {

// A centripetal Catmull-Rom curve through the points (no cusps, no overshooting loops), as a
// polyline with `steps` points per span. A closed curve runs back to the first point (which is not
// repeated at the end); an open one ends exactly on the last point.
std::vector<glm::vec3> smooth_path(const std::vector<glm::vec3>& points, bool closed, int steps = 12);

// A path to travel along at a steady speed: through the points as a smooth curve, or straight from
// point to point. Positions are by distance along it.
class PathCurve {
public:
    PathCurve() = default;
    PathCurve(const std::vector<glm::vec3>& points, bool smooth, bool closed);

    float length() const { return total_; }
    bool empty() const { return line_.empty(); }
    glm::vec3 point_at(float distance) const;
    // The direction of travel there (unit length; +X for a path of one point).
    glm::vec3 direction_at(float distance) const;
    // An up carried along the path without twisting (parallel transport, a rotation-minimizing
    // frame), starting as close to world +Z as the start allows: through a loop it turns upside down
    // with the path. On a closed path the twist left at the seam is spread evenly over the lap.
    // Unit length, at right angles to direction_at.
    glm::vec3 transported_up_at(float distance) const;
    // How fast the path turns about `up` there, in radians per meter: positive to the left (counter-
    // clockwise seen from above `up`), negative to the right.
    float turn_at(float distance, const glm::vec3& up) const;
    // The largest |turn_at| about world +Z along the path (about the transported up with `transported`).
    float sharpest_turn(bool transported) const;

private:
    void transport() const;

    std::vector<glm::vec3> line_;   // the curve as a polyline; a closed one repeats its start at the end
    std::vector<float> distance_;   // along the line to each point
    float total_ = 0.0f;
    int steps_ = 1;                 // polyline pieces per span between the given points
    mutable std::vector<glm::vec3> up_;  // transported up at each point of the line, made when first asked
};

}  // namespace shapeword

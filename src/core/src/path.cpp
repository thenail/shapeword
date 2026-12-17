#include "shapeword/core/path.hpp"

#include <algorithm>
#include <cmath>

#include <glm/geometric.hpp>

namespace shapeword {

std::vector<glm::vec3> smooth_path(const std::vector<glm::vec3>& p, bool closed, int steps) {
    const std::size_t n = p.size();
    if (n < 2) return p;
    auto at = [&](long i) -> glm::vec3 {
        if (closed) return p[static_cast<std::size_t>((i % static_cast<long>(n) + static_cast<long>(n)) % static_cast<long>(n))];
        if (i < 0) return 2.0f * p[0] - p[1];  // mirrored end points
        if (i >= static_cast<long>(n)) return 2.0f * p[n - 1] - p[n - 2];
        return p[static_cast<std::size_t>(i)];
    };
    std::vector<glm::vec3> out;
    const long segments = closed ? static_cast<long>(n) : static_cast<long>(n) - 1;
    for (long s = 0; s < segments; ++s) {
        const glm::vec3 p0 = at(s - 1), p1 = at(s), p2 = at(s + 1), p3 = at(s + 2);
        auto knot = [](const glm::vec3& a, const glm::vec3& b) { return std::sqrt(std::max(glm::length(b - a), 1e-6f)); };
        const float t0 = 0.0f, t1 = t0 + knot(p0, p1), t2 = t1 + knot(p1, p2), t3 = t2 + knot(p2, p3);
        for (int k = 0; k < steps; ++k) {
            const float t = t1 + (t2 - t1) * static_cast<float>(k) / static_cast<float>(steps);
            const glm::vec3 a1 = ((t1 - t) * p0 + (t - t0) * p1) / (t1 - t0);
            const glm::vec3 a2 = ((t2 - t) * p1 + (t - t1) * p2) / (t2 - t1);
            const glm::vec3 a3 = ((t3 - t) * p2 + (t - t2) * p3) / (t3 - t2);
            const glm::vec3 b1 = ((t2 - t) * a1 + (t - t0) * a2) / (t2 - t0);
            const glm::vec3 b2 = ((t3 - t) * a2 + (t - t1) * a3) / (t3 - t1);
            out.push_back(((t2 - t) * b1 + (t - t1) * b2) / (t2 - t1));
        }
    }
    if (!closed) out.push_back(p[n - 1]);
    return out;
}

PathCurve::PathCurve(const std::vector<glm::vec3>& points, bool smooth, bool closed) {
    if (points.empty()) return;
    line_ = smooth && points.size() > 2 ? smooth_path(points, closed, 32) : points;
    if (closed && line_.size() > 1) line_.push_back(line_.front());
    distance_.resize(line_.size(), 0.0f);
    for (std::size_t i = 1; i < line_.size(); ++i) distance_[i] = distance_[i - 1] + glm::length(line_[i] - line_[i - 1]);
    total_ = distance_.back();
}

glm::vec3 PathCurve::point_at(float distance) const {
    if (line_.empty()) return glm::vec3(0.0f);
    if (!(total_ > 0.0f)) return line_.front();
    distance = std::clamp(distance, 0.0f, total_);
    const std::size_t i = static_cast<std::size_t>(std::upper_bound(distance_.begin(), distance_.end(), distance) - distance_.begin());
    if (i == 0) return line_.front();
    if (i >= line_.size()) return line_.back();
    const float span = distance_[i] - distance_[i - 1];
    const float t = span > 0.0f ? (distance - distance_[i - 1]) / span : 0.0f;
    return line_[i - 1] + (line_[i] - line_[i - 1]) * t;
}

glm::vec3 PathCurve::direction_at(float distance) const {
    if (line_.size() < 2 || !(total_ > 0.0f)) return {1.0f, 0.0f, 0.0f};
    // Across a little more than one piece of the polyline, so the direction turns smoothly
    // instead of jumping at its corners.
    const float h = 0.75f * total_ / static_cast<float>(line_.size() - 1);
    const bool closed = glm::length(line_.front() - line_.back()) < 1e-6f * std::max(total_, 1.0f) && line_.size() > 2;
    float from = distance - h, to = distance + h;
    glm::vec3 a, b;
    if (closed) {
        const auto wrap = [&](float d) { return d - total_ * std::floor(d / total_); };
        a = point_at(wrap(from));
        b = point_at(wrap(to));
    } else {
        a = point_at(std::max(from, 0.0f));
        b = point_at(std::min(to, total_));
    }
    const glm::vec3 d = b - a;
    const float l = glm::length(d);
    return l > 0.0f ? d / l : glm::vec3(1.0f, 0.0f, 0.0f);
}

}  // namespace shapeword

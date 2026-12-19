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
    steps_ = smooth && points.size() > 2 ? 32 : 1;
    line_ = steps_ > 1 ? smooth_path(points, closed, steps_) : points;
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

namespace {

glm::vec3 rotate_about(const glm::vec3& v, const glm::vec3& axis, float angle) {
    const float c = std::cos(angle), s = std::sin(angle);
    return v * c + glm::cross(axis, v) * s + axis * glm::dot(axis, v) * (1.0f - c);
}

// `v` made at right angles to the unit direction `d`, unit length; `fallback` if it lies along d.
glm::vec3 across(const glm::vec3& v, const glm::vec3& d) {
    glm::vec3 u = v - d * glm::dot(v, d);
    float l = glm::length(u);
    if (l < 1e-6f) {
        u = glm::vec3(0, 1, 0) - d * d.y;
        l = glm::length(u);
        if (l < 1e-6f) {
            u = glm::vec3(1, 0, 0) - d * d.x;
            l = glm::length(u);
        }
    }
    return u / l;
}

}  // namespace

void PathCurve::transport() const {
    if (!up_.empty() || line_.size() < 2) return;
    const std::size_t n = line_.size();
    std::vector<glm::vec3> tangent(n);
    for (std::size_t i = 0; i < n; ++i) tangent[i] = direction_at(distance_[i]);
    up_.resize(n);
    up_[0] = across(glm::vec3(0, 0, 1), tangent[0]);
    for (std::size_t i = 1; i < n; ++i) {
        // The double reflection method (Wang et al. 2008): the frame that turns least between points.
        const glm::vec3 v1 = line_[i] - line_[i - 1];
        const float c1 = glm::dot(v1, v1);
        glm::vec3 r = up_[i - 1], t = tangent[i - 1];
        if (c1 > 1e-20f) {
            r = r - (2.0f / c1) * glm::dot(v1, r) * v1;
            t = t - (2.0f / c1) * glm::dot(v1, t) * v1;
        }
        const glm::vec3 v2 = tangent[i] - t;
        const float c2 = glm::dot(v2, v2);
        if (c2 > 1e-20f) r = r - (2.0f / c2) * glm::dot(v2, r) * v2;
        up_[i] = across(r, tangent[i]);
    }
    const bool closed = n > 2 && glm::length(line_.front() - line_.back()) < 1e-6f * std::max(total_, 1.0f);
    if (closed && total_ > 0.0f) {
        // The up that comes back after a lap is turned from the one that set off: spread the
        // difference along the lap so the seam does not jump.
        const glm::vec3 t = tangent[n - 1];
        const glm::vec3 a = across(up_[0], t), b = up_[n - 1];
        const float twist = std::atan2(glm::dot(glm::cross(b, a), t), glm::dot(a, b));
        for (std::size_t i = 1; i < n; ++i) up_[i] = across(rotate_about(up_[i], tangent[i], twist * distance_[i] / total_), tangent[i]);
    }
}

glm::vec3 PathCurve::transported_up_at(float distance) const {
    const glm::vec3 d = direction_at(distance);
    if (line_.size() < 2 || !(total_ > 0.0f)) return across(glm::vec3(0, 0, 1), d);
    transport();
    distance = std::clamp(distance, 0.0f, total_);
    const std::size_t i = static_cast<std::size_t>(std::upper_bound(distance_.begin(), distance_.end(), distance) - distance_.begin());
    glm::vec3 up;
    if (i == 0) {
        up = up_.front();
    } else if (i >= line_.size()) {
        up = up_.back();
    } else {
        const float span = distance_[i] - distance_[i - 1];
        const float t = span > 0.0f ? (distance - distance_[i - 1]) / span : 0.0f;
        up = up_[i - 1] + (up_[i] - up_[i - 1]) * t;
    }
    return across(up, d);
}

float PathCurve::turn_at(float distance, const glm::vec3& up) const {
    if (line_.size() < 2 || !(total_ > 0.0f)) return 0.0f;
    // Over half a span of the curve either side (and at least a hundredth of the path): a curve
    // through points bends a little more near them than between them, which would rock a banking
    // vehicle, and corners of a straight-line path turn over a stretch rather than at a point.
    const float piece = total_ / static_cast<float>(line_.size() - 1);
    const float h = std::min(std::max(0.5f * static_cast<float>(steps_) * piece, 0.01f * total_), 0.25f * total_);
    const bool closed = glm::length(line_.front() - line_.back()) < 1e-6f * std::max(total_, 1.0f) && line_.size() > 2;
    float from = distance - h, to = distance + h;
    if (!closed) {
        from = std::max(from, 0.0f);
        to = std::min(to, total_);
    }
    if (!(to > from)) return 0.0f;
    const glm::vec3 a = direction_at(from), b = direction_at(to);
    return std::atan2(glm::dot(glm::cross(a, b), up), glm::dot(a, b)) / (to - from);
}

float PathCurve::sharpest_turn(bool transported) const {
    float most = 0.0f;
    constexpr int kSamples = 400;
    for (int k = 0; k <= kSamples; ++k) {
        const float s = total_ * static_cast<float>(k) / kSamples;
        most = std::max(most, std::abs(turn_at(s, transported ? transported_up_at(s) : glm::vec3(0, 0, 1))));
    }
    return most;
}

}  // namespace shapeword

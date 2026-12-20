// Phase 52: faster unwrapping. Large patches are solved by a multifrontal Cholesky factorization
// (dense fronts, a blocked kernel, branches of the dissection tree on separate threads), and the
// pieces of a mesh are laid flat side by side. Checked here: the new factorization against the
// row-by-row one on a system with a dense top, its refusals, and an unwrap through it that comes out
// the same every time with nothing turned over.

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include <glm/glm.hpp>

#include "../src/ops/src/sparse_cholesky.hpp"
#include "check.hpp"
#include "shapeword/ops/primitives.hpp"
#include "shapeword/ops/uv_project.hpp"

using namespace shapeword;

namespace {

// A deterministic stream of numbers in [-1, 1).
struct Numbers {
    std::uint64_t state = 12345;
    double next() {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<double>(state >> 11) / static_cast<double>(1ull << 52) - 1.0;
    }
};

struct System {
    std::size_t n = 0;
    std::vector<std::uint32_t> rows, columns;
    std::vector<double> values;
    std::vector<std::vector<double>> dense;
};

// Two leaves (a, b unknowns) under a root of `top`: the leaves couple to the root and themselves but
// not to each other, unless `cross`; diagonally dominant, so positive definite.
System make_system(std::size_t a, std::size_t b, std::size_t top, bool cross) {
    System s;
    s.n = a + b + top;
    s.dense.assign(s.n, std::vector<double>(s.n, 0.0));
    Numbers random;
    const auto leaf = [&](std::size_t i) { return i < a ? 0 : i < a + b ? 1 : 2; };
    for (std::size_t j = 0; j < s.n; ++j) {
        for (std::size_t i = 0; i < j; ++i) {
            const int li = leaf(i), lj = leaf(j);
            if (li != 2 && lj != 2 && li != lj && !(cross && i == 0 && j == a)) continue;
            const double v = random.next();
            if (li == lj && li != 2 && std::abs(v) < 0.7) continue;  // sparser leaves
            s.dense[i][j] = s.dense[j][i] = v;
        }
    }
    for (std::size_t i = 0; i < s.n; ++i) {
        double sum = 1.0;
        for (std::size_t j = 0; j < s.n; ++j) sum += std::abs(s.dense[i][j]);
        s.dense[i][i] = sum;
    }
    for (std::size_t j = 0; j < s.n; ++j) {
        for (std::size_t i = 0; i <= j; ++i) {
            if (s.dense[i][j] == 0.0) continue;
            s.rows.push_back(static_cast<std::uint32_t>(i));
            s.columns.push_back(static_cast<std::uint32_t>(j));
            s.values.push_back(s.dense[i][j]);
        }
    }
    return s;
}

std::vector<ops::detail::FrontalCholesky::Node> tree_of(std::size_t a, std::size_t b, std::size_t top) {
    using Node = ops::detail::FrontalCholesky::Node;
    const auto u = [](std::size_t v) { return static_cast<std::uint32_t>(v); };
    return {Node{0, u(a), 2}, Node{u(a), u(a + b), 2}, Node{u(a + b), u(a + b + top), Node().parent}};
}

void test_against_row_by_row() {
    std::printf("  the frontal factorization solves as the row-by-row one does, and refuses what it cannot\n");
    const std::size_t a = 37, b = 51, top = 613;  // sizes that leave partial blocks everywhere
    const System s = make_system(a, b, top, false);
    std::vector<double> rhs(s.n);
    Numbers random;
    for (double& x : rhs) x = random.next();

    ops::detail::FrontalCholesky frontal;
    CHECK(frontal.factor(s.n, tree_of(a, b, top), s.rows, s.columns, s.values));
    std::vector<double> x1 = rhs;
    frontal.solve(x1);
    ops::detail::SparseCholesky plain;
    CHECK(plain.factor(s.n, s.rows, s.columns, s.values));
    std::vector<double> x2 = rhs;
    plain.solve(x2);
    double difference = 0.0, residual = 0.0;
    for (std::size_t i = 0; i < s.n; ++i) {
        difference = std::max(difference, std::abs(x1[i] - x2[i]));
        double r = -rhs[i];
        for (std::size_t j = 0; j < s.n; ++j) r += s.dense[i][j] * x1[j];
        residual = std::max(residual, std::abs(r));
    }
    CHECK(difference < 1e-10);
    CHECK(residual < 1e-9);
    if (!(difference < 1e-10) || !(residual < 1e-9)) std::printf("    difference %g residual %g\n", difference, residual);

    // Leaves coupled to each other: the tree does not order them, so the factorization refuses.
    const System crossed = make_system(a, b, top, true);
    CHECK(!ops::detail::FrontalCholesky().factor(crossed.n, tree_of(a, b, top), crossed.rows, crossed.columns, crossed.values));
    // Not positive definite.
    System negative = s;
    for (std::size_t e = 0; e < negative.values.size(); ++e) {
        if (negative.rows[e] == negative.columns[e] && negative.rows[e] == s.n - 1) negative.values[e] = -1.0;
    }
    CHECK(!ops::detail::FrontalCholesky().factor(negative.n, tree_of(a, b, top), negative.rows, negative.columns, negative.values));
    // A tree that does not cover the unknowns.
    auto short_tree = tree_of(a, b, top);
    short_tree.back().end -= 1;
    CHECK(!ops::detail::FrontalCholesky().factor(s.n, short_tree, s.rows, s.columns, s.values));
}

void test_large_unwrap() {
    std::printf("  a 65k-triangle bumpy ball unwraps the same every time, with nothing turned over\n");
    Mesh ball = ops::make_uv_sphere(1.0f, 256, 128);
    for (glm::vec3& p : ball.positions) p *= 1.0f + 0.12f * std::sin(5.0f * p.x) * std::sin(4.0f * p.y + 1.0f) * std::sin(3.0f * p.z + 2.0f);
    const Mesh first = ops::project_uvs(ball, ops::UvProjection::Unwrap, 2, 1.0f);
    const Mesh second = ops::project_uvs(ball, ops::UvProjection::Unwrap, 2, 1.0f);
    CHECK(first.uvs.size() == second.uvs.size() && first.indices == second.indices);
    bool same = first.uvs.size() == second.uvs.size();
    for (std::size_t i = 0; same && i < first.uvs.size(); ++i) same = first.uvs[i] == second.uvs[i];
    CHECK(same);
    // Every triangle facing the same way in the picture (those of no area, at the poles, aside).
    std::size_t positive = 0, negative = 0, outside = 0;
    for (std::size_t t = 0; t + 2 < first.indices.size(); t += 3) {
        const glm::vec2 a = first.uvs[first.indices[t]], b = first.uvs[first.indices[t + 1]], c = first.uvs[first.indices[t + 2]];
        const float area = (b.x - a.x) * (c.y - a.y) - (c.x - a.x) * (b.y - a.y);
        positive += area > 1e-12f;
        negative += area < -1e-12f;
    }
    const std::size_t flipped = std::min(positive, negative);
    CHECK(positive + negative > 60000);
    for (const glm::vec2& uv : first.uvs) outside += uv.x < -1e-4f || uv.y < -1e-4f || uv.x > 1.0001f || uv.y > 1.0001f;
    CHECK(flipped == 0);
    CHECK(outside == 0);
    if (flipped || outside) std::printf("    flipped %zu outside %zu\n", flipped, outside);
}

}  // namespace

void run_phase52_tests() {
    test_against_row_by_row();
    test_large_unwrap();
}

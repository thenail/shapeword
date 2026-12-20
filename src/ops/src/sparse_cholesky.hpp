#pragma once

// A small sparse Cholesky factorization (up-looking, after CSparse's method; written from the
// published algorithm) for symmetric positive definite systems, used to flatten UV patches.

#include <cstdint>
#include <vector>

namespace shapeword::ops::detail {

class SparseCholesky {
public:
    // `n` unknowns; `rows`, `columns` and `values` list the entries of the upper triangle (row <=
    // column), duplicates summed. Returns false when the matrix is not positive definite.
    bool factor(std::size_t n, const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& columns,
                const std::vector<double>& values);
    // Solves A x = b in place.
    void solve(std::vector<double>& b) const;
    std::size_t nonzeros() const { return Li_.size(); }

private:
    std::size_t n_ = 0;
    std::vector<std::size_t> Lp_;
    std::vector<std::uint32_t> Li_;
    std::vector<double> Lx_;
};

// A multifrontal sparse Cholesky factorization over a given elimination tree (from nested
// dissection), working on dense fronts with a blocked kernel and factoring independent branches of
// the tree on separate threads; much faster than SparseCholesky on large systems.
class FrontalCholesky {
public:
    // A node of the tree owns the unknowns [begin, end); its parent owns later ones (kNoParent for a
    // root). Nodes are listed children before parents, their ranges in the same order and covering 0..n.
    static constexpr std::uint32_t kNoParent = 0xffffffffu;
    struct Node {
        std::uint32_t begin = 0, end = 0;
        std::uint32_t parent = kNoParent;
    };
    // As SparseCholesky::factor, in the tree's numbering. Returns false when the matrix is not
    // positive definite or couples unknowns that the tree does not order one above the other.
    bool factor(std::size_t n, std::vector<Node> tree, const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& columns,
                const std::vector<double>& values);
    void solve(std::vector<double>& b) const;

private:
    struct Front {
        std::vector<std::uint32_t> rows;  // the node's own unknowns, then the later ones its columns reach
        std::vector<double> L;            // rows.size() x own, by column
        std::vector<double> update;       // while factoring: what it leaves for its parent
    };
    bool factor_node(std::size_t node, const std::vector<std::size_t>& start, const std::vector<std::uint32_t>& row,
                     const std::vector<double>& value, std::vector<std::int32_t>& where, bool threads);
    std::size_t n_ = 0;
    std::vector<Node> tree_;
    std::vector<std::vector<std::uint32_t>> children_;
    std::vector<Front> fronts_;
};

}  // namespace shapeword::ops::detail

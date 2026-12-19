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

}  // namespace shapeword::ops::detail

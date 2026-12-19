#include "sparse_cholesky.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

namespace shapeword::ops::detail {
namespace {

constexpr std::uint32_t kNone = 0xffffffffu;

// The matrix by columns: for column k, the rows i <= k of its upper triangle.
struct Columns {
    std::vector<std::size_t> start;
    std::vector<std::uint32_t> row;
    std::vector<double> value;
};

// The pattern of row k of L: the nodes reached walking up the elimination tree from each nonzero of
// column k, in s[top..n), in an order where each node comes before its parent.
std::size_t reach(const Columns& a, std::uint32_t k, const std::vector<std::uint32_t>& parent, std::vector<std::uint32_t>& s,
                  std::vector<std::uint32_t>& mark, std::uint32_t stamp) {
    const std::size_t n = parent.size();
    std::size_t top = n;
    mark[k] = stamp;
    std::vector<std::uint32_t>& path = s;  // the path is built at the front of s, then moved to the back
    for (std::size_t p = a.start[k]; p < a.start[k + 1]; ++p) {
        std::uint32_t i = a.row[p];
        if (i > k) continue;
        std::size_t length = 0;
        for (; mark[i] != stamp; i = parent[i]) {
            path[length++] = i;
            mark[i] = stamp;
        }
        while (length > 0) s[--top] = path[--length];
    }
    return top;
}

}  // namespace

bool SparseCholesky::factor(std::size_t n, const std::vector<std::uint32_t>& rows, const std::vector<std::uint32_t>& columns,
                            const std::vector<double>& values) {
    n_ = n;
    // Gather by column, rows sorted, duplicates summed.
    Columns a;
    {
        std::vector<std::size_t> start(n + 1, 0);
        for (const std::uint32_t c : columns) ++start[c + 1];
        for (std::size_t j = 0; j < n; ++j) start[j + 1] += start[j];
        std::vector<std::pair<std::uint32_t, double>> entries(rows.size());
        std::vector<std::size_t> fill(start.begin(), start.end() - 1);
        for (std::size_t e = 0; e < rows.size(); ++e) entries[fill[columns[e]]++] = {rows[e], values[e]};
        a.start.assign(n + 1, 0);
        a.row.reserve(rows.size());
        a.value.reserve(rows.size());
        for (std::size_t j = 0; j < n; ++j) {
            std::sort(entries.begin() + static_cast<std::ptrdiff_t>(start[j]), entries.begin() + static_cast<std::ptrdiff_t>(start[j + 1]),
                      [](const auto& x, const auto& y) { return x.first < y.first; });
            for (std::size_t e = start[j]; e < start[j + 1]; ++e) {
                if (a.row.size() > a.start[j] && a.row.back() == entries[e].first) {
                    a.value.back() += entries[e].second;
                } else {
                    a.row.push_back(entries[e].first);
                    a.value.push_back(entries[e].second);
                }
            }
            a.start[j + 1] = a.row.size();
        }
    }

    // Elimination tree.
    std::vector<std::uint32_t> parent(n, kNone), ancestor(n, kNone);
    for (std::uint32_t k = 0; k < n; ++k) {
        for (std::size_t p = a.start[k]; p < a.start[k + 1]; ++p) {
            for (std::uint32_t i = a.row[p]; i != kNone && i < k;) {
                const std::uint32_t next = ancestor[i];
                ancestor[i] = k;
                if (next == kNone) parent[i] = k;
                i = next;
            }
        }
    }
    // Column counts, from the pattern of each row.
    std::vector<std::uint32_t> s(n), mark(n, 0);
    std::vector<std::size_t> count(n, 1);
    std::uint32_t stamp = 0;
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::size_t top = reach(a, k, parent, s, mark, ++stamp);
        for (std::size_t p = top; p < n; ++p) ++count[s[p]];
    }
    Lp_.assign(n + 1, 0);
    for (std::size_t j = 0; j < n; ++j) Lp_[j + 1] = Lp_[j] + count[j];
    Li_.assign(Lp_[n], 0);
    Lx_.assign(Lp_[n], 0.0);

    // Numbers, row by row.
    std::vector<std::size_t> next(Lp_.begin(), Lp_.end() - 1);
    std::vector<double> x(n, 0.0);
    for (std::uint32_t k = 0; k < n; ++k) {
        const std::size_t top = reach(a, k, parent, s, mark, ++stamp);
        x[k] = 0.0;
        for (std::size_t p = a.start[k]; p < a.start[k + 1]; ++p) {
            if (a.row[p] <= k) x[a.row[p]] += a.value[p];
        }
        double d = x[k];
        x[k] = 0.0;
        for (std::size_t q = top; q < n; ++q) {
            const std::uint32_t i = s[q];
            const double lki = x[i] / Lx_[Lp_[i]];
            x[i] = 0.0;
            for (std::size_t p = Lp_[i] + 1; p < next[i]; ++p) x[Li_[p]] -= Lx_[p] * lki;
            d -= lki * lki;
            const std::size_t p = next[i]++;
            Li_[p] = k;
            Lx_[p] = lki;
        }
        if (!(d > 0.0)) return false;
        const std::size_t p = next[k]++;
        Li_[p] = k;
        Lx_[p] = std::sqrt(d);
    }
    return true;
}

void SparseCholesky::solve(std::vector<double>& b) const {
    // L y = b, then L' x = y.
    for (std::size_t j = 0; j < n_; ++j) {
        b[j] /= Lx_[Lp_[j]];
        for (std::size_t p = Lp_[j] + 1; p < Lp_[j + 1]; ++p) b[Li_[p]] -= Lx_[p] * b[j];
    }
    for (std::size_t j = n_; j-- > 0;) {
        for (std::size_t p = Lp_[j] + 1; p < Lp_[j + 1]; ++p) b[j] -= Lx_[p] * b[Li_[p]];
        b[j] /= Lx_[Lp_[j]];
    }
}

}  // namespace shapeword::ops::detail

#include "sparse_cholesky.hpp"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <numeric>
#include <thread>
#include <utility>

#include "shapeword/core/cores.hpp"
#include "shapeword/core/sse.hpp"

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

// ---- FrontalCholesky ----------------------------------------------------------------------------

namespace {

// The panel F(r0.., t0..t1) packed for the trailing update: blocks of 4 rows, each with its 4 values
// per column side by side, zeros past the last row.
void pack_panel(const double* F, std::size_t m, std::size_t t0, std::size_t t1, std::size_t r0, std::vector<double>& P) {
    const std::size_t w = t1 - t0, blocks = (m - r0 + 3) / 4;
    P.assign(blocks * w * 4, 0.0);
    for (std::size_t t = 0; t < w; ++t) {
        const double* col = F + (t0 + t) * m;
        for (std::size_t i = r0; i < m; ++i) {
            const std::size_t b = (i - r0) / 4;
            P[(b * w + t) * 4 + (i - r0) % 4] = col[i];
        }
    }
}

// F(i, c) -= sum over the panel's columns of F(i, t) F(c, t), for the columns c in the 4-column blocks
// [cb0, cb1) after r0 (and before c_end) and every row block from c's down (a few entries above the
// diagonal are touched too; they are never read). F is m x m by column; P is pack_panel's.
void trailing_update(double* F, std::size_t m, std::size_t r0, std::size_t w, const double* P, std::size_t cb0, std::size_t cb1,
                     std::size_t c_end) {
    const std::size_t blocks = (m - r0 + 3) / 4;
    constexpr std::size_t kGroup = 4;  // column blocks sharing each row block while it is in cache
    for (std::size_t g = cb0; g < cb1; g += kGroup) {
        const std::size_t g1 = std::min(cb1, g + kGroup);
        for (std::size_t ib = g; ib < blocks; ++ib) {
            const double* A = P + ib * w * 4;
            for (std::size_t cb = g; cb < g1 && cb <= ib; ++cb) {
                const double* B = P + cb * w * 4;
                __m128d acc[4][2];
                for (auto& x : acc) x[0] = x[1] = _mm_setzero_pd();
                for (std::size_t t = 0; t < w; ++t) {
                    const __m128d a0 = _mm_loadu_pd(A + 4 * t), a1 = _mm_loadu_pd(A + 4 * t + 2);
                    for (int j = 0; j < 4; ++j) {
                        const __m128d bj = _mm_set1_pd(B[4 * t + static_cast<std::size_t>(j)]);
                        acc[j][0] = _mm_add_pd(acc[j][0], _mm_mul_pd(a0, bj));
                        acc[j][1] = _mm_add_pd(acc[j][1], _mm_mul_pd(a1, bj));
                    }
                }
                const std::size_t i = r0 + 4 * ib, c = r0 + 4 * cb;
                if (i + 4 <= m && c + 4 <= c_end) {
                    for (int j = 0; j < 4; ++j) {
                        double* out = F + (c + static_cast<std::size_t>(j)) * m + i;
                        _mm_storeu_pd(out, _mm_sub_pd(_mm_loadu_pd(out), acc[j][0]));
                        _mm_storeu_pd(out + 2, _mm_sub_pd(_mm_loadu_pd(out + 2), acc[j][1]));
                    }
                } else {
                    for (std::size_t j = 0; j < 4 && c + j < c_end; ++j) {
                        double sum[4];
                        _mm_storeu_pd(sum, acc[j][0]);
                        _mm_storeu_pd(sum + 2, acc[j][1]);
                        for (std::size_t r = 0; r < 4 && i + r < m; ++r) F[(c + j) * m + i + r] -= sum[r];
                    }
                }
            }
        }
    }
}

unsigned cores() { return std::min(16u, usable_cores()); }

}  // namespace

bool FrontalCholesky::factor(std::size_t n, std::vector<Node> tree, const std::vector<std::uint32_t>& rows,
                             const std::vector<std::uint32_t>& columns, const std::vector<double>& values) {
    n_ = n;
    tree_ = std::move(tree);
    const std::size_t nodes = tree_.size();
    // The tree must own every unknown once, in order, with parents later than their children.
    {
        std::uint32_t next = 0;
        for (std::size_t x = 0; x < nodes; ++x) {
            const Node& node = tree_[x];
            if (node.begin != next || node.end < node.begin) return false;
            if (node.parent != kNoParent && (node.parent <= x || node.parent >= nodes)) return false;
            next = node.end;
        }
        if (next != n) return false;
    }
    children_.assign(nodes, {});
    for (std::size_t x = 0; x < nodes; ++x) {
        if (tree_[x].parent != kNoParent) children_[tree_[x].parent].push_back(static_cast<std::uint32_t>(x));
    }
    // The lower triangle by column: entry (i <= j) of the upper is (j, i) of the lower.
    std::vector<std::size_t> start(n + 1, 0);
    for (const std::uint32_t r : rows) ++start[r + 1];
    for (std::size_t j = 0; j < n; ++j) start[j + 1] += start[j];
    std::vector<std::uint32_t> row(rows.size());
    std::vector<double> value(rows.size());
    {
        std::vector<std::size_t> fill(start.begin(), start.end() - 1);
        for (std::size_t e = 0; e < rows.size(); ++e) {
            const std::size_t at = fill[rows[e]]++;
            row[at] = columns[e];
            value[at] = values[e];
        }
    }
    // Which rows each front has: its own, the later rows of its own columns and what its children leave.
    fronts_.assign(nodes, {});
    {
        std::vector<std::uint32_t> mark(n, kNone);
        for (std::size_t x = 0; x < nodes; ++x) {
            const Node& node = tree_[x];
            std::vector<std::uint32_t>& list = fronts_[x].rows;
            for (std::uint32_t v = node.begin; v < node.end; ++v) mark[v] = static_cast<std::uint32_t>(x), list.push_back(v);
            const auto add = [&](std::uint32_t r) {
                if (mark[r] != x) mark[r] = static_cast<std::uint32_t>(x), list.push_back(r);
            };
            for (std::uint32_t v = node.begin; v < node.end; ++v) {
                for (std::size_t p = start[v]; p < start[v + 1]; ++p) {
                    if (row[p] < v) return false;  // not upper triangular
                    add(row[p]);
                }
            }
            for (const std::uint32_t child : children_[x]) {
                const std::vector<std::uint32_t>& cr = fronts_[child].rows;
                const std::size_t own = tree_[child].end - tree_[child].begin;
                for (std::size_t q = own; q < cr.size(); ++q) add(cr[q]);
            }
            std::sort(list.begin() + (node.end - node.begin), list.end());
            // Every later row must belong to an ancestor, which eliminates it after this node.
            std::uint32_t up = node.parent;
            for (std::size_t q = node.end - node.begin; q < list.size(); ++q) {
                const std::uint32_t r = list[q];
                if (r < node.end) return false;
                while (up != kNoParent && r >= tree_[up].end) up = tree_[up].parent;
                if (up == kNoParent || r < tree_[up].begin) return false;
            }
        }
    }
    // Numbers: independent branches on separate threads, then the nodes above them in order.
    std::vector<double> work(nodes, 0.0);  // rough cost of each subtree
    for (std::size_t x = 0; x < nodes; ++x) {
        const double m = static_cast<double>(fronts_[x].rows.size()), k = static_cast<double>(tree_[x].end - tree_[x].begin);
        work[x] += m * m * (k + 1.0);
        if (tree_[x].parent != kNoParent) work[tree_[x].parent] += work[x];
    }
    std::vector<std::uint32_t> branches;  // roots of the subtrees handed to threads
    std::vector<std::uint8_t> on_top(nodes, 0);
    {
        double total = 0.0;
        std::vector<std::uint32_t> frontier;
        for (std::size_t x = 0; x < nodes; ++x) {
            if (tree_[x].parent == kNoParent) frontier.push_back(static_cast<std::uint32_t>(x)), total += work[x];
        }
        const unsigned threads = cores();
        // Open the costliest branch until there are enough of them and none is too large.
        while (threads > 1 && !frontier.empty()) {
            auto big = std::max_element(frontier.begin(), frontier.end(), [&](std::uint32_t a, std::uint32_t b) { return work[a] < work[b]; });
            if (frontier.size() >= 4 * threads && work[*big] < total / (2.0 * threads)) break;
            if (children_[*big].empty() || work[*big] < 1e6) break;
            const std::uint32_t x = *big;
            frontier.erase(big);
            on_top[x] = 1;
            for (const std::uint32_t c : children_[x]) frontier.push_back(c);
        }
        branches = frontier;
        if (threads <= 1) {
            branches.clear();
            std::fill(on_top.begin(), on_top.end(), 1);
        }
    }
    std::atomic<bool> ok{true};
    if (!branches.empty()) {
        // Each subtree's nodes, children before parents, from the node order.
        std::vector<std::uint32_t> branch_of(nodes, kNone);
        for (std::size_t b = 0; b < branches.size(); ++b) branch_of[branches[b]] = static_cast<std::uint32_t>(b);
        std::vector<std::vector<std::uint32_t>> lists(branches.size());
        for (std::size_t x = nodes; x-- > 0;) {
            if (on_top[x]) continue;
            if (branch_of[x] == kNone) branch_of[x] = branch_of[tree_[x].parent];
            lists[branch_of[x]].push_back(static_cast<std::uint32_t>(x));
        }
        std::sort(branches.begin(), branches.end(), [&](std::uint32_t a, std::uint32_t b) { return work[a] > work[b]; });
        std::atomic<std::size_t> next{0};
        std::vector<std::size_t> by_cost(branches.size());
        std::iota(by_cost.begin(), by_cost.end(), 0);
        std::sort(by_cost.begin(), by_cost.end(), [&](std::size_t a, std::size_t b) { return work[lists[a].front()] > work[lists[b].front()]; });
        const auto run = [&] {
            std::vector<std::int32_t> where(n, -1);
            for (std::size_t q; ok && (q = next++) < by_cost.size();) {
                const std::vector<std::uint32_t>& list = lists[by_cost[q]];
                for (std::size_t i = list.size(); i-- > 0;) {
                    if (!factor_node(list[i], start, row, value, where, false)) {
                        ok = false;
                        break;
                    }
                }
            }
        };
        std::vector<std::thread> pool;
        const unsigned threads = std::min<unsigned>(cores(), static_cast<unsigned>(branches.size()));
        for (unsigned t = 1; t < threads; ++t) pool.emplace_back(run);
        run();
        for (std::thread& t : pool) t.join();
    }
    if (!ok) return false;
    std::vector<std::int32_t> where(n, -1);
    for (std::size_t x = 0; x < nodes; ++x) {
        if (on_top[x] && !factor_node(x, start, row, value, where, true)) return false;
    }
    return true;
}

bool FrontalCholesky::factor_node(std::size_t x, const std::vector<std::size_t>& start, const std::vector<std::uint32_t>& row,
                                  const std::vector<double>& value, std::vector<std::int32_t>& where, bool threads) {
    Front& front = fronts_[x];
    const Node& node = tree_[x];
    const std::size_t m = front.rows.size(), k = node.end - node.begin;
    for (std::size_t i = 0; i < m; ++i) where[front.rows[i]] = static_cast<std::int32_t>(i);
    std::vector<double> F(m * m, 0.0);
    for (std::uint32_t v = node.begin; v < node.end; ++v) {
        const std::size_t c = static_cast<std::size_t>(where[v]);
        for (std::size_t p = start[v]; p < start[v + 1]; ++p) F[c * m + static_cast<std::size_t>(where[row[p]])] += value[p];
    }
    for (const std::uint32_t child : children_[x]) {
        Front& cf = fronts_[child];
        const std::size_t own = tree_[child].end - tree_[child].begin, u = cf.rows.size() - own;
        for (std::size_t jj = 0; jj < u; ++jj) {
            const std::size_t c = static_cast<std::size_t>(where[cf.rows[own + jj]]);
            for (std::size_t ii = jj; ii < u; ++ii) F[c * m + static_cast<std::size_t>(where[cf.rows[own + ii]])] += cf.update[jj * u + ii];
        }
        std::vector<double>().swap(cf.update);
    }
    for (std::size_t i = 0; i < m; ++i) where[front.rows[i]] = -1;
    // Blocked partial Cholesky of the first k columns; the rest becomes the update for the parent.
    const std::size_t kPanel = threads ? 96 : 48;
    std::vector<double> packed;
    for (std::size_t j0 = 0; j0 < k; j0 += kPanel) {
        const std::size_t j1 = std::min(k, j0 + kPanel);
        // The panel itself, in strips of 8 columns: each strip by columns, then the panel's later
        // columns updated from it with the blocked kernel.
        for (std::size_t s0 = j0; s0 < j1; s0 += 8) {
            const std::size_t s1 = std::min(j1, s0 + 8);
            for (std::size_t j = s0; j < s1; ++j) {
                double* col = F.data() + j * m;
                const double d = col[j];
                if (!(d > 0.0) || !std::isfinite(d)) return false;
                const double l = std::sqrt(d);
                col[j] = l;
                const double inv = 1.0 / l;
                for (std::size_t i = j + 1; i < m; ++i) col[i] *= inv;
                for (std::size_t c = j + 1; c < s1; ++c) {
                    const double s = col[c];
                    if (s == 0.0) continue;
                    double* target = F.data() + c * m;
                    for (std::size_t i = c; i < m; ++i) target[i] -= s * col[i];
                }
            }
            if (s1 < j1) {
                pack_panel(F.data(), m, s0, s1, s1, packed);
                trailing_update(F.data(), m, s1, s1 - s0, packed.data(), 0, (j1 - s1 + 3) / 4, j1);
            }
        }
        if (j1 >= m) continue;
        pack_panel(F.data(), m, j0, j1, j1, packed);
        const std::size_t blocks = (m - j1 + 3) / 4;
        const unsigned parts = threads && blocks > 96 ? std::min<unsigned>(cores(), static_cast<unsigned>(blocks / 48)) : 1;
        if (parts <= 1) {
            trailing_update(F.data(), m, j1, j1 - j0, packed.data(), 0, blocks, m);
        } else {
            // Column blocks split so each part has about the same work (the triangle below each), in
            // whole groups of four.
            std::vector<std::size_t> cut{0};
            const double total = 0.5 * static_cast<double>(blocks) * static_cast<double>(blocks + 1);
            double done = 0.0;
            for (std::size_t cb = 0; cb < blocks; cb += 4) {
                for (std::size_t q = cb; q < cb + 4 && q < blocks; ++q) done += static_cast<double>(blocks - q);
                if (cut.size() < parts && done >= total * static_cast<double>(cut.size()) / parts) cut.push_back(std::min(blocks, cb + 4));
            }
            if (cut.back() != blocks) cut.push_back(blocks);
            std::vector<std::thread> pool;
            for (std::size_t p = 1; p + 1 < cut.size(); ++p) {
                pool.emplace_back([&, p] { trailing_update(F.data(), m, j1, j1 - j0, packed.data(), cut[p], cut[p + 1], m); });
            }
            trailing_update(F.data(), m, j1, j1 - j0, packed.data(), cut[0], cut[1], m);
            for (std::thread& t : pool) t.join();
        }
    }
    front.L.assign(F.begin(), F.begin() + static_cast<std::ptrdiff_t>(m * k));
    const std::size_t u = m - k;
    front.update.resize(u * u);
    for (std::size_t jj = 0; jj < u; ++jj) {
        for (std::size_t ii = jj; ii < u; ++ii) front.update[jj * u + ii] = F[(k + jj) * m + k + ii];
    }
    return true;
}

void FrontalCholesky::solve(std::vector<double>& b) const {
    for (std::size_t x = 0; x < tree_.size(); ++x) {
        const Front& f = fronts_[x];
        const std::size_t m = f.rows.size(), k = tree_[x].end - tree_[x].begin;
        for (std::size_t j = 0; j < k; ++j) {
            const double* col = f.L.data() + j * m;
            const double y = b[f.rows[j]] /= col[j];
            for (std::size_t i = j + 1; i < m; ++i) b[f.rows[i]] -= col[i] * y;
        }
    }
    for (std::size_t x = tree_.size(); x-- > 0;) {
        const Front& f = fronts_[x];
        const std::size_t m = f.rows.size(), k = tree_[x].end - tree_[x].begin;
        for (std::size_t j = k; j-- > 0;) {
            const double* col = f.L.data() + j * m;
            double sum = b[f.rows[j]];
            for (std::size_t i = j + 1; i < m; ++i) sum -= col[i] * b[f.rows[i]];
            b[f.rows[j]] = sum / col[j];
        }
    }
}

}  // namespace shapeword::ops::detail

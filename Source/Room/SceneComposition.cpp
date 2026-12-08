#include "Room/SceneComposition.h"

#include <algorithm>
#include <functional>
#include <numeric>
#include <queue>
#include <utility>

namespace schuimm::room {

float depthLineOffset(std::span<const Vec2> points, float localX) noexcept
{
    if (points.empty()) return 0.0f;
    if (localX <= points.front().x) return points.front().y;
    if (localX >= points.back().x) return points.back().y;
    const auto upper = std::ranges::upper_bound(points, localX, {}, &Vec2::x);
    const Vec2 b = *upper;
    const Vec2 a = *(upper - 1);
    const auto ax = static_cast<double>(a.x);
    const auto ay = static_cast<double>(a.y);
    const double t = (static_cast<double>(localX) - ax) / (static_cast<double>(b.x) - ax);
    return static_cast<float>(ay + t * (static_cast<double>(b.y) - ay));
}

namespace {

bool overlaps(const std::optional<RectF>& a, const std::optional<RectF>& b) noexcept
{
    return a && b && a->x < b->x + b->width && b->x < a->x + a->width && a->y < b->y + b->height &&
           b->y < a->y + a->height;
}

// The boundary of a line entry at a screen x.
float boundaryAt(const SceneEntry& entry, double screenX) noexcept
{
    const double x = (screenX - static_cast<double>(entry.screenOffset)) / static_cast<double>(entry.screenScale);
    return entry.depth + depthLineOffset(entry.line, static_cast<float>(x - static_cast<double>(entry.lineOriginX)));
}

double toScreen(const SceneEntry& entry, float x) noexcept
{
    return static_cast<double>(x) * static_cast<double>(entry.screenScale) + static_cast<double>(entry.screenOffset);
}

// The strongly connected components of the nodes still `pending`, over `edges` (Tarjan,
// iterative). Each component's members are in ascending node order.
std::vector<std::vector<std::size_t>> components(const std::vector<std::vector<std::size_t>>& edges,
                                                 const std::vector<bool>& pending)
{
    const std::size_t n = edges.size();
    constexpr std::size_t unvisited = static_cast<std::size_t>(-1);
    std::vector<std::size_t> index(n, unvisited), low(n, 0);
    std::vector<bool> onStack(n, false);
    std::vector<std::size_t> stack;
    std::vector<std::vector<std::size_t>> result;
    std::size_t next = 0;
    struct Frame {
        std::size_t node;
        std::size_t edge;
    };
    for (std::size_t root = 0; root < n; ++root) {
        if (!pending[root] || index[root] != unvisited) continue;
        std::vector<Frame> frames{{root, 0}};
        index[root] = low[root] = next++;
        stack.push_back(root);
        onStack[root] = true;
        while (!frames.empty()) {
            Frame& frame = frames.back();
            const std::size_t v = frame.node;
            if (frame.edge < edges[v].size()) {
                const std::size_t w = edges[v][frame.edge++];
                if (!pending[w]) continue;
                if (index[w] == unvisited) {
                    index[w] = low[w] = next++;
                    stack.push_back(w);
                    onStack[w] = true;
                    frames.push_back({w, 0});
                } else if (onStack[w]) {
                    low[v] = std::min(low[v], index[w]);
                }
                continue;
            }
            if (low[v] == index[v]) {
                std::vector<std::size_t> component;
                std::size_t w = 0;
                do {
                    w = stack.back();
                    stack.pop_back();
                    onStack[w] = false;
                    component.push_back(w);
                } while (w != v);
                std::ranges::sort(component);
                result.push_back(std::move(component));
            }
            frames.pop_back();
            if (!frames.empty()) low[frames.back().node] = std::min(low[frames.back().node], low[v]);
        }
    }
    return result;
}

} // namespace

SceneComposition composeScene(std::span<const SceneEntry> entries)
{
    SceneComposition result;
    const std::size_t n = entries.size();
    // The baseline: by depth, then sequence (then index, for equal sequences).
    std::vector<std::size_t> baseline(n);
    std::iota(baseline.begin(), baseline.end(), std::size_t{0});
    std::ranges::sort(baseline, [&](std::size_t a, std::size_t b) {
        const SceneEntry& l = entries[a];
        const SceneEntry& r = entries[b];
        if (l.depth != r.depth) return l.depth < r.depth;
        if (l.sequence != r.sequence) return l.sequence < r.sequence;
        return a < b;
    });
    const bool anyLine = std::ranges::any_of(entries, [](const SceneEntry& e) { return !e.line.empty(); });
    if (!anyLine) {
        result.order = std::move(baseline);
        return result;
    }

    // Work in baseline positions: node p is entries[baseline[p]].
    std::vector<std::size_t> position(n);
    for (std::size_t p = 0; p < n; ++p) position[baseline[p]] = p;
    std::vector<std::vector<std::size_t>> after(n); // after[p]: nodes that must be drawn after p.
    const auto require = [&](std::size_t behind, std::size_t front) { after[position[behind]].push_back(position[front]); };
    // Ties (equal depths, equal boundaries) follow the baseline, but only where nothing else
    // decides: they are added after the required constraints, and only if they close no cycle.
    std::vector<std::pair<std::size_t, std::size_t>> ties; // (behind, front), in baseline positions.
    const auto tie = [&](std::size_t a, std::size_t b) {
        ties.emplace_back(std::min(position[a], position[b]), std::max(position[a], position[b]));
    };
    // Scalar entries: the deeper one in front; equal depths are a tie.
    const auto byDepth = [&](std::size_t a, std::size_t b) {
        if (entries[a].depth < entries[b].depth) require(a, b);
        else if (entries[b].depth < entries[a].depth) require(b, a);
        else tie(a, b);
    };
    for (std::size_t i = 0; i < n; ++i) {
        const SceneEntry& line = entries[i];
        if (line.line.empty()) continue;
        for (std::size_t j = 0; j < n; ++j) {
            if (j == i) continue;
            const SceneEntry& other = entries[j];
            if (!other.line.empty() && j < i) continue; // That pair was compared from j.
            if (!overlaps(line.bounds, other.bounds)) continue;
            float mine = 0.0f;
            float theirs = 0.0f;
            if (other.line.empty()) {
                mine = boundaryAt(line, static_cast<double>(other.sampleX));
                theirs = other.depth;
            } else {
                const double start = std::max(toScreen(line, line.lineOriginX + line.line.front().x),
                                              toScreen(other, other.lineOriginX + other.line.front().x));
                const double end = std::min(toScreen(line, line.lineOriginX + line.line.back().x),
                                            toScreen(other, other.lineOriginX + other.line.back().x));
                const double x = (start + end) / 2.0;
                mine = boundaryAt(line, x);
                theirs = boundaryAt(other, x);
            }
            if (theirs > mine) require(i, j);
            else if (theirs < mine) require(j, i);
            else tie(i, j);
        }
    }
    // Overlapping scalar entries keep their baseline order explicitly: a line constrains each of
    // them, and the sort's preference alone could put a deeper one in front of a shallower one.
    // A sweep over the bounds sorted by left edge visits only the pairs that can overlap.
    std::vector<std::size_t> scalars;
    for (std::size_t i = 0; i < n; ++i) {
        if (entries[i].line.empty() && entries[i].bounds) scalars.push_back(i);
    }
    std::ranges::sort(scalars, [&](std::size_t a, std::size_t b) {
        if (entries[a].bounds->x != entries[b].bounds->x) return entries[a].bounds->x < entries[b].bounds->x;
        return a < b;
    });
    for (std::size_t k = 0; k < scalars.size(); ++k) {
        const RectF& left = *entries[scalars[k]].bounds;
        for (std::size_t m = k + 1; m < scalars.size() && entries[scalars[m]].bounds->x < left.x + left.width; ++m) {
            if (overlaps(entries[scalars[k]].bounds, entries[scalars[m]].bounds)) byDepth(scalars[k], scalars[m]);
        }
    }
    for (auto& edges : after) {
        std::ranges::sort(edges);
        const auto [first, last] = std::ranges::unique(edges);
        edges.erase(first, last);
    }

    // Break the cycles: each strongly connected group loses the constraints from inside it into
    // its member that comes first in the baseline, until no group is left. Every round removes at
    // least one constraint, so this ends.
    const std::vector<bool> all(n, true);
    for (bool first = true;; first = false) {
        bool broken = false;
        for (const auto& group : components(after, all)) {
            if (group.size() < 2) continue;
            broken = true;
            const std::size_t member = group.front();
            for (std::size_t p : group) {
                std::erase(after[p], member);
            }
            if (first) {
                std::vector<std::size_t> members;
                for (std::size_t p : group) members.push_back(baseline[p]);
                std::ranges::sort(members);
                result.cycles.push_back(std::move(members));
            }
        }
        if (!broken) break;
    }
    std::ranges::sort(result.cycles);

    // The ties, in baseline order, each unless its front already reaches its behind.
    std::ranges::sort(ties);
    ties.erase(std::ranges::unique(ties).begin(), ties.end());
    std::vector<std::size_t> visited(n, 0);
    std::size_t visit = 0;
    std::vector<std::size_t> stack;
    const auto reaches = [&](std::size_t from, std::size_t to) {
        ++visit;
        stack.assign(1, from);
        visited[from] = visit;
        while (!stack.empty()) {
            const std::size_t p = stack.back();
            stack.pop_back();
            if (p == to) return true;
            for (std::size_t q : after[p]) {
                if (visited[q] != visit) {
                    visited[q] = visit;
                    stack.push_back(q);
                }
            }
        }
        return false;
    };
    for (const auto& [behind, front] : ties) {
        if (std::ranges::find(after[behind], front) == after[behind].end() && !reaches(front, behind)) {
            after[behind].push_back(front);
        }
    }

    // A stable topological sort: always the ready node that comes first in the baseline.
    std::vector<std::size_t> indegree(n, 0);
    for (const auto& edges : after) {
        for (std::size_t q : edges) ++indegree[q];
    }
    std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<>> ready;
    for (std::size_t p = 0; p < n; ++p) {
        if (indegree[p] == 0) ready.push(p);
    }
    result.order.reserve(n);
    while (!ready.empty()) {
        const std::size_t p = ready.top();
        ready.pop();
        result.order.push_back(baseline[p]);
        for (std::size_t q : after[p]) {
            if (--indegree[q] == 0) ready.push(q);
        }
    }
    return result;
}

} // namespace schuimm::room

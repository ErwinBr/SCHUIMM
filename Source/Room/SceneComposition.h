#pragma once

// The order of a scene's artwork, back to front (Rooms.md, "Depth and composition"). Pure: no
// room, graphics or script types, so it is tested on its own.
//
// Every entry has a scalar depth (greater is in front) and a sequence (its baseline tie-breaker:
// lower is behind). Without depth lines the order is the baseline: by depth, then sequence.
//
// An entry with a depth line has a position-dependent boundary instead of one depth: its points
// are local (x relative to the entry's line origin, y relative to its depth, the reference
// depth), interpolated linearly and clamped to the end points. Entries whose bounds overlap a
// line entry get a required constraint against it:
//   * a scalar entry is compared at its sample x: in front of the line if its depth is greater
//     than the boundary there, behind if less, and left to the baseline if equal;
//   * two line entries are compared at the middle of the x range their lines share (or of the
//     gap between them): the greater boundary is in front; equal is left to the baseline.
// The constraints are resolved by a stable topological sort that always takes the ready entry
// that comes first in the baseline. Constraints that contradict each other (a cycle) are broken
// deterministically: the cycle (a strongly connected group with no constraint from outside) loses
// the constraints into its member that comes first in the baseline, and the group is reported.
// Constraints outside the cycle are kept.
//
// Cost: the baseline sort, plus O(L·N) bound tests for L line entries among N, and the sort of
// at most that many constraints.

#include "Core/Common/Geometry.h"

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

namespace schuimm::room {

inline constexpr std::size_t maxDepthLinePoints = 256;

// The boundary offset of a depth line at a local x: linear between points, clamped beyond the
// ends. `points` has at least two points with strictly increasing x.
[[nodiscard]] float depthLineOffset(std::span<const Vec2> points, float localX) noexcept;

struct SceneEntry {
    float depth = 0.0f;
    std::size_t sequence = 0;
    std::span<const Vec2> line{}; // Empty: a scalar entry.
    float lineOriginX = 0.0f;      // The x that the line's local x is relative to.
    float sampleX = 0.0f;          // Where a scalar entry is compared against a line.
    std::optional<RectF> bounds{}; // Conservative; none: never constrained.
};

struct SceneComposition {
    std::vector<std::size_t> order;               // Indices into the entries, back to front.
    std::vector<std::vector<std::size_t>> cycles; // Each broken cycle's members, by index, sorted.
};

[[nodiscard]] SceneComposition composeScene(std::span<const SceneEntry> entries);

} // namespace schuimm::room

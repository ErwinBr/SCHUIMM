// Scene composition (Room/SceneComposition.h): the baseline depth order, depth lines, the
// constraints they make with overlapping artwork, and the deterministic cycle fallback.

#include "TestFramework.h"

#include "Room/SceneComposition.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

using namespace schuimm;
using namespace schuimm::room;

namespace {

SceneEntry scalar(float depth, std::size_t sequence, float x, RectF bounds = {0, 0, 1000, 1000})
{
    SceneEntry entry;
    entry.depth = depth;
    entry.sequence = sequence;
    entry.sampleX = x;
    entry.bounds = bounds;
    return entry;
}

SceneEntry lined(float depth, std::size_t sequence, float originX, std::span<const Vec2> points,
                 RectF bounds = {0, 0, 1000, 1000})
{
    SceneEntry entry = scalar(depth, sequence, originX, bounds);
    entry.line = points;
    entry.lineOriginX = originX;
    return entry;
}

bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

} // namespace

SCHUIMM_TEST(Composition_BaselineSortsByDepthThenSequence)
{
    const std::vector<SceneEntry> entries{scalar(50, 3, 0), scalar(-20, 4, 0), scalar(50, 1, 0), scalar(10, 0, 0),
                                          scalar(50, 1, 0)};
    const auto composed = composeScene(entries);
    // Negative depths are behind; equal depths by sequence, then by index.
    CHECK(composed.order == (std::vector<std::size_t>{1, 3, 2, 4, 0}));
    CHECK(composed.cycles.empty());
    CHECK(composeScene({}).order.empty());
}

SCHUIMM_TEST(Composition_DepthLinesInterpolateAndClamp)
{
    // The example of Rooms.md: reference depth 500 at x 400.
    const std::array<Vec2, 4> counter{Vec2{0, 0}, Vec2{150, 60}, Vec2{300, 100}, Vec2{450, 30}};
    CHECK(near(500 + depthLineOffset(counter, 0), 500));
    CHECK(near(500 + depthLineOffset(counter, 150), 560));
    CHECK(near(500 + depthLineOffset(counter, 300), 600));
    CHECK(near(500 + depthLineOffset(counter, 450), 530));
    CHECK(near(500 + depthLineOffset(counter, 75), 530));   // Halfway along the first segment.
    CHECK(near(500 + depthLineOffset(counter, 375), 565));  // Halfway along the last.
    CHECK(near(500 + depthLineOffset(counter, -40), 500));  // Clamped to the first point.
    CHECK(near(500 + depthLineOffset(counter, 9000), 530)); // Clamped to the last.
    const std::array<Vec2, 2> diagonal{Vec2{0, 0}, Vec2{200, 100}};
    CHECK(near(depthLineOffset(diagonal, 50), 25));
}

SCHUIMM_TEST(Composition_ActorsAtOneYOnEitherSideOfADiagonal)
{
    // A railing from (0, 100) to (200, 200); two actors at y 150, at x 50 and x 150.
    const std::array<Vec2, 2> railing{Vec2{0, 0}, Vec2{200, 100}};
    const std::vector<SceneEntry> entries{lined(100, 0, 0, railing), scalar(150, 1, 50), scalar(150, 2, 150)};
    const auto composed = composeScene(entries);
    // At x 50 the boundary is 125 (the actor is in front); at x 150 it is 175 (behind).
    CHECK(composed.order == (std::vector<std::size_t>{2, 0, 1}));
    CHECK(composed.cycles.empty());

    // Moving the railing translates the boundary: 200 to the right, its x 150 is now local -50.
    std::vector<SceneEntry> moved = entries;
    moved[0].lineOriginX = 200;
    CHECK(composeScene(moved).order == (std::vector<std::size_t>{0, 1, 2})); // Both in front (boundary 100).
    // Raising the reference depth shifts the whole boundary: both actors are behind it.
    moved[0].depth = 160;
    CHECK(composeScene(moved).order == (std::vector<std::size_t>{1, 2, 0}));
}

SCHUIMM_TEST(Composition_OnlyOverlappingArtworkIsConstrained)
{
    const std::array<Vec2, 2> railing{Vec2{0, 0}, Vec2{200, 100}};
    // The far actor's artwork does not touch the railing's: the baseline decides.
    const std::vector<SceneEntry> entries{lined(100, 0, 0, railing, {0, 0, 200, 100}), scalar(150, 1, 150, {300, 0, 20, 40}),
                                          scalar(150, 2, 150, {140, 60, 20, 40})};
    // The near one (x 150) must be behind the railing (175 there). The far one is free; the sort
    // takes it as soon as it is ready, which is visually the same: nothing it covers overlaps.
    const auto composed = composeScene(entries);
    CHECK(composed.order == (std::vector<std::size_t>{1, 2, 0}));
    // Entries without bounds (nothing drawn, no picking geometry) are never constrained.
    std::vector<SceneEntry> unbounded = entries;
    unbounded[2].bounds.reset();
    CHECK(composeScene(unbounded).order == (std::vector<std::size_t>{0, 1, 2}));
}

SCHUIMM_TEST(Composition_EqualBoundariesKeepTheBaseline)
{
    const std::array<Vec2, 2> flat{Vec2{0, 0}, Vec2{100, 0}};
    const std::vector<SceneEntry> entries{scalar(100, 0, 50), lined(100, 1, 0, flat)};
    CHECK(composeScene(entries).order == (std::vector<std::size_t>{0, 1}));
    const std::vector<SceneEntry> swapped{scalar(100, 1, 50), lined(100, 0, 0, flat)};
    CHECK(composeScene(swapped).order == (std::vector<std::size_t>{1, 0}));
}

SCHUIMM_TEST(Composition_OverlappingDepthLines)
{
    // A flat counter at 100 over x 0..100, and a ramp over x 50..150 from 120 down to 80. They share
    // x 50..100; at its middle (75) the counter is at 100 and the ramp at 110: the ramp is in front,
    // although the baseline (sequence) puts it first.
    const std::array<Vec2, 2> counter{Vec2{0, 0}, Vec2{100, 0}};
    const std::array<Vec2, 2> ramp{Vec2{0, 20}, Vec2{100, -20}};
    const std::vector<SceneEntry> entries{lined(100, 1, 0, counter), lined(100, 0, 50, ramp)};
    const auto composed = composeScene(entries);
    CHECK(composed.order == (std::vector<std::size_t>{0, 1}));
    CHECK(composed.cycles.empty());

    // Several actors against both lines at once.
    std::vector<SceneEntry> crowd = entries;
    crowd.push_back(scalar(105, 2, 20));  // In front of the counter (100); the ramp is at 120 here.
    crowd.push_back(scalar(105, 3, 140)); // Ramp at 84: in front; the counter's end is 100: in front.
    crowd.push_back(scalar(95, 4, 20));   // Behind both.
    const auto ordered = composeScene(crowd);
    CHECK(ordered.cycles.empty());
    const auto at = [&](std::size_t entry) {
        return static_cast<std::size_t>(std::ranges::find(ordered.order, entry) - ordered.order.begin());
    };
    CHECK(at(0) < at(1));
    CHECK(at(0) < at(2) && at(2) < at(1));
    CHECK(at(0) < at(3) && at(1) < at(3));
    CHECK(at(4) < at(0) && at(4) < at(1));
}

SCHUIMM_TEST(Composition_ContradictionsFallBackDeterministically)
{
    // P2 (boundary 2x) is behind P1 (flat 120) where they are compared (x 50: 100 < 120); the
    // actor at x 90, depth 150, is in front of P1 (120) but behind P2 (180): a cycle.
    const std::array<Vec2, 2> flat{Vec2{0, 0}, Vec2{100, 0}};
    const std::array<Vec2, 2> slope{Vec2{0, -100}, Vec2{100, 100}};
    std::vector<SceneEntry> entries{lined(120, 0, 0, flat), lined(100, 1, 0, slope), scalar(150, 2, 90)};
    // Bystanders: one far away; one at x 50 between P2 (100) and P1 (120), which joins the cycle
    // (P2 -> it -> P1); and one behind both lines, whose constraints are outside the cycle.
    entries.push_back(scalar(500, 3, 900, {900, 900, 10, 10}));
    entries.push_back(scalar(110, 4, 50));
    entries.push_back(scalar(90, 5, 50));
    const auto composed = composeScene(entries);
    // Baseline: 5 (90), P2 (100), 4 (110), P1 (120), actor (150), far (500). The cycle loses the
    // constraints from inside it into its first member in the baseline, P2 (the actor's); every
    // other constraint holds, including 5 behind P2.
    CHECK(composed.order == (std::vector<std::size_t>{5, 1, 4, 0, 2, 3}));
    REQUIRE(composed.cycles.size() == 1);
    CHECK(composed.cycles[0] == (std::vector<std::size_t>{0, 1, 2, 4}));
    // The same input gives the same order every time.
    for (int i = 0; i < 3; ++i) CHECK(composeScene(entries).order == composed.order);
}

SCHUIMM_TEST(SceneComposition_EntriesAreComparedWhereTheyAreSeen)
{
    // A line whose boundary is depth + x over x 0–100, seen at twice the scale (zoom factor):
    // the scalar entry at screen x 100 sees the line at its x 50 (boundary 50), not 100.
    const std::array<Vec2, 2> diagonal{Vec2{0, 0}, Vec2{100, 100}};
    std::vector<SceneEntry> entries{lined(0.0f, 0, 0.0f, diagonal), scalar(70.0f, 1, 100.0f)};
    CHECK(composeScene(entries).order == (std::vector<std::size_t>{1, 0})); // Same scale: 70 < 100, behind.
    entries[0].screenScale = 2.0f;
    CHECK(composeScene(entries).order == (std::vector<std::size_t>{0, 1})); // 70 > 50: in front.
    entries[0].screenOffset = -100.0f; // Screen x 100 is now the line's x 100 again.
    CHECK(composeScene(entries).order == (std::vector<std::size_t>{1, 0}));
}

// --- Review follow-up: overlapping scalar entries keep their order around a line ------------------

SCHUIMM_TEST(Composition_ScalarEntriesKeepTheirOrderAroundALine)
{
    // A (depth 100) and B (200) overlap; the line L (reference 300, boundary 50) touches only A
    // and is behind it. A must stay behind B: L, A, B. Ordering by the baseline preference alone
    // drew B, L, A, with A over B.
    const std::array<Vec2, 2> low{Vec2{0, -250}, Vec2{100, -250}};
    const std::vector<SceneEntry> entries{scalar(100, 0, 0, {0, 0, 10, 10}), scalar(200, 1, 5, {5, 0, 10, 10}),
                                          lined(300, 2, 0, low, {-20, 0, 22, 10})};
    const auto composed = composeScene(entries);
    CHECK(composed.order == (std::vector<std::size_t>{2, 0, 1}));
    CHECK(composed.cycles.empty());
    // Apart, A and B are not constrained: the baseline preference decides, as before.
    std::vector<SceneEntry> apart = entries;
    apart[1].bounds = RectF{50, 0, 10, 10};
    CHECK(composeScene(apart).order == (std::vector<std::size_t>{1, 2, 0}));
}

SCHUIMM_TEST(Composition_EqualScalarDepthsKeepTheirSequenceAroundALine)
{
    // C and D at one depth overlap; C comes first by sequence. The line is behind C only.
    const std::array<Vec2, 2> low{Vec2{0, -150}, Vec2{100, -150}};
    const std::vector<SceneEntry> entries{scalar(100, 0, 0, {0, 0, 10, 10}), scalar(100, 1, 5, {5, 0, 10, 10}),
                                          lined(200, 2, 0, low, {-20, 0, 22, 10})};
    CHECK(composeScene(entries).order == (std::vector<std::size_t>{2, 0, 1}));
}

SCHUIMM_TEST(Composition_ScalarOverlapsJoinCycles)
{
    // A (100) is behind B (200); B is behind the line where B stands (boundary 250 at x 8); the
    // line is behind A where A stands (boundary 50 at x 0): A -> B -> L -> A. The cycle loses the
    // constraint into A, its first member in the baseline, and is reported.
    const std::array<Vec2, 2> slope{Vec2{0, -250}, Vec2{10, 0}};
    const std::vector<SceneEntry> entries{scalar(100, 0, 0, {0, 0, 10, 10}), scalar(200, 1, 8, {5, 0, 10, 10}),
                                          lined(300, 2, 0, slope, {0, 0, 20, 10})};
    const auto composed = composeScene(entries);
    CHECK(composed.order == (std::vector<std::size_t>{0, 1, 2}));
    REQUIRE(composed.cycles.size() == 1);
    CHECK(composed.cycles[0] == (std::vector<std::size_t>{0, 1, 2}));
    for (int i = 0; i < 3; ++i) CHECK(composeScene(entries).order == composed.order);
}

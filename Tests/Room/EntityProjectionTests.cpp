// Entity projection and appearance (Room/EntityProjection.h, Room/EntityAppearance.h): parallax
// per axis, exponential zoom factors, the camera-independent combination, artwork rotation and
// mirroring around the anchor, forward and inverse round trips, and the value checks.

#include "TestFramework.h"

#include "Room/EntityAppearance.h"
#include "Room/EntityProjection.h"
#include "Room/RoomInstance.h"

#include <cmath>
#include <limits>

using namespace schuimm;
using namespace schuimm::room;

namespace {

bool near(float a, float b, float tolerance = 1e-3f) { return std::fabs(a - b) <= tolerance; }
bool near(Vec2 a, Vec2 b, float tolerance = 1e-3f) { return near(a.x, b.x, tolerance) && near(a.y, b.y, tolerance); }

SceneView camera(Vec2 centre, float zoom)
{
    return SceneView{{640, 480}, centre, zoom, false};
}

} // namespace

SCHUIMM_TEST(EntityProjection_DefaultIsTheCameraAndIdentityViewIsRoomSpace)
{
    const SceneView view = camera({500, 300}, 2.0f);
    const Transform2D normal = sceneProjection(view);
    // screen = (room − centre)·zoom + viewport/2
    CHECK(near(normal.apply({500, 300}), {320, 240}));
    CHECK(near(normal.apply({510, 300}), {340, 240}));
    CHECK(sceneProjection(SceneView{}) == Transform2D::identity());
    CHECK(sceneProjection(SceneView{}, {0.3f, 2.0f}, 3.0f) == Transform2D::identity());
}

SCHUIMM_TEST(EntityProjection_ParallaxIsPerAxisAndReferencedToTheRoomOrigin)
{
    // At zoom 1 with the room origin at the screen's top-left, every parallax agrees.
    const SceneView origin = camera({320, 240}, 1.0f);
    for (const float p : {0.0f, 0.5f, 1.0f, 1.5f}) {
        CHECK(near(sceneProjection(origin, {p, p}).apply({100, 50}), {100, 50}));
    }
    // Moving the camera 100 right and 40 down moves the artwork by p times as much.
    const SceneView moved = camera({420, 280}, 1.0f);
    CHECK(near(sceneProjection(moved, {0.0f, 0.0f}).apply({100, 50}), {100, 50}));
    CHECK(near(sceneProjection(moved, {0.5f, 0.5f}).apply({100, 50}), {50, 30}));
    CHECK(near(sceneProjection(moved, {1.5f, 1.5f}).apply({100, 50}), {-50, -10}));
    CHECK(near(sceneProjection(moved, {0.5f, 0.0f}).apply({100, 50}), {50, 50})); // Axes are independent.
}

SCHUIMM_TEST(EntityProjection_ZoomFactorsScaleExponentially)
{
    const struct {
        float factor;
        float half;
        float twice;
    } table[] = {{0.0f, 1.0f, 1.0f}, {0.5f, 0.70711f, 1.41421f}, {1.0f, 0.5f, 2.0f}, {1.5f, 0.35355f, 2.82843f},
                 {2.0f, 0.25f, 4.0f}};
    for (const auto& row : table) {
        CHECK(near(effectiveZoom(0.5f, row.factor), row.half, 1e-4f));
        CHECK(near(effectiveZoom(1.0f, row.factor), 1.0f, 1e-6f));
        CHECK(near(effectiveZoom(2.0f, row.factor), row.twice, 1e-4f));
    }
    CHECK(effectiveZoom(64.0f, 4.0f) == maxEffectiveZoom);
    CHECK(effectiveZoom(0.05f, 4.0f) == minEffectiveZoom);

    // The zoom scales the displacement from the camera's zoom origin, not just the artwork.
    const SceneView zoomed = camera({320, 240}, 2.0f);
    const Transform2D half = sceneProjection(zoomed, {1, 1}, 0.5f);
    CHECK(near(half.a, 1.41421f) && near(half.d, 1.41421f));
    CHECK(near(half.apply({420, 240}), {320 + 141.421f, 240}));

    // Parallax 0 and zoom factor 0: independent of the camera.
    for (const SceneView& view : {camera({0, 0}, 0.25f), camera({900, -70}, 3.0f), camera({320, 240}, 1.0f)}) {
        CHECK(near(sceneProjection(view, {0, 0}, 0.0f).apply({37, 81}), {37, 81}));
    }
}

SCHUIMM_TEST(EntityProjection_PixelSnapRoundsOnlyTheTranslation)
{
    SceneView view = camera({100.3f, 50.6f}, 1.0f);
    view.pixelSnap = true;
    const Transform2D t = sceneProjection(view, {0.5f, 0.5f});
    CHECK(t.tx == std::round(t.tx) && t.ty == std::round(t.ty));
    CHECK(t.a == 1.0f);
}

SCHUIMM_TEST(EntityProjection_RotationAndMirroringKeepTheAnchor)
{
    const Vec2 anchor{200, 100};
    const Transform2D quarter = rotationAbout(anchor, 90.0f);
    CHECK(near(quarter.apply(anchor), anchor));
    CHECK(near(quarter.apply({210, 100}), {200, 110})); // Clockwise on screen (y down).
    CHECK(rotationAbout(anchor, 0.0f) == Transform2D::identity());

    const RectF art{190, 60, 40, 40}; // Pivot (10, 40): the anchor is on its bottom edge.
    const RectF flipped = mirrored(art, anchor, true, false);
    CHECK(near(flipped.x, 170) && near(flipped.y, 60) && flipped.width == 40.0f);
    const RectF upside = mirrored(art, anchor, false, true);
    CHECK(near(upside.y, 100));
    CHECK(near(mirrored(mirrored(art, anchor, true, true), anchor, true, true).x, art.x));

    const RectF bounds = transformedBounds(rotationAbout(anchor, 45.0f), RectF{190, 90, 20, 20});
    CHECK(near(bounds.width, 28.2843f) && near(bounds.height, 28.2843f));
    CHECK(near(bounds.x + bounds.width / 2, 200) && near(bounds.y + bounds.height / 2, 100));
}

SCHUIMM_TEST(EntityProjection_ForwardAndInverseRoundTrip)
{
    const Transform2D whole = sceneProjection(camera({812, 377}, 1.7f), {0.3f, 1.2f}, 0.6f) * rotationAbout({400, 300}, 33.0f);
    const auto inverse = whole.inverse();
    REQUIRE(inverse.has_value());
    for (const Vec2 p : {Vec2{0, 0}, Vec2{400, 300}, Vec2{-120, 950}}) {
        CHECK(near(inverse->apply(whole.apply(p)), p, 1e-2f));
    }
}

SCHUIMM_TEST(EntityAppearance_ValuesAreCheckedAndRotationsNormalized)
{
    CHECK(checkParallax({0.0f, -4.0f}).has_value());
    CHECK(!checkParallax({4.5f, 1.0f}).has_value());
    CHECK(!checkParallax({std::numeric_limits<float>::quiet_NaN(), 1.0f}).has_value());
    CHECK(checkZoomFactor(0.0f).has_value() && checkZoomFactor(4.0f).has_value());
    CHECK(!checkZoomFactor(-0.1f).has_value());
    CHECK(!checkZoomFactor(std::numeric_limits<float>::infinity()).has_value());
    CHECK(checkOpacity(0.0f).has_value() && checkOpacity(1.0f).has_value());
    CHECK(!checkOpacity(1.01f).has_value());
    CHECK(checkTint(0xFFCCCCFFu).has_value());
    CHECK(!checkTint(0xFFCCCC80u).has_value());

    const auto normalized = [](float degrees) { return normalizeRotation(degrees).value_or(-1.0f); };
    CHECK_EQ(normalized(-90.0f), 270.0f);
    CHECK_EQ(normalized(720.0f), 0.0f);
    CHECK_EQ(normalized(45.5f), 45.5f);
    CHECK(!std::signbit(normalized(-0.0f)));
    CHECK(!normalizeRotation(std::numeric_limits<float>::quiet_NaN()).has_value());
    CHECK(!normalizeRotation(2.0e6f).has_value());

    Appearance rotated;
    rotated.rotation = 30.0f;
    CHECK(checkAppearance(rotated, {.rotation = true}, "object 'sign'").has_value());
    const auto refused = checkAppearance(rotated, {.projection = true}, "actor 'hero'");
    REQUIRE(!refused.has_value());
    CHECK(refused.error().message.contains("actor 'hero': it cannot be rotated"));
    Appearance parallax;
    parallax.parallax = {0.5f, 1.0f};
    CHECK(!checkAppearance(parallax, {.rotation = true, .flip = true}, "interface object").has_value());
}

SCHUIMM_TEST(EntityAppearance_TextObjectsTurnButDoNotFlip)
{
    RoomObjectDefinition definition;
    definition.id = "label";
    definition.text = TextAppearance{};
    RoomObject label = RoomObject::create(definition, nullptr);
    Appearance next = label.appearance();
    next.rotation = 30.0f;
    CHECK(label.setAppearance(next).has_value());
    next.flipX = true;
    const auto refused = label.setAppearance(next);
    REQUIRE(!refused.has_value());
    CHECK(refused.error().code == ErrorCode::InvalidArgument);
    CHECK(refused.error().message.contains("it cannot be flipped"));
    CHECK_EQ(label.appearance().rotation, 30.0f);
    CHECK(!label.appearance().flipX);
}


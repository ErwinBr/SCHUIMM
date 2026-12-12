#include "Core/Common/Transform2D.h"
#include "TestFramework.h"

#include <cmath>
#include <limits>
#include <numbers>

using namespace schuimm;

namespace {
void checkPoint(Vec2 actual, Vec2 expected)
{
    CHECK_NEAR(actual.x, expected.x, 1e-4);
    CHECK_NEAR(actual.y, expected.y, 1e-4);
}
} // namespace

SCHUIMM_TEST(Transform2D_IdentityTranslationScale)
{
    checkPoint(Transform2D::identity().apply({3, 4}), {3, 4});
    checkPoint(Transform2D::translation({10, -2}).apply({3, 4}), {13, 2});
    checkPoint(Transform2D::scaling(2, 3).apply({3, 4}), {6, 12});
    checkPoint(Transform2D::translation({10, -2}).applyVector({3, 4}), {3, 4});
}

SCHUIMM_TEST(Transform2D_RotationIsClockwiseOnScreen)
{
    // y points down: a quarter turn moves +x onto +y (downwards), i.e. clockwise on screen.
    checkPoint(Transform2D::rotation(std::numbers::pi_v<float> / 2).apply({1, 0}), {0, 1});
    checkPoint(Transform2D::rotation(std::numbers::pi_v<float>).apply({1, 2}), {-1, -2});
}

SCHUIMM_TEST(Transform2D_CompositionReadsRightToLeft)
{
    const Transform2D t = Transform2D::translation({5, 0}) * Transform2D::scaling(2, 2);
    checkPoint(t.apply({1, 1}), {7, 2}); // scale first, then translate
    const Transform2D u = Transform2D::scaling(2, 2) * Transform2D::translation({5, 0});
    checkPoint(u.apply({1, 1}), {12, 2});
}

SCHUIMM_TEST(Transform2D_InverseRoundTrips)
{
    const Transform2D t = Transform2D::translation({-30, 12}) * Transform2D::rotation(0.7f) * Transform2D::scaling(2.5f, 0.5f);
    const auto inverse = t.inverse();
    REQUIRE(inverse.has_value());
    checkPoint(inverse->apply(t.apply({17, -4})), {17, -4});
    CHECK(approxEqual(*inverse * t, Transform2D::identity(), 1e-4f));
    CHECK(!Transform2D::scaling(0, 1).inverse().has_value());
}

// An inverse is returned only if it can be represented: finite float coefficients.
SCHUIMM_TEST(Transform2D_InverseRejectsWhatCannotBeRepresented)
{
    const float infinity = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(!(Transform2D{infinity, 0, 0, 1, 0, 0}.inverse().has_value()));
    CHECK(!(Transform2D{1, 0, 0, 1, nan, 0}.inverse().has_value()));
    CHECK(!(Transform2D{1, 0, 0, 1, 0, infinity}.inverse().has_value()));
    // A tiny determinant (1e-40, below float's normal range, whose float reciprocal is infinite):
    // computed in double, the inverse scale 1e20 is representable and returned...
    const auto tiny = Transform2D::scaling(1e-20f, 1e-20f).inverse();
    REQUIRE(tiny.has_value());
    CHECK(tiny->isFinite());
    CHECK(std::fabs(tiny->a / 1e20f - 1.0f) < 1e-5f);
    // ...but an inverse coefficient beyond the float range is not.
    CHECK(!Transform2D::scaling(1e-39f, 1.0f).inverse().has_value());
    CHECK(!(Transform2D{1e-20f, 0, 0, 1e-20f, 1e30f, 0}.inverse().has_value()));
    // Small but representable, negative and mirrored scales keep their exact inverses.
    const auto small = Transform2D::scaling(1e-6f, 2.0f).inverse();
    REQUIRE(small.has_value());
    CHECK(std::fabs(small->a - 1e6f) <= 1.0f);
    CHECK_EQ(small->d, 0.5f);
    const auto mirrored = (Transform2D::translation({10, 20}) * Transform2D::scaling(-2.0f, 3.0f)).inverse();
    REQUIRE(mirrored.has_value());
    checkPoint(mirrored->apply({4, 26}), {3, 2});
    CHECK(!Transform2D::scaling(0.0f, -3.0f).inverse().has_value());
    // Rotated and sheared transforms round trip as before.
    const Transform2D shear = Transform2D::scaling(2.0f, 0.5f) * Transform2D::rotation(0.3f) * Transform2D::translation({5, -7});
    const auto inverse = shear.inverse();
    REQUIRE(inverse.has_value());
    CHECK(approxEqual(*inverse * shear, Transform2D::identity(), 1e-5f));
    CHECK(shear.isFinite());
    CHECK(!(Transform2D{nan, 0, 0, 1, 0, 0}.isFinite()));
}

// A representable inverse can still overflow on a point: the review's case, a node rotated by
// -45 degrees with an x scale of 1e-38. Its inverse is finite, but in float the two products of
// (8, 8) overflow and cancel to NaN. Mapped in double, the point is exact enough and finite.
SCHUIMM_TEST(Transform2D_CheckedApplicationStaysFinite)
{
    const Transform2D thin = Transform2D::rotation(-0.785398163f) * Transform2D::scaling(1e-38f, 1.0f); // -45 degrees.
    const auto inverse = thin.inverse();
    REQUIRE(inverse.has_value());
    CHECK(inverse->isFinite());
    const auto point = inverse->applyChecked({8.0f, 8.0f});
    REQUIRE(point.has_value());
    CHECK(std::isfinite(point->x));
    CHECK(std::fabs(point->y - 11.3137f) < 0.001f);

    // Results beyond the float range, and non-finite inputs, are refused.
    CHECK(!(Transform2D{3e38f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f}).applyChecked({8.0f, 0.0f}).has_value());
    CHECK(!(Transform2D{3e38f, 0.0f, 3e38f, 1.0f, 0.0f, 0.0f}).applyChecked({1.0f, 1.0f}).has_value());
    CHECK(!Transform2D::identity().applyChecked({std::numeric_limits<float>::quiet_NaN(), 0.0f}).has_value());
    CHECK(!Transform2D::identity().applyChecked({0.0f, std::numeric_limits<float>::infinity()}).has_value());
    CHECK(!(Transform2D{1.0f, 0.0f, 0.0f, 1.0f, std::numeric_limits<float>::infinity(), 0.0f}).applyChecked({}).has_value());

    // Ordinary points map exactly as apply() does.
    const Transform2D ordinary = Transform2D::translation({3.0f, -2.0f}) * Transform2D::rotation(0.5f) *
                                 Transform2D::scaling(2.0f, 0.5f);
    for (const Vec2 p : {Vec2{0.0f, 0.0f}, Vec2{1.5f, -7.25f}, Vec2{1000.0f, 20.0f}}) {
        const auto checked = ordinary.applyChecked(p);
        REQUIRE(checked.has_value());
        CHECK(std::fabs(checked->x - ordinary.apply(p).x) < 1e-3f);
        CHECK(std::fabs(checked->y - ordinary.apply(p).y) < 1e-3f);
    }
}

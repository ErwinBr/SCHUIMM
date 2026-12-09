#include "Core/Common/Easing.h"
#include "TestFramework.h"

#include <array>
#include <cmath>
#include <limits>

using namespace schuimm;

namespace {

constexpr std::array<Easing, 4> easings{Easing::Linear, Easing::EaseIn, Easing::EaseOut, Easing::EaseInOut};

} // namespace

SCHUIMM_TEST(Easing_CurvesFollowTheirFormulas)
{
    // t, t^2, 1 - (1 - t)^2, and 2 t^2 / 1 - 2 (1 - t)^2 either side of 0.5.
    const std::array<double, 5> t{0.0, 0.25, 0.5, 0.75, 1.0};
    const std::array<double, 5> linear{0.0, 0.25, 0.5, 0.75, 1.0};
    const std::array<double, 5> in{0.0, 0.0625, 0.25, 0.5625, 1.0};
    const std::array<double, 5> out{0.0, 0.4375, 0.75, 0.9375, 1.0};
    const std::array<double, 5> inOut{0.0, 0.125, 0.5, 0.875, 1.0};
    for (std::size_t i = 0; i < t.size(); ++i) {
        CHECK_EQ(ease(Easing::Linear, t[i]), linear[i]);
        CHECK_EQ(ease(Easing::EaseIn, t[i]), in[i]);
        CHECK_EQ(ease(Easing::EaseOut, t[i]), out[i]);
        CHECK_EQ(ease(Easing::EaseInOut, t[i]), inOut[i]);
    }
}

SCHUIMM_TEST(Easing_EndpointsAreExactAndCurvesIncrease)
{
    for (const Easing easing : easings) {
        CHECK_EQ(ease(easing, 0.0), 0.0);
        CHECK_EQ(ease(easing, 1.0), 1.0);
        double previous = 0.0;
        for (int i = 1; i <= 10000; ++i) {
            const double value = ease(easing, i / 10000.0);
            CHECK(value >= previous);
            CHECK(value >= 0.0 && value <= 1.0);
            previous = value;
        }
    }
    // EASE_IN_OUT is continuous where its halves meet.
    CHECK_NEAR(ease(Easing::EaseInOut, std::nextafter(0.5, 0.0)), 0.5, 1e-12);
}

SCHUIMM_TEST(Easing_ProgressOutsideTheRangeIsClamped)
{
    for (const Easing easing : easings) {
        CHECK_EQ(ease(easing, -0.5), 0.0);
        CHECK_EQ(ease(easing, 1.5), 1.0);
        CHECK_EQ(ease(easing, std::numeric_limits<double>::infinity()), 1.0);
        CHECK_EQ(ease(easing, std::numeric_limits<double>::quiet_NaN()), 0.0);
    }
    CHECK(validEasing(3));
    CHECK(!validEasing(4));
}

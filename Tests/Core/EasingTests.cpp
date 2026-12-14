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

// Every build computes the same bits: the golden values below are the exactly rounded results
// of the documented formulas (with one rounding per fused multiply-add), chosen where a separate
// multiplication and addition would round differently. EasingContractionTests runs this file
// again with floating-point contraction forced (Tests/Core/CMakeLists.txt): both must agree.
SCHUIMM_TEST(Easing_EveryBuildComputesTheSameBits)
{
    struct Eased {
        Easing easing;
        double t;
        double expected;
    };
    const std::array<Eased, 8> eased{{
        {Easing::EaseOut, 0x1.e36d2e4da4f9cp-3, 0x1.aa5edb990dc97p-2},
        {Easing::EaseOut, 0x1.9b3aacc652ccap-2, 0x1.48a7fe3f6141fp-1},
        {Easing::EaseOut, 0x1.6332adb088368p-4, 0x1.53cc00f288f1ep-3},
        {Easing::EaseOut, 0x1.33739e80ec4d0p-2, 0x1.054bce34cc35fp-1},
        {Easing::EaseInOut, 0x1.eaff1a094290ep-1, 0x1.fe46da44b6587p-1},
        {Easing::EaseInOut, 0x1.46d4ac78f3acfp-1, 0x1.7a1059f1a590fp-1},
        {Easing::EaseInOut, 0x1.22ed938800636p-1, 0x1.41172f6561d63p-1},
        {Easing::EaseInOut, 0x1.3543c7b8b6cf3p-1, 0x1.5f726ccccb6c3p-1},
    }};
    for (const Eased& e : eased) CHECK_EQ(ease(e.easing, e.t), e.expected);

    struct Interpolated {
        double start;
        double destination;
        double progress;
        double expected;
    };
    const std::array<Interpolated, 4> interpolated{{
        {-0x1.66a9858364572p+7, 0x1.d43b5bbeb6520p+5, 0x1.cf026394b4c8dp-1, 0x1.1e27a9555fd39p+5},
        {-0x1.0f216c5d50addp+8, 0x1.092988a5c66a2p+8, 0x1.3b19e9b72ca17p-1, 0x1.d75eaeb835c0dp+5},
        {0x1.3ded8458b8338p+8, -0x1.9d2df33b914dap+7, 0x1.8804b1e4e2aacp-3, 0x1.b30de8d570bc5p+7},
        {-0x1.4a6ed63759e4dp+8, 0x1.1bbee48b8b2b8p+8, 0x1.736dfd7fa3c44p-2, -0x1.ae9f318f0578fp+6},
    }};
    for (const Interpolated& i : interpolated) CHECK_EQ(interpolate(i.start, i.destination, i.progress), i.expected);
}

SCHUIMM_TEST(Easing_ColourChannelsRoundInIntegers)
{
    // The review's case: #030303 to #000000, five sixths of the way (the 32-bit fraction is
    // floored, so the exact half is just below it): one defined step on every build.
    const double fiveSixths = 5.0 / 6.0;
    CHECK_EQ(interpolateChannel(3, 0, fiveSixths), 1);
    CHECK_EQ(interpolateChannel(0, 3, fiveSixths), 2);
    // Halves round away from the start: rising and falling alike.
    CHECK_EQ(interpolateChannel(0, 255, 0.5), 128);
    CHECK_EQ(interpolateChannel(255, 0, 0.5), 127);
    CHECK_EQ(interpolateChannel(1, 2, 0.5), 2);
    CHECK_EQ(interpolateChannel(2, 1, 0.5), 1);
    CHECK_EQ(interpolateChannel(10, 20, 0.25), 13); // 12.5
    CHECK_EQ(interpolateChannel(20, 10, 0.25), 17); // 17.5
    // Below half a step stays; the ends are exact.
    CHECK_EQ(interpolateChannel(0, 255, 1.0 / 512.0), 0);
    CHECK_EQ(interpolateChannel(0, 255, 0.0), 0);
    CHECK_EQ(interpolateChannel(0, 255, 1.0), 255);
    CHECK_EQ(interpolateChannel(255, 0, 1.0), 0);
    CHECK_EQ(interpolateChannel(200, 200, 0.7), 200);
    CHECK_EQ(interpolateChannel(7, 9, std::numeric_limits<double>::quiet_NaN()), 7);
    CHECK_EQ(interpolateChannel(7, 9, std::nextafter(1.0, 0.0)), 9);
    // Never beyond either end, monotonic both ways.
    int rising = 0;
    int falling = 255;
    for (int i = 0; i <= 4096; ++i) {
        const double progress = i / 4096.0;
        const int up = interpolateChannel(0, 255, progress);
        const int down = interpolateChannel(255, 0, progress);
        CHECK(up >= rising && up <= 255);
        CHECK(down <= falling && down >= 0);
        CHECK_EQ(up + down, 255); // Mirror images.
        rising = up;
        falling = down;
    }
}

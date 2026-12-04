#include "TestFramework.h"

#include "Core/Image/Image.h"
#include "Core/Image/ImageOperations.h"

#include <array>
#include <cstdlib>

using namespace schuimm;

SCHUIMM_TEST(Image_CreateLayout)
{
    const auto image = Image::create({3, 2});
    REQUIRE(image.has_value());
    CHECK_EQ(image->width(), 3);
    CHECK_EQ(image->height(), 2);
    CHECK(image->format() == PixelFormat::RGBA8);
    CHECK_EQ(bytesPerPixel(PixelFormat::RGBA8), std::size_t{4});
    CHECK_EQ(image->rowStride(), std::size_t{12});
    CHECK_EQ(image->pixels().size(), std::size_t{24});
    CHECK(!image->isEmpty());
    for (const std::uint8_t byte : image->pixels()) {
        CHECK_EQ(int{byte}, 0); // transparent black
    }
}

SCHUIMM_TEST(Image_RowAndPixelAccess)
{
    Image image = Image::create({3, 2}).value();
    auto p = image.pixel(2, 1);
    p[0] = 10;
    p[3] = 200;
    CHECK_EQ(image.row(1).size(), std::size_t{12});
    CHECK_EQ(int{image.row(1)[8]}, 10);
    CHECK_EQ(int{image.pixels()[1 * 12 + 2 * 4 + 3]}, 200);

    const Image copy = image; // deep copy
    image.pixel(2, 1)[0] = 99;
    CHECK_EQ(int{copy.pixel(2, 1)[0]}, 10);
}

SCHUIMM_TEST(Image_RejectsInvalidSizes)
{
    CHECK(!Image::create({0, 4}).has_value());
    CHECK(!Image::create({4, -1}).has_value());
    CHECK(!Image::create({Image::maxDimension + 1, 1}).has_value());
    CHECK(Image::create({Image::maxDimension, 1}).has_value());
    CHECK(Image().isEmpty());
}

namespace {

Image filled(Extent2D size, std::array<std::uint8_t, 4> rgba)
{
    Image image = Image::create(size).value();
    for (int y = 0; y < size.height; ++y) {
        for (int x = 0; x < size.width; ++x) {
            auto pixel = image.pixel(x, y);
            for (std::size_t i = 0; i < 4; ++i) pixel[i] = rgba[i];
        }
    }
    return image;
}

} // namespace

SCHUIMM_TEST(Image_UnpremultiplyRoundsAndClearsTransparentPixels)
{
    Image image = Image::create({3, 1}).value();
    const std::array<std::array<std::uint8_t, 4>, 3> premultiplied{{{64, 32, 0, 128}, {255, 0, 10, 255}, {9, 9, 9, 0}}};
    for (int x = 0; x < 3; ++x) {
        for (std::size_t i = 0; i < 4; ++i) image.pixel(x, 0)[i] = premultiplied[static_cast<std::size_t>(x)][i];
    }
    unpremultiply(image);
    const auto half = image.pixel(0, 0);
    CHECK_EQ(int{half[0]}, 128); // (64 * 255 + 64) / 128
    CHECK_EQ(int{half[1]}, 64);
    CHECK_EQ(int{half[2]}, 0);
    CHECK_EQ(int{half[3]}, 128);
    const auto opaque = image.pixel(1, 0);
    CHECK_EQ(int{opaque[0]}, 255);
    CHECK_EQ(int{opaque[2]}, 10);
    const auto clear = image.pixel(2, 0);
    for (std::size_t i = 0; i < 4; ++i) CHECK_EQ(int{clear[i]}, 0);
}

SCHUIMM_TEST(Image_AreaResizeAveragesCoveredPixels)
{
    // Left half red, right half blue: halving the width gives one pixel of each.
    Image source = filled({4, 2}, {255, 0, 0, 255});
    for (int y = 0; y < 2; ++y) {
        for (int x = 2; x < 4; ++x) {
            auto pixel = source.pixel(x, y);
            pixel[0] = 0;
            pixel[2] = 255;
        }
    }
    auto halved = resizeImageArea(source, {2, 1});
    REQUIRE(halved.has_value());
    CHECK(halved->size() == (Extent2D{2, 1}));
    CHECK_EQ(int{halved->pixel(0, 0)[0]}, 255);
    CHECK_EQ(int{halved->pixel(0, 0)[2]}, 0);
    CHECK_EQ(int{halved->pixel(1, 0)[2]}, 255);
    // One pixel of the whole: the average, purple.
    auto single = resizeImageArea(source, {1, 1});
    REQUIRE(single.has_value());
    CHECK(std::abs(int{single->pixel(0, 0)[0]} - 128) <= 1);
    CHECK(std::abs(int{single->pixel(0, 0)[2]} - 128) <= 1);
    CHECK_EQ(int{single->pixel(0, 0)[3]}, 255);
    // Fractional coverage (3 -> 2): the middle source pixel is shared.
    Image row = filled({3, 1}, {0, 0, 0, 255});
    row.pixel(1, 0)[0] = 255;
    auto shared = resizeImageArea(row, {2, 1});
    REQUIRE(shared.has_value());
    CHECK(std::abs(int{shared->pixel(0, 0)[0]} - 85) <= 1); // 1/3 of the middle in each half
    CHECK(std::abs(int{shared->pixel(1, 0)[0]} - 85) <= 1);
    // Transparent pixels do not bleed their colour: red over transparent green stays red.
    Image edge = filled({2, 1}, {255, 0, 0, 255});
    auto transparent = edge.pixel(1, 0);
    transparent[0] = 0;
    transparent[1] = 255;
    transparent[3] = 0;
    auto mixed = resizeImageArea(edge, {1, 1});
    REQUIRE(mixed.has_value());
    CHECK_EQ(int{mixed->pixel(0, 0)[0]}, 255);
    CHECK_EQ(int{mixed->pixel(0, 0)[1]}, 0);
    CHECK(std::abs(int{mixed->pixel(0, 0)[3]} - 128) <= 1);
    // Same size: unchanged; invalid sizes are errors.
    auto same = resizeImageArea(row, {3, 1});
    REQUIRE(same.has_value());
    CHECK_EQ(int{same->pixel(1, 0)[0]}, 255);
    CHECK(!resizeImageArea(row, {0, 1}).has_value());
}

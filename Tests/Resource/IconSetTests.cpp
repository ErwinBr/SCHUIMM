// Application icons (Resource/IconSet.h): area-averaged downscaling with premultiplied alpha, and
// the .ico and .icns containers' structure; deterministic; non-square or small sources refused.
#include "TestFramework.h"

#include "Core/Image/Image.h"
#include "Resource/Image/IconSet.h"
#include "Resource/Image/ImageDecoder.h"
#include "Resource/Image/ImageEncoder.h"

#include <cstdint>
#include <string>
#include <vector>

using namespace schuimm;

namespace {

Image filled(int size, std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a)
{
    Image image = Image::create({size, size}).value();
    auto pixels = image.pixels();
    for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
        pixels[i] = r;
        pixels[i + 1] = g;
        pixels[i + 2] = b;
        pixels[i + 3] = a;
    }
    return image;
}

const std::uint8_t* pixel(const Image& image, int x, int y)
{
    return &image.pixels()[static_cast<std::size_t>(y) * image.rowStride() + static_cast<std::size_t>(x) * 4];
}

std::uint32_t le16(const std::vector<std::byte>& b, std::size_t at)
{
    return static_cast<std::uint32_t>(b[at]) | (static_cast<std::uint32_t>(b[at + 1]) << 8);
}
std::uint32_t le32(const std::vector<std::byte>& b, std::size_t at) { return le16(b, at) | (le16(b, at + 2) << 16); }
std::uint32_t be32(const std::vector<std::byte>& b, std::size_t at)
{
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v = (v << 8) | static_cast<std::uint32_t>(b[at + i]);
    return v;
}
std::string tag(const std::vector<std::byte>& b, std::size_t at)
{
    std::string out;
    for (std::size_t i = 0; i < 4; ++i) out.push_back(static_cast<char>(b[at + i]));
    return out;
}

} // namespace

SCHUIMM_TEST(IconSet_DownscalesByArea)
{
    // A uniform image stays uniform at every size, including sizes that do not divide it.
    const Image teal = filled(300, 20, 110, 140, 255);
    for (int size : {256, 128, 48, 16}) {
        const Image small = downscaleSquare(teal, size);
        CHECK_EQ(small.size().width, size);
        for (int y = 0; y < size; y += 7) {
            for (int x = 0; x < size; x += 5) {
                const std::uint8_t* p = pixel(small, x, y);
                CHECK(p[0] == 20 && p[1] == 110 && p[2] == 140 && p[3] == 255);
            }
        }
    }
    // Four pixels into one: the average, weighted by alpha. A transparent pixel lends no colour.
    Image quad = filled(2, 0, 0, 0, 0);
    auto q = quad.pixels();
    const std::uint8_t values[4][4] = {{255, 0, 0, 255}, {0, 0, 255, 255}, {0, 255, 0, 0}, {255, 255, 255, 255}};
    for (std::size_t i = 0; i < 4; ++i) {
        for (std::size_t c = 0; c < 4; ++c) q[i * 4 + c] = values[i][c];
    }
    const Image one = downscaleSquare(quad, 1);
    const std::uint8_t* p = pixel(one, 0, 0);
    CHECK_EQ(int{p[0]}, 170); // (255 + 0 + 255) / 3, rounded.
    CHECK_EQ(int{p[1]}, 85);  // (0 + 0 + 255) / 3: the green pixel is transparent.
    CHECK_EQ(int{p[2]}, 170);
    CHECK_EQ(int{p[3]}, 191); // 765 / 4, rounded.
    // Fully transparent stays transparent (and black).
    const Image clear = downscaleSquare(filled(256, 200, 100, 50, 0), 16);
    CHECK(pixel(clear, 3, 3)[3] == 0 && pixel(clear, 3, 3)[0] == 0);
}

SCHUIMM_TEST(IconSet_WritesIcoAndIcns)
{
    const std::vector<std::byte> source = encodePng(filled(512, 30, 90, 160, 255)).value();
    const auto icons = makeIconSet(source, "Icon.png");
    REQUIRE(icons.has_value());
    std::vector<int> sizes;
    for (const IconImage& image : icons->images) {
        sizes.push_back(image.size);
        const auto decoded = decodeImage(image.png, "icon");
        REQUIRE(decoded.has_value());
        CHECK_EQ(decoded->size().width, image.size);
        CHECK_EQ(decoded->size().height, image.size);
    }
    CHECK(sizes == std::vector<int>({16, 24, 32, 48, 64, 128, 256, 512})); // Never larger than the source.
    CHECK(icons->find(1024) == nullptr);

    // .ico: a directory of the sizes up to 256 (256 written as 0), each entry's PNG where it says.
    const std::vector<std::byte> ico = encodeIco(*icons);
    CHECK_EQ(le16(ico, 0), 0u);
    CHECK_EQ(le16(ico, 2), 1u);
    REQUIRE(le16(ico, 4) == 7u);
    for (std::size_t i = 0; i < 7; ++i) {
        const std::size_t entry = 6 + 16 * i;
        const int size = static_cast<int>(ico[entry]) == 0 ? 256 : static_cast<int>(ico[entry]);
        CHECK_EQ(size, sizes[i]);
        CHECK_EQ(le16(ico, entry + 6), 32u);
        const std::uint32_t length = le32(ico, entry + 8);
        const std::uint32_t offset = le32(ico, entry + 12);
        REQUIRE(offset + length <= ico.size());
        const std::vector<std::byte> png(ico.begin() + offset, ico.begin() + offset + length);
        CHECK(png == icons->find(size)->png);
    }

    // .icns: "icns", the total length, then tagged elements whose lengths add up.
    const std::vector<std::byte> icns = encodeIcns(*icons);
    CHECK_EQ(tag(icns, 0), std::string("icns"));
    CHECK_EQ(be32(icns, 4), static_cast<std::uint32_t>(icns.size()));
    std::vector<std::string> tags;
    for (std::size_t at = 8; at < icns.size();) {
        tags.push_back(tag(icns, at));
        const std::uint32_t length = be32(icns, at + 4);
        REQUIRE(length > 8 && at + length <= icns.size());
        at += length;
    }
    CHECK(tags == std::vector<std::string>({"icp4", "icp5", "ic11", "ic12", "ic07", "ic08", "ic13", "ic09", "ic14"}));

    // Deterministic.
    const auto again = makeIconSet(source, "Icon.png");
    REQUIRE(again.has_value());
    CHECK(encodeIco(*again) == ico);
    CHECK(encodeIcns(*again) == icns);
}

SCHUIMM_TEST(IconSet_RefusesUnsuitableSources)
{
    const auto refused = [](const Image& image, std::string_view expected) {
        const auto icons = makeIconSet(encodePng(image).value(), "Export/Icon.png");
        REQUIRE(!icons.has_value());
        CHECK(icons.error().code == ErrorCode::InvalidData);
        if (icons.error().message.find(expected) == std::string::npos) std::printf("    %s\n", icons.error().message.c_str());
        CHECK(icons.error().message.find(expected) != std::string::npos);
    };
    refused(Image::create({512, 256}).value(), "Export/Icon.png: an icon is square, found 512 x 256 pixels");
    refused(filled(128, 0, 0, 0, 255), "an icon is at least 256 x 256 pixels, found 128 x 128");
    const std::vector<std::byte> text{std::byte{'n'}, std::byte{'o'}};
    CHECK(!makeIconSet(text, "Icon.png").has_value());
}

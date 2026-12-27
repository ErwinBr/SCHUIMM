#include "Canvas.h"
#include "Design.h"
#include <cmath>

namespace kit {
using namespace schuimm;

Status landscape(Renderer2D& renderer)
{
    // A pixel-art sunset. Only the small diagnostic scene uses this palette.
    const auto background = colour(Role::Canvas);
    renderer.clear({background.Red()/255.f, background.Green()/255.f, background.Blue()/255.f, 1});
    const std::array<std::uint8_t, 16> gradient{30, 39, 91, 255, 89, 73, 147, 255,
                                               206, 93, 133, 255, 255, 153, 99, 255};
    TextureDescription desc{};
    desc.size = {1, 4};
    desc.pixels = gradient;
    auto sky = renderer.createTexture(desc);
    if (!sky) return std::unexpected(sky.error());
    auto layer = renderer.createRenderTarget({{320, 180}, {}});
    if (!layer) return std::unexpected(layer.error());
    renderer.beginRenderTarget(**layer);
    renderer.clear({0, 0, 0, 0});
    renderer.drawTexture(**sky, {0, 0, 320, 124});
    renderer.setView(Transform2D::translation({160, 80}));
    for (int y = -29; y <= 29; ++y) {
        const float span = std::floor(std::sqrt(static_cast<float>(900 - y*y)));
        renderer.fillRect({-span, static_cast<float>(y), span*2, 1}, {1, .84f, .48f, 1});
    }
    renderer.resetView();
    for (int i = 0; i < 38; ++i)
        renderer.fillRect({float(i*83%320), float(i*17%53), 1, 1}, {1, 1, 1, .64f});
    for (int x = 0; x < 320; ++x) {
        const auto hill = [](int v) { return float(std::abs(v%112 - 56)); };
        renderer.fillRect({float(x), 67 + hill(x+18), 1, 120}, {.19f,.15f,.39f,.74f});
        renderer.fillRect({float(x), 86 + hill(x+60), 1, 100}, {.09f,.10f,.24f,1});
    }
    renderer.fillRect({0, 124, 320, 56}, {.13f,.19f,.39f,1});
    for (int i = 0; i < 17; ++i)
        renderer.fillRect({float(136 + i*31%29), float(125 + i*3), float(36-i), 1}, {1,.62f,.42f,.67f});
    renderer.endRenderTarget();
    renderer.drawTexture((*layer)->texture(), {0, 0, 640, 360});
    renderer.flush(); // Submit before these temporary textures are released.
    return {};
}
} // namespace kit

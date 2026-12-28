#pragma once

#include "Graphics/Interface/Renderer2D.h"
#include "Graphics/Interface/Presentation.h"
#include <functional>
#include <optional>
#include <wx/window.h>

namespace kit {
// Editors provide a view, never a native graphics context. The renderer is borrowed for one paint.
using Draw = std::function<schuimm::Status(schuimm::Renderer2D&)>;
enum class PreviewFault { Off, Unavailable, Backend, Format, Native, Context, Activation, Device, Loss };
struct CanvasMapping {
    schuimm::Extent2D client, framebuffer, target;
    double scale = 1;
    bool integerScaling = false;
    bool operator==(const CanvasMapping&) const = default;
    schuimm::Vec2 project(schuimm::Vec2 point) const
    {
        return schuimm::windowToVirtual(point,client,framebuffer,target,integerScaling);
    }
};
// Reject input until the current drawable matches a rendered frame.
void suspendCanvas(wxWindow& view);
std::optional<schuimm::Vec2> canvasPoint(wxWindow& view, wxPoint point);

struct CanvasOptions {
    bool verifyPixels = false;
    PreviewFault fault = PreviewFault::Off;
    std::function<void(bool, std::string)> report;
    // Design surfaces follow the drawable. Release cached textures before
    // replacing a device, while its private context is still alive.
    std::function<void()> releaseArtwork{};
    std::function<void(const schuimm::Image&)> capture{};
    std::function<void(const std::optional<CanvasMapping>&)> mappingChanged{};
};
wxWindow* createCanvas(wxWindow* parent, Draw draw, CanvasOptions options);
// Smoke tests only. Call on the UI thread after showing the canvas.
void verifyCanvasFrame(wxWindow& view);
schuimm::Status landscape(schuimm::Renderer2D& renderer);
} // namespace kit

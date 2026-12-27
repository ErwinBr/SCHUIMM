#pragma once

#include "Graphics/Interface/Renderer2D.h"
#include <functional>
#include <wx/window.h>

namespace kit {
// Editors provide a view, never a native graphics context. The renderer is borrowed for one paint.
using Draw = std::function<schuimm::Status(schuimm::Renderer2D&)>;
enum class PreviewFault { Off, Unavailable, Backend, Format, Native, Context, Activation, Device, Loss };
struct CanvasOptions {
    bool verifyPixels = false;
    PreviewFault fault = PreviewFault::Off;
    std::function<void(bool, std::string)> report;
    // Design surfaces follow the drawable. Release cached textures before
    // replacing a device, while its private context is still alive.
    std::function<void()> releaseArtwork{};
    std::function<void(const schuimm::Image&)> capture{};
};
wxWindow* createCanvas(wxWindow* parent, Draw draw, CanvasOptions options);
// Smoke tests only. Call on the UI thread after showing the canvas.
void verifyCanvasFrame(wxWindow& view);
schuimm::Status landscape(schuimm::Renderer2D& renderer);
} // namespace kit

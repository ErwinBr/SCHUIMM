#include "Canvas.h"
#include "Design.h"
#include "Graphics/OpenGL/OpenGLGraphicsDevice.h"
#include <wx/glcanvas.h>
#include <cmath>

#ifdef __WXGTK__
#include <GL/glx.h>
#undef Status
#undef None
#elif defined(__WXOSX__)
#include <dlfcn.h>
#endif

namespace kit {
using namespace schuimm;

namespace {
class Surface final : public OpenGLSurface {
public:
    Surface(wxGLCanvas& canvas, wxGLContext& context) : canvas_(canvas), context_(context) {}
    void makeCurrent() override { canvas_.SetCurrent(context_); }
    void swapBuffers() override { canvas_.SwapBuffers(); }
    bool supportsSwapControl() const override { return false; }
    bool setSwapInterval(int) override { return false; }
    Extent2D framebufferSize() const override
    {
        const auto size = canvas_.GetClientSize();
        const auto scale = canvas_.GetContentScaleFactor();
        return {static_cast<int>(std::lround(size.x * scale)), static_cast<int>(std::lround(size.y * scale))};
    }

    OpenGLProc getProcAddress(const char* name) const override
    {
#ifdef __WXMSW__
        auto proc = wglGetProcAddress(name);
        const auto address = reinterpret_cast<std::uintptr_t>(proc);
        if (address <= 3 || address == UINTPTR_MAX)
            proc = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
        return reinterpret_cast<OpenGLProc>(reinterpret_cast<void*>(proc));
#elif defined(__WXOSX__)
        return reinterpret_cast<OpenGLProc>(dlsym(RTLD_DEFAULT, name));
#else
        return reinterpret_cast<OpenGLProc>(glXGetProcAddressARB(reinterpret_cast<const GLubyte*>(name)));
#endif
    }

private:
    wxGLCanvas& canvas_;
    wxGLContext& context_;
};

class Canvas final : public wxGLCanvas {
public:
    Canvas(wxWindow* parent, const wxGLAttributes& format, Draw draw, CanvasOptions options)
        : wxGLCanvas(parent, format), draw_(std::move(draw)), options_(std::move(options))
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxPaintDC dc(this);
            render();
        });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) { event.Skip(); Refresh(false); });
        Bind(wxEVT_SHOW, [this](wxShowEvent& event) { event.Skip(); if (event.IsShown()) Refresh(false); });
        Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent& event) { event.Skip(); Refresh(false); });
    }

private:
    Status initialise()
    {
        wxGLContextAttrs attrs;
#ifdef __WXOSX__
        // wx 3.2 CoreProfile() requests Apple's 3.2 profile and ignores OGLVersion.
        attrs.AddAttribute(99);     // NSOpenGLPFAOpenGLProfile
        attrs.AddAttribute(0x4100); // NSOpenGLProfileVersion4_1Core
#else
        attrs.PlatformDefaults().CoreProfile().OGLVersion(3, 3);
#endif
        attrs.EndList();
        context_ = std::make_unique<wxGLContext>(this, nullptr, &attrs);
        if (!context_->IsOK() || !SetCurrent(*context_))
            return makeError(ErrorCode::GraphicsFailure, "Cannot activate an OpenGL 3.3 core context.");
        const auto backdrop = colour(Role::Canvas);
        GraphicsDeviceSettings settings{};
        settings.presentation.borderColor = {backdrop.Red()/255.f, backdrop.Green()/255.f, backdrop.Blue()/255.f, 1};
        auto device = createOpenGLGraphicsDevice(std::make_unique<Surface>(*this, *context_), settings, logger_);
        if (!device) return std::unexpected(device.error());
        device_ = std::move(*device);
        return {};
    }

    void fail(const std::string& reason)
    {
        failed_ = true;
        options_.report(false, reason);
    }

public:
    void render()
    {
        if (failed_ || !IsShownOnScreen() || GetClientSize().x <= 0 || GetClientSize().y <= 0) return;
        wxLogNull quiet;
        if (!device_) {
            if (auto result = initialise(); !result) return fail(result.error().message);
        }
        if (!SetCurrent(*context_)) return fail("The preview context is no longer available.");
        if (options_.verifyPixels) device_->requestFrameCapture();
        device_->beginFrame();
        auto result = draw_(device_->renderer());
        device_->endFrame();
        if (!result) return fail(result.error().message);
        if (options_.verifyPixels) {
            auto frame = device_->takeCapturedFrame();
            if (!frame || frame->isEmpty()) return fail("No preview pixels.");
            const auto pixels = frame->pixels();
            bool sun = false, sky = false;
            for (std::size_t i = 0; i + 3 < pixels.size(); i += 4) {
                sun |= pixels[i] > 232 && pixels[i+1] > 155 && pixels[i+2] < 170;
                sky |= pixels[i+2] > pixels[i] + 45;
            }
            if (!sun || !sky) return fail("The captured frame is missing the sun or sky.");
        }
        device_->present();
        if (!reported_ || options_.verifyPixels) options_.report(true, device_->capabilities().renderer);
        reported_ = true;
    }

private:
    Draw draw_;
    CanvasOptions options_;
    Logger logger_;
    // Reverse destruction releases the device while its context and drawable still exist.
    std::unique_ptr<wxGLContext> context_;
    std::unique_ptr<GraphicsDevice> device_;
    bool failed_ = false, reported_ = false;
};
} // namespace

void verifyCanvasFrame(wxWindow& view)
{
    // Some non-interactive desktops never dispatch paint events, even for
    // shown windows. Exercise the same context and presentation path there.
    if (auto* canvas = dynamic_cast<Canvas*>(&view)) canvas->render();
}

wxWindow* createCanvas(wxWindow* parent, Draw draw, CanvasOptions options)
{
    wxGLAttributes format;
    format.PlatformDefaults().RGBA().DoubleBuffer().EndList();
    wxLogNull quiet;
    if (options.simulateFailure || !wxGLCanvas::IsDisplaySupported(format)) {
        const std::string why = "OpenGL unavailable. Check your display and graphics driver.";
        options.report(false, why);
        return diagnostic(parent, Role::Error, text(why));
    }
    return new Canvas(parent, format, std::move(draw), std::move(options));
}
} // namespace kit

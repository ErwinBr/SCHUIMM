#include "Canvas.h"
#include "Design.h"
#include "Graphics/OpenGL/OpenGLGraphicsDevice.h"
#include <wx/glcanvas.h>
#include <cmath>
#include <wx/timer.h>

#ifdef __WXGTK__
#include <gdk/gdkx.h>
#include <GL/glx.h>
#undef Success
#undef Status
#undef None
#elif defined(__WXOSX__)
#include <dlfcn.h>
#endif

namespace kit {
using namespace schuimm;

#ifdef __WXOSX__
void detachPreviewContext(void* handle);
#endif

namespace {
class Surface final : public OpenGLSurface {
public:
    Surface(wxGLCanvas& canvas, wxGLContext& context, const bool& unavailable)
        : canvas_(canvas), context_(context), unavailable_(unavailable) {}

    bool makeCurrent() override
    {
        if (unavailable_ || !canvas_.GetHandle()) return false;
        // An inactive page can still have a realised drawable.
#ifdef __WXGTK__
        if (!canvas_.GetXWindow()) return false;
        auto* display = gdk_display_get_default();
        gdk_x11_display_error_trap_push(display);
        const bool current = context_.SetCurrent(canvas_);
        return gdk_x11_display_error_trap_pop(display) == 0 && current;
#elif defined(__WXOSX__)
        return context_.SetCurrent(canvas_) && WXGLGetCurrentContext() == context_.GetWXGLContext();
#else
        return context_.SetCurrent(canvas_);
#endif
    }
    void swapBuffers() override { canvas_.SwapBuffers(); }
    bool supportsSwapControl() const override { return false; }
    bool setSwapInterval(int) override { return false; }
    Extent2D framebufferSize() const override
    {
#ifdef __WXGTK__
        // GTK can report the pending allocation before the X drawable has
        // resized. Use the actual pixel dimensions for both GL and readback.
        XWindowAttributes drawable{};
        // Pointer input can arrive while a different tab owns the GL context.
        auto* display = gdk_display_get_default();
        if (!display || !canvas_.GetXWindow()) return {};
        gdk_x11_display_error_trap_push(display);
        const auto ok = XGetWindowAttributes(GDK_DISPLAY_XDISPLAY(display),canvas_.GetXWindow(),&drawable);
        if (gdk_x11_display_error_trap_pop(display) || !ok) return {};
        return {drawable.width,drawable.height};
#else
        const auto size = canvas_.GetClientSize();
        const auto scale = canvas_.GetContentScaleFactor();
        return {static_cast<int>(std::lround(size.x * scale)), static_cast<int>(std::lround(size.y * scale))};
#endif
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
    const bool& unavailable_;
};

class Canvas final : public wxGLCanvas {
public:
    Canvas(wxWindow* parent, const wxGLAttributes& format, Draw draw, CanvasOptions options)
        : wxGLCanvas(parent, format), draw_(std::move(draw)), options_(std::move(options))
    {
        if (!GetHandle() || GetParent() != parent || options_.fault == PreviewFault::Native) return;
#ifdef __WXMSW__
        if (!GetHDC() || !::GetPixelFormat(GetHDC())) return;
#endif
        ready_ = true;
        onAppearance(*this, [this] { Refresh(false); });
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxPaintDC dc(this);
            render();
        });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
            event.Skip();
            invalidate();
            if (options_.releaseArtwork && device_) resize_.StartOnce(140);
            Refresh(false);
        });
        Bind(wxEVT_TIMER, [this](wxTimerEvent&) { Refresh(false); }, resize_.GetId());
        Bind(wxEVT_SHOW, [this](wxShowEvent& event) { event.Skip(); if (event.IsShown()) Refresh(false); });
        Bind(wxEVT_DPI_CHANGED, [this](wxDPIChangedEvent& event) { event.Skip(); invalidate(); Refresh(false); });
    }

    std::optional<Vec2> point(wxPoint position)
    {
        if (!mapping_ || !device_ || mapping_->framebuffer.isEmpty() || mapping_->client.isEmpty() ||
            *mapping_ != currentMapping()) {
            invalidate();
            Refresh(false);
            return {};
        }
        return mapping_->project({float(position.x),float(position.y)});
    }

    bool ready() const { return ready_; }
    void suspend()
    {
        if (!device_ || !options_.releaseArtwork || !surface_->makeCurrent()) return;
        invalidate();
        release();
    }
    ~Canvas() override { mapping_.reset(); release(); }

private:
    std::optional<CanvasMapping> mapping_;
    CanvasMapping currentMapping() const
    {
        const auto size = GetClientSize();
        const auto& settings = device_->presentation();
        return {{size.x,size.y},surface_->framebufferSize(),settings.virtualResolution,
                GetContentScaleFactor(),settings.integerScaling};
    }
    void invalidate()
    {
        if (!mapping_) return;
        mapping_.reset();
        options_.mappingChanged(mapping_);
    }

    void release()
    {
        if (options_.releaseArtwork) options_.releaseArtwork();
        device_.reset();
#ifdef __WXOSX__
        if (context_ && context_->GetWXGLContext()) detachPreviewContext(context_->GetWXGLContext());
#endif
        context_.reset();
    }

    Status initialise()
    {
#ifdef __WXGTK__
        if (!GetXWindow()) return makeError(ErrorCode::GraphicsFailure, "Cannot realise the native OpenGL canvas.");
#endif
        wxGLContextAttrs attrs;
#ifdef __WXOSX__
        // wx 3.2 CoreProfile() requests Apple's 3.2 profile and ignores OGLVersion.
        attrs.AddAttribute(99);     // NSOpenGLPFAOpenGLProfile
        attrs.AddAttribute(0x4100); // NSOpenGLProfileVersion4_1Core
#else
        attrs.PlatformDefaults().CoreProfile().OGLVersion(3, 3);
#endif
        attrs.EndList();
        // Each preview has a private context. Its destruction also frees abandoned names.
        if (!context_) context_ = std::make_unique<wxGLContext>(this, nullptr, &attrs);
        if (!context_->IsOK() || options_.fault == PreviewFault::Context)
            return makeError(ErrorCode::GraphicsFailure, "Cannot create an OpenGL 3.3 core context.");
        unavailable_ = options_.fault == PreviewFault::Activation;
        auto surface = std::make_unique<Surface>(*this, *context_, unavailable_);
        if (!surface->makeCurrent())
            return makeError(ErrorCode::GraphicsFailure, "Cannot activate the preview context.");
        if (options_.fault == PreviewFault::Device)
            return makeError(ErrorCode::GraphicsFailure, "Cannot initialise SCHUIMM graphics device.");
        surface_ = surface.get();
        GraphicsDeviceSettings settings;
        if (options_.releaseArtwork) settings.presentation.virtualResolution = resolution();
        auto device = createOpenGLGraphicsDevice(std::move(surface), settings, logger_);
        if (!device) return makeError(ErrorCode::GraphicsFailure,
            "SCHUIMM graphics device initialisation failed. " + device.error().message);
        device_ = std::move(*device);
        return {};
    }

    Extent2D resolution() const
    {
        const auto size = surface_->framebufferSize();
        const double ratio = std::max(1.0, std::max(size.width,size.height)/4096.0);
        return {std::max(1,static_cast<int>(std::round(size.width / ratio))),
                std::max(1,static_cast<int>(std::round(size.height / ratio)))};
    }

    void fail(const std::string& reason)
    {
        failed_ = true;
        release();
        options_.report(false, reason);
    }

public:
    void render()
    {
        if (failed_ || !IsShownOnScreen() || GetClientSize().x <= 0 || GetClientSize().y <= 0) return;
        wxLogNull quiet;
        if (device_ && options_.releaseArtwork && !resize_.IsRunning()) {
            if (!surface_->makeCurrent()) return fail("Cannot activate Design canvas.");
            if (resolution() != device_->presentation().virtualResolution) {
                invalidate();
                options_.releaseArtwork();
                device_.reset();
            }
        }
        if (!device_) {
            if (auto result = initialise(); !result) return fail(result.error().message);
        }
        unavailable_ = reported_ && options_.fault == PreviewFault::Loss;
        if (auto started = device_->beginFrame(); !started) return fail(started.error().message);
        if (options_.mappingChanged) {
            const auto next = currentMapping();
            if (mapping_ != next) {
                mapping_ = next;
                options_.mappingChanged(mapping_);
            }
        }
        const auto backdrop = colour(Role::Canvas);
        device_->setBorderColor({backdrop.Red()/255.f, backdrop.Green()/255.f, backdrop.Blue()/255.f, 1});
        if (options_.verifyPixels || options_.capture) device_->requestFrameCapture();
        auto result = draw_(device_->renderer());
        device_->endFrame();
        if (!result) return fail(result.error().message);
        if (options_.capture) {
            auto frame = device_->takeCapturedFrame();
            if (!frame || frame->isEmpty()) return fail("No Design pixels.");
            options_.capture(*frame);
        } else if (options_.verifyPixels) {
            auto frame = device_->takeCapturedFrame();
            if (!frame || frame->isEmpty()) return fail("No preview pixels.");
            const auto pixels = frame->pixels();
            const auto& settings = device_->presentation();
            const auto rect = computePresentationRect(settings.virtualResolution, frame->size(), settings.integerScaling);
            if ((rect.x || rect.y) && (std::abs(pixels[0] - backdrop.Red()) > 1 ||
                std::abs(pixels[1] - backdrop.Green()) > 1 || std::abs(pixels[2] - backdrop.Blue()) > 1))
            {
                std::fprintf(stderr,"Preview %p client=%dx%d scale=%.2f buffer=%dx%d rect=%d,%d %dx%d "
                    "corner=%u,%u,%u expected=%u,%u,%u\n",static_cast<void*>(this),
                    GetClientSize().x,GetClientSize().y,GetContentScaleFactor(),frame->size().width,frame->size().height,
                    rect.x,rect.y,rect.width,rect.height,pixels[0],pixels[1],pixels[2],backdrop.Red(),backdrop.Green(),backdrop.Blue());
#ifdef __WXGTK__
                XWindowAttributes actual{};
                XGetWindowAttributes(glXGetCurrentDisplay(),GetXWindow(),&actual);
                std::fprintf(stderr,"X drawable=%dx%d mapped=%d\n",actual.width,actual.height,actual.map_state);
#endif
                return fail("Incorrect preview border colour.");
            }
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
    wxTimer resize_{this};
    Surface* surface_ = nullptr; // Borrowed from device_.
    Draw draw_;
    CanvasOptions options_;
    Logger logger_;
    bool ready_ = false, unavailable_ = false;
    // Reverse destruction releases the device while its context and drawable still exist.
    std::unique_ptr<wxGLContext> context_;
    std::unique_ptr<GraphicsDevice> device_;
    bool failed_ = false, reported_ = false;
};
} // namespace

void suspendCanvas(wxWindow& view)
{
    if (auto* canvas = dynamic_cast<Canvas*>(&view)) canvas->suspend();
}

std::optional<Vec2> canvasPoint(wxWindow& view, wxPoint point)
{
    if (auto* canvas = dynamic_cast<Canvas*>(&view)) return canvas->point(point);
    return {};
}

void verifyCanvasFrame(wxWindow& view)
{
    // Some non-interactive desktops never dispatch paint events, even for
    // shown windows. Exercise the same context and presentation path there.
    if (auto* canvas = dynamic_cast<Canvas*>(&view)) canvas->render();
}

wxWindow* createCanvas(wxWindow* parent, Draw draw, CanvasOptions options)
{
    const auto reject = [&](const std::string& why) {
        options.report(false, why);
        return diagnostic(parent, Role::Error, text(why));
    };
    if (options.fault == PreviewFault::Unavailable)
        return reject("OpenGL unavailable. Check your display and graphics driver.");
    bool supported = options.fault != PreviewFault::Backend;
#ifdef __WXGTK__
    // wx 3.2 queries GLX even while building the attribute list.
    supported = supported && GDK_IS_X11_DISPLAY(gdk_display_get_default());
#endif
    if (!supported)
        return reject("Embedded previews require X11/Xwayland. Native Wayland is unsupported. "
                      "Restart with GDK_BACKEND=x11 if Xwayland is available.");

#ifdef __WXGTK__
    int errorBase = 0, eventBase = 0;
    if (!glXQueryExtension(GDK_DISPLAY_XDISPLAY(gdk_display_get_default()), &errorBase, &eventBase))
        return reject("GLX is unavailable on this X11 display. Check your graphics driver.");
#endif
    wxLogNull quiet;
    wxGLAttributes format;
    format.PlatformDefaults().RGBA().DoubleBuffer().EndList();
    if (options.fault == PreviewFault::Format || !wxGLCanvas::IsDisplaySupported(format))
        return reject("Unsupported OpenGL display format. Double-buffered RGBA is required.");

    // wx 3.2 only exposes constructing overloads on these ports. Check the
    // resulting native window before transferring ownership to the page.
    auto canvas = std::make_unique<Canvas>(parent, format, std::move(draw), options);
    if (!canvas->ready()) {
        canvas.reset();
        return reject("Cannot create the native OpenGL canvas.");
    }
    return canvas.release();
}
} // namespace kit

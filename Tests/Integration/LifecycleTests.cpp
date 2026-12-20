// Native lifecycle integration tests: real platform, window, OpenGL context and graphics device.
// They need a display (and on Linux an X server), so they are labelled `integration`.
//
// They check that the objects can be created, used, destroyed and created again in the
// documented order without leaking native state between cycles.

#include "Core/Logging/Logger.h"
#include "Core/Logging/StandardSinks.h"
#include "Graphics/OpenGL/OpenGLGraphicsDevice.h"
#include "Graphics/OpenGL/GLFunctions.h"
#include "Platform/NativePlatform.h"
#include "TestFramework.h"

#include <memory>

using namespace schuimm;

namespace {

// Warnings and errors from the backends are printed so a failing cycle explains itself.
struct TestLogger {
    TestLogger() { logger.addSink(std::make_unique<ConsoleSink>()); }
    Logger logger{LogLevel::Warning};
};

std::unique_ptr<Window> createWindow(Platform& platform)
{
    WindowDescription description;
    description.title = "SCHUIMM LifecycleTests";
    description.size = {320, 180};
    auto window = platform.createWindow(description);
    if (!window) {
        std::fprintf(stderr, "  window creation failed: %s\n", describe(window.error()).c_str());
        return nullptr;
    }
    return std::move(*window);
}

std::unique_ptr<GraphicsDevice> createDevice(Window& window, Logger& logger)
{
    auto surface = window.createOpenGLSurface(defaultOpenGLSurfaceDescription());
    if (!surface) {
        std::fprintf(stderr, "  surface creation failed: %s\n", describe(surface.error()).c_str());
        return nullptr;
    }
    auto device = createOpenGLGraphicsDevice(std::move(*surface), GraphicsDeviceSettings{}, logger);
    if (!device) {
        std::fprintf(stderr, "  device creation failed: %s\n", describe(device.error()).c_str());
        return nullptr;
    }
    return std::move(*device);
}

void renderFrames(Platform& platform, Window& window, GraphicsDevice& device, int frames)
{
    std::vector<WindowEvent> events;
    for (int i = 0; i < frames; ++i) {
        platform.pollEvents();
        window.drainEvents(events);
        events.clear();
        REQUIRE(device.beginFrame());
        device.renderer().clear(Color{0.1f, 0.2f, 0.3f, 1.0f});
        device.endFrame();
        device.present();
    }
}

} // namespace

SCHUIMM_TEST(Lifecycle_FullStackCreateRenderDestroy)
{
    TestLogger testLogger;
    Logger& logger = testLogger.logger;
    auto platform = createNativePlatform(logger);
    REQUIRE(platform.has_value());
    auto window = createWindow(**platform);
    REQUIRE(window != nullptr);
    auto device = createDevice(*window, logger);
    REQUIRE(device != nullptr);
    CHECK(device->capabilities().coreProfile);
    renderFrames(**platform, *window, *device, 5);

    device.reset();
    window.reset();
    platform->reset();
}

SCHUIMM_TEST(Lifecycle_RecreateSurfaceOnSameWindow)
{
    // The OpenGL context (and on Windows the pixel format, which can be set only once per
    // window) must survive being destroyed and created again on the same window.
    TestLogger testLogger;
    Logger& logger = testLogger.logger;
    auto platform = createNativePlatform(logger);
    REQUIRE(platform.has_value());
    auto window = createWindow(**platform);
    REQUIRE(window != nullptr);
    for (int cycle = 0; cycle < 2; ++cycle) {
        auto device = createDevice(*window, logger);
        REQUIRE(device != nullptr);
        renderFrames(**platform, *window, *device, 3);
    }
    window.reset();
    platform->reset();
}

SCHUIMM_TEST(Lifecycle_RecreateWindows)
{
    TestLogger testLogger;
    Logger& logger = testLogger.logger;
    auto platform = createNativePlatform(logger);
    REQUIRE(platform.has_value());
    for (int cycle = 0; cycle < 3; ++cycle) {
        auto window = createWindow(**platform);
        REQUIRE(window != nullptr);
        auto device = createDevice(*window, logger);
        REQUIRE(device != nullptr);
        renderFrames(**platform, *window, *device, 3);
    }
    platform->reset();
}

SCHUIMM_TEST(Lifecycle_RecreatePlatform)
{
    // A second platform after the first one was torn down: re-registers the Win32 window class,
    // re-opens the X display, and reuses AppKit's NSApp singleton.
    TestLogger testLogger;
    Logger& logger = testLogger.logger;
    for (int cycle = 0; cycle < 2; ++cycle) {
        auto platform = createNativePlatform(logger);
        REQUIRE(platform.has_value());
        auto window = createWindow(**platform);
        REQUIRE(window != nullptr);
        auto device = createDevice(*window, logger);
        REQUIRE(device != nullptr);
        renderFrames(**platform, *window, *device, 2);
    }
}

namespace {
// Only the first device resolves these probes. Trap deletes instead of forwarding
// them so even a regression cannot actually delete the second device's resources.
thread_local int deletions = 0;
void SCHUIMM_GLAPI countNames(gl::GLsizei n, const gl::GLuint*) { deletions += n; }
void SCHUIMM_GLAPI countName(gl::GLuint) { ++deletions; }

struct ActivationProbe final : OpenGLSurface {
    std::unique_ptr<OpenGLSurface> native;
    bool available = false;
    bool makeCurrent() override { return available && native->makeCurrent(); }
    void swapBuffers() override { native->swapBuffers(); }
    bool supportsSwapControl() const override { return false; }
    bool setSwapInterval(int) override { return false; }
    Extent2D framebufferSize() const override { return native->framebufferSize(); }
    OpenGLProc getProcAddress(const char* name) const override
    {
        const std::string_view function(name);
        if (function == "glDeleteProgram" || function == "glDeleteShader")
            return reinterpret_cast<OpenGLProc>(&countName);
        if (function.starts_with("glDelete")) return reinterpret_cast<OpenGLProc>(&countNames);
        return native->getProcAddress(name);
    }
};
} // namespace

SCHUIMM_TEST(Lifecycle_FailedInitialActivation)
{
    TestLogger log;
    auto device = createOpenGLGraphicsDevice(std::make_unique<ActivationProbe>(), {}, log.logger);
    REQUIRE(!device);
    CHECK(device.error().code == ErrorCode::GraphicsFailure);
}

SCHUIMM_TEST(Lifecycle_UnsharedContextDeletion)
{
    TestLogger log;
    auto platform = createNativePlatform(log.logger);
    REQUIRE(platform);
    enum class Failure { Never, Frame, Resource, Teardown };
    for (auto failure : {Failure::Never, Failure::Frame, Failure::Resource, Failure::Teardown}) {
        auto first = createWindow(**platform);
        REQUIRE(first);
        auto surface = first->createOpenGLSurface(defaultOpenGLSurfaceDescription());
        REQUIRE(surface);
        auto probe = std::make_unique<ActivationProbe>();
        probe->native = std::move(*surface);
        probe->available = true;
        auto* control = probe.get();
        auto device = createOpenGLGraphicsDevice(std::move(probe), {}, log.logger);
        REQUIRE(device);
        renderFrames(**platform, *first, **device, 1);
        auto target = (*device)->renderer().createRenderTarget({{8, 8}, {}});
        REQUIRE(target);
        auto second = createWindow(**platform);
        REQUIRE(second);
        auto other = createDevice(*second, log.logger);
        REQUIRE(other);
        renderFrames(**platform, *second, *other, 1);
        deletions = 0;
        control->available = failure == Failure::Never;
        if (failure == Failure::Frame) {
            CHECK(!(*device)->beginFrame());
            control->available = true; // Loss stays terminal even if binding would succeed again.
        }
        if (failure == Failure::Resource) {
            CHECK(!(*device)->renderer().createRenderTarget({{8, 8}, {}}));
            control->available = true;
        }
        if (failure == Failure::Teardown) control->available = true;
        target->reset();
        if (failure == Failure::Never || failure == Failure::Teardown) {
            CHECK(deletions > 0);
        } else {
            CHECK(deletions == 0);
        }
        renderFrames(**platform, *second, *other, 1);
        deletions = 0;
        control->available = failure != Failure::Teardown;
        device->reset();
        if (failure == Failure::Never) {
            CHECK(deletions > 0);
        } else {
            CHECK(deletions == 0);
        }
        renderFrames(**platform, *second, *other, 1);
    }
}

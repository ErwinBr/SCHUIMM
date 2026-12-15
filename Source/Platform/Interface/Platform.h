#pragma once

#include "Core/Common/Error.h"
#include "Core/Logging/LogSink.h"
#include "Platform/Interface/Window.h"

#include <memory>
#include <string_view>

namespace schuimm {

// Entry point to one native windowing backend (Win32, Cocoa, X11, later Wayland).
// Create it on the main thread; it must outlive every Window it creates.
class Platform {
public:
    virtual ~Platform() = default;

    [[nodiscard]] virtual std::string_view name() const = 0;

    [[nodiscard]] virtual Result<std::unique_ptr<Window>> createWindow(const WindowDescription& description) = 0;

    // Processes all pending native events without blocking.
    virtual void pollEvents() = 0;
    // Blocks until at least one native event arrives or the timeout elapses, then processes events.
    virtual void waitEvents(double timeoutSeconds) = 0;

    // Optional sink for the platform's native diagnostic channel
    // (OutputDebugString on Windows, unified logging on macOS). May return nullptr.
    [[nodiscard]] virtual std::unique_ptr<LogSink> createDiagnosticSink() { return nullptr; }

    // Shows `message` in a modal native error dialog titled `title` (UTF-8) and returns once the
    // user dismisses it; for errors a release must show although it has no console (a game file
    // that cannot be opened). Returns false when this platform has no such dialog (X11: there is
    // none without a toolkit); the caller logs the message either way.
    virtual bool showErrorMessage(std::string_view title, std::string_view message)
    {
        (void)title;
        (void)message;
        return false;
    }
};

} // namespace schuimm

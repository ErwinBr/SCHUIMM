# Platform layer

## Abstraction

```cpp
class Platform {            // one per process, created by createNativePlatform(logger)
    createWindow(WindowDescription) -> Result<unique_ptr<Window>>
    pollEvents()            // non-blocking native event pump
    waitEvents(timeout)     // blocks until an event or timeout (used while suspended)
    createDiagnosticSink()  // OutputDebugString / unified logging / none
    showErrorMessage(title, message) -> bool   // modal error dialog: MessageBoxW / NSAlert;
                                               // X11: none (false), the caller logs
};

class Window {
    size(), framebufferSize(), setSize(), setTitle()
    setFullscreen(), isFullscreen(), isFocused(), isMinimized()
    drainEvents(vector<WindowEvent>&)          // events queued during pollEvents()
    setLiveResizeCallback(function<void()>)    // redraw inside modal resize loops
    createOpenGLSurface(OpenGLSurfaceDescription) -> Result<unique_ptr<OpenGLSurface>>
};

class OpenGLSurface {       // the only seam between windowing and the OpenGL renderer
    bool makeCurrent(), swapBuffers(), setSwapInterval(), supportsSwapControl()
    getProcAddress(name), framebufferSize()
};
```

`WindowDescription` has the title, size, resizability and fullscreen flag, and an optional
`applicationId` (reverse DNS): X11 uses it as the window's class (`WM_CLASS`, default
`Schuimm`), which a desktop entry's `StartupWMClass` names. The game player sets it from the
game's export settings ([Releasing.md](Releasing.md)). `showErrorMessage` is for errors a
release must show although it has no console (a game file that cannot be opened); on macOS the
alert floats above other windows, since an application started from a shell may not become
active.

`WindowEvent` is a `std::variant` of `CloseRequestedEvent`, `WindowResizedEvent`,
`FocusChangedEvent`, `MinimizedChangedEvent`, `FullscreenChangedEvent`, `KeyEvent`,
`MouseButtonEvent`, `MouseMovedEvent` and `MouseWheelEvent`.

Each backend is a set of `final` classes behind these interfaces plus the free function
`createNativePlatform()`. CMake compiles exactly one backend (`cmake/PlatformSelection.cmake`).

## Windows (Win32 + WGL), `Source/Platform/Windows`

**Window creation.** `Win32Platform` registers one window class with `CS_OWNDC` (OpenGL needs a
private, persistent device context) and makes the process DPI-aware (per-monitor v2 → per-monitor →
system, resolved dynamically so the binary still loads on Windows 7). `Win32Window` creates a
`WS_OVERLAPPEDWINDOW`, passes `this` through `CREATESTRUCT` and stores it in `GWLP_USERDATA`; the
static window procedure forwards messages to the instance. Sizes are logical (scaled by
`GetDpiForWindow`/`LOGPIXELSX`); `WM_DPICHANGED` applies the suggested rectangle.

**Messages.** `WM_CLOSE` becomes a `CloseRequestedEvent` (DefWindowProc is not allowed to destroy
the window). `WM_SIZE` reports resizes and minimisation. Keys use the hardware scan code from
`lParam` (layout-independent) with the extended-key bit; `WM_SYSKEYDOWN` is handled so Alt/F10
work as normal keys, `SC_KEYMENU` is swallowed so pressing Alt does not freeze the loop in the
menu modal loop, and Alt+F4 is still passed on. Mouse buttons use `SetCapture` while held; wheel
deltas are divided by `WHEEL_DELTA`.

**Modal loops.** While the user drags or resizes the window, `DefWindowProc` runs its own message
loop and `pollEvents()` does not return. `WM_ENTERSIZEMOVE` starts a timer; `WM_TIMER` and
`WM_SIZE` invoke the live-resize callback so the application keeps updating and drawing.

**Fullscreen.** Borderless: the style is switched to `WS_POPUP` and the window covers the
monitor's rectangle (`MonitorFromWindow`/`GetMonitorInfo`). The windowed placement is saved and
restored. No display mode change happens.

**OpenGL context.** Modern WGL context creation is a three-step process because `opengl32.dll`
only exposes OpenGL 1.1 and legacy `wglCreateContext`:

1. Create a hidden bootstrap window, set a classic `PIXELFORMATDESCRIPTOR` format, create a legacy
   context, make it current, and query `wglGetExtensionsStringARB`. From it load
   `wglChoosePixelFormatARB`, `wglCreateContextAttribsARB` and `wglSwapIntervalEXT`.
2. Destroy the bootstrap window and context. A window's pixel format can be set only once,
   which is why the bootstrap needs a window of its own.
3. On the real window, choose an accelerated RGBA8/D24S8 double-buffered format with
   `wglChoosePixelFormatARB`, apply it with `SetPixelFormat`, and create the context with
   `WGL_CONTEXT_MAJOR/MINOR_VERSION_ARB = 3.3` and `WGL_CONTEXT_CORE_PROFILE_BIT_ARB`.

`getProcAddress` uses `wglGetProcAddress`, falling back to `GetProcAddress(opengl32.dll)` for
OpenGL 1.1 entry points (and for drivers that return the sentinels 1, 2, 3 or −1). VSync uses
`WGL_EXT_swap_control`. The demo exports `NvOptimusEnablement`/`AmdPowerXpressRequestHighPerformance`
so hybrid laptops use the discrete GPU.

## macOS (Cocoa + NSOpenGLContext), `Source/Platform/macOS`

**Application lifecycle.** `CocoaPlatform` sets up `NSApplication` without a nib: regular
activation policy, a minimal menu bar (Hide, Quit ⌘Q, Minimize ⌘M, Enter Full Screen ⌃⌘F),
`finishLaunching`, and activation. The engine drives the event loop itself with
`nextEventMatchingMask:untilDate:distantPast` + `sendEvent:` instead of `[NSApp run]`.
Because `[NSApp run]` is not used, nothing would drain the objects that AppKit and Apple's
OpenGL implementation autorelease while a frame is updated and rendered: about a dozen per frame
(window titles, Metal command objects created by GL calls), which leaked before Milestone 1.5.
The platform therefore owns a per-frame autorelease pool (`CocoaFramePool`, the only file
compiled without ARC, because it needs `NSAutoreleasePool`). `pollEvents()` and `waitEvents()`
drain the previous frame's pool and open a new one, so each iteration of the main loop runs
inside one pool. With `OBJC_DEBUG_MISSING_POOLS=YES` the main thread reports no objects
autoreleased without a pool.
`applicationShouldTerminate:` returns `NSTerminateCancel` and turns ⌘Q, the Quit menu item or
logout into close requests, so shutdown always runs through the engine and releases GL
resources deterministically. A local event monitor forwards key-up events while ⌘ is held,
which AppKit otherwise swallows.

**Window.** `CocoaWindow` owns an `NSWindow` (`releasedWhenClosed = NO`, ownership stays with ARC)
whose content view is `SchuimmContentView`, a flipped `NSView` (y grows downwards, as in the
engine) with `wantsBestResolutionOpenGLSurface` for Retina. The view receives keys (`keyDown:`,
`keyUp:`, `flagsChanged:` with device-dependent masks to tell left and right modifiers apart),
mouse buttons, movement (via a tracking area) and scroll events (`hasPreciseScrollingDeltas`
trackpad pixels are scaled to approximate wheel lines). `SchuimmWindowDelegate` turns
`windowShouldClose:` (returns `NO`), resizes, backing-scale changes, key/resign, miniaturise,
occlusion and fullscreen transitions into events. A window that is minimised or fully occluded
is reported as minimised: AppKit does not throttle `flushBuffer` for invisible windows, so
rendering them would spin at thousands of frames per second even with VSync on.

**Fullscreen** uses the native fullscreen space (`toggleFullScreen:` with
`NSWindowCollectionBehaviorFullScreenPrimary`). It animates asynchronously;
`FullscreenChangedEvent` arrives when the transition completes.

**OpenGL context.** `NSOpenGLPixelFormat` with `NSOpenGLPFAOpenGLProfile =
NSOpenGLProfileVersion3_2Core`, accelerated and double-buffered, RGBA8/D24S8. macOS offers no
way to request exactly 3.3: the 3.2 core profile returns the newest core version available
(4.1 on all supported Macs), so the renderer stays within the 3.3 feature set and checks the
version. The context is attached with `setView:`, receives `update` on every geometry or backing
change, uses `NSOpenGLContextParameterSwapInterval` for VSync, and is released with
`clearDrawable`. Entry points come from `dlsym` on `OpenGL.framework`. NSOpenGL is deprecated
since 10.14 but remains the native OpenGL path; `GL_SILENCE_DEPRECATION` is set.

Objective-C types never appear in engine-facing headers. The backend-internal headers
(`CocoaWindow.h`, …) are only included by `.mm` files, which are compiled with ARC.

## Linux (X11 + GLX + XKB), `Source/Platform/Linux/X11`

**Display and visual.** `createNativePlatform` opens the display, requires GLX ≥ 1.3 and picks a
`GLXFBConfig` (RGBA8, D24S8, double-buffered, true colour) *before* any window exists, because on
X11 the framebuffer configuration determines the window's visual. Windows are created with that
visual and a matching colormap.

**Keyboard (XKB).** `XkbSetDetectableAutoRepeat` stops the server from inventing KeyRelease
events for held keys. A 256-entry key-code table is built from the XKB key *names* (`AC01`,
`FK11`, …, physical positions, independent of layout) with a keysym fallback
(`XkbKeycodeToKeysym`). It is rebuilt on `MappingNotify`. Auto-repeat presses are flagged
`repeat`.

**Events.** `WM_DELETE_WINDOW` (via `WM_PROTOCOLS`) is the close request; `ConfigureNotify`
reports resizes; `FocusIn/FocusOut` (ignoring grab-induced ones) focus; `_NET_WM_STATE` and
`WM_STATE` property changes report fullscreen and minimisation; buttons 4–7 are wheel notches.
`waitEvents` uses `poll()` on the connection's file descriptor.

**Fullscreen** follows EWMH: a `_NET_WM_STATE` client message (add/remove
`_NET_WM_STATE_FULLSCREEN`) is sent to the root window, and the window manager's property
change confirms it. Without an EWMH window manager (e.g. bare Xvfb), fullscreen is reported as
unavailable.

**OpenGL context.** `glXCreateContextAttribsARB` (requires `GLX_ARB_create_context_profile`)
with 3.3 core attributes. Because failures are reported as asynchronous X protocol errors, which
by default terminate the process, creation runs inside a scoped error trap
(`XSetErrorHandler` + `XSync`). `glXMakeCurrent` during creation runs inside the same trap.
VSync uses `GLX_EXT_swap_control`, falling back to `GLX_MESA_swap_control`.

**X protocol errors.** Xlib's default error handler prints the error and calls `exit()`, which
skips every destructor: the OpenGL context is not released and the log is not flushed. While an
`X11Platform` exists it installs a handler that logs the error (error text, request code,
resource id) at error level and lets the program continue. The previous handler is restored
when the platform is destroyed, and the scoped trap above temporarily replaces the logging
handler. The handler's logger pointer is process-wide state, as Xlib requires, confined to the
backend. Losing the connection to the X server (an I/O error) still terminates the process,
because Xlib does not allow continuing after it.

**Header hygiene.** Xlib defines macros such as `Status`, `Bool` and `None`.
`X11Headers.h` is the only place they are included, always after engine headers, and it
`#undef`s `Status`, which would otherwise collide with `schuimm::Status`.

## File system (`Source/Platform/FileSystem`, target `schuimm_filesystem`)

The engine does not use `std::filesystem`: libc++ only provides it from macOS 10.15, and the
deployment target is 10.13. A small layer of its own provides what the engine needs, separate
from the windowing backend, so tools and headless tests can link it without a display:

| File | Contents |
|---|---|
| `Path.h/.cpp` | Pure UTF-8 string functions, no I/O: `normalise`, `join`, `parent`, `fileName`, `extension`, `isAbsolute`, `rootOf`, `makeAbsolute(path, base)`. Results use `/` on every platform. A `PathStyle` (`Posix` / `Windows`, default: host) selects the root syntax (`/` versus `C:/` and `//server/share/`), so the Windows rules are unit-tested on every OS. |
| `FileSystem.h` | Operations: `fileInfo`, `linkInfo` (does not follow links: reports `Link`), `listDirectory` (sorted, without `.`/`..`), `readFile` (with a size limit), `readFileRange`, `writeFile`, `writeFileAtomically`, `createDirectory`, `createDirectories`, `remove`, `rename` (a file or
directory within one volume, never over an existing entry: `AlreadyExists`), `executablePath`, `executableDirectory`, `userDataDirectory`. |
| `Posix/PosixFileSystem.cpp` | macOS and Linux: `stat`/`lstat`, `opendir`/`readdir`, `open`/`read`/`pread`/`write`, `fsync` (`F_FULLFSYNC` on macOS), `rename`, `mkdir`, `rmdir`/`unlink`. Executable path from `_NSGetExecutablePath` + `realpath` (macOS) or `/proc/self/exe` (Linux). User data: `sysdir` Application Support (macOS), `$XDG_DATA_HOME` or `~/.local/share` (Linux). |
| `Windows/Win32FileSystem.cpp` | Wide-character Win32 APIs (`GetFileAttributesExW`, `FindFirstFileExW`, `CreateFileW`, `FlushFileBuffers`, `MoveFileExW`, `CreateDirectoryW`, `GetModuleFileNameW`, `SHGetKnownFolderPath(FOLDERID_LocalAppData)`, …). UTF-8 is converted to UTF-16 (invalid UTF-8 is an `InvalidArgument` error, not replaced), `/` to `\`, and absolute paths longer than 247 characters get the `\?\` prefix. |

Every operation returns `Result`/`Status`. The same situation gives the same `ErrorCode` on every
platform (`NotFound`, `PermissionDenied`, `AlreadyExists`, `InvalidArgument`, otherwise
`IoFailure`), and the message names the operation, the path and the OS's own reason. Relative
paths are passed to the OS unchanged and therefore resolve against the current directory. Engine
code avoids that by building absolute paths with `path::makeAbsolute` from an explicit base
(see [Resources.md](Resources.md)).

**Atomic replacement.** `writeFileAtomically(path, data, options)` writes a new temporary file in
the target's directory (`options.temporaryPrefix` plus 12 random characters; created exclusively
and never through a link: `O_EXCL | O_NOFOLLOW`, `CREATE_NEW`), writes all of `data`, flushes it to
the device, closes it, runs the optional `verify` callback on it and renames it over the target.
Until the rename the old file is untouched, and every failure removes the temporary file. The
rename is the commit point: `rename` on POSIX, `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)` on
Windows. On POSIX the directory is then `fsync`ed so the rename itself survives a power loss; a
failure there cannot be undone and is returned as `durabilityWarning` with the write counted as
done. Windows has no directory sync; `WRITE_THROUGH` makes the rename reach the device before
`MoveFileExW` returns. `F_FULLFSYNC` (macOS) asks the drive to empty its cache; file systems that
refuse it get `fsync`. A test seam, `options.beforeStep`, can fail any step
(`AtomicWriteStep`).

## Adding a Wayland backend

The engine-facing API needs no change. The steps:

1. Add `Source/Platform/Linux/Wayland/` with `WaylandPlatform`, `WaylandWindow` and an
   **EGL-based** `WaylandOpenGLSurface` (`wl_egl_window` + `eglCreateContext` with
   `EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT`, `eglGetProcAddress`, `eglSwapInterval`).
   `OpenGLSurface` already abstracts exactly what EGL provides, and the OpenGL renderer would
   work on it unchanged.
2. Implement windows with `xdg-shell` (`xdg_toplevel` close/configure/fullscreen events map
   directly onto `CloseRequestedEvent`, `WindowResizedEvent` and `FullscreenChangedEvent`),
   input with `wl_seat`/`wl_keyboard`/`wl_pointer`, and keyboard translation with
   **libxkbcommon**. Wayland delivers evdev key codes; their XKB key names are the same `AC01`
   style names that `translateXkbKeyName` already maps. Window decorations need
   `xdg-decoration` or client-side decorations (e.g. libdecor).
3. Generate protocol code with `wayland-scanner` in CMake, add `Wayland` to
   `SCHUIMM_LINUX_BACKEND`, and select the sources in `Source/Platform/CMakeLists.txt`.
4. Optionally build both backends and choose at run time in `createNativePlatform`
   (`WAYLAND_DISPLAY` set → Wayland, else X11). Only that function changes.

Today the X11 backend runs on Wayland desktops through Xwayland (verified on Debian 13 GNOME).

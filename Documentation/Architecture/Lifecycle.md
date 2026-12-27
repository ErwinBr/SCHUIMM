# Application lifecycle and main loop

## Composition (EngineDemo/main.cpp)

```text
Logger  →  AssetLocator (explicit root, or next to the executable)
        →  Platform (createNativePlatform)  →  Window  →  OpenGLSurface
        →  GraphicsDevice (takes the surface)  →  AudioDevice (optional)  →  ScriptHost (optional)
        →  ApplicationListener (game)  →  Application
run():  onInitialize loads the scene (caches, textures, fonts, render targets, sounds)
        onShutdown releases them while the devices are still alive
teardown in reverse order: Application, listener, AudioDevice, GraphicsDevice(+surface), Window, Platform
```

Each creation step returns a `Result`; failures are logged with their reason and the program
exits with code 1. Audio is the exception: if no output device can be opened, the demo logs a
warning and runs without sound.

Order constraints:
* Every texture, render target, font and texture cache must be destroyed before the
  `GraphicsDevice`. The renderer counts them and verifies this.
* The `AudioDevice` must be destroyed before the platform. Its destructor stops the audio thread
  first. Sounds hold no reference to the device and may be released before or after it.
* The `AssetLocator` must outlive every resource cache that uses it.

## States

```text
Created ──run()──► Running ◄──────► Suspended
                      │   minimised /   │
                      │   occluded /    │
                      │   (unfocused*)  │
                      └──► Stopping ◄───┘   requestQuit() or accepted close request
                               │
                               ▼
                            Stopped        onShutdown() has run, run() returned
```

`*` only with `ApplicationSettings::pauseWhenUnfocused`.

* `run()` calls `onInitialize`; an error aborts with state `Stopped` and is returned.
* A `CloseRequestedEvent` (window close button, Alt+F4, ⌘Q, WM_DELETE_WINDOW) asks
  `onCloseRequested`, which may veto it.
* **Suspension.** While minimised (or occluded on macOS) the loop neither updates nor renders and
  blocks in `Platform::waitEvents(0.1 s)` instead of spinning. On resume `Clock::resetDelta()`
  makes the next delta 0, so the time spent suspended never appears as one huge step.
* **Discarded time.** `Application::discardElapsedTime(duration)` (`Clock::discard`) takes that
  much off the next delta, never more than has passed: for work that stalls the loop on purpose,
  such as saving and loading a game (SaveFiles.md, "Time"), while the frame's own time counts.
* **Focus loss** releases all keys and buttons (`InputState::releaseAll`), because their
  key-up events will be delivered to another application.

## Main loop

One iteration of `Application::run()`:

```cpp
platform.pollEvents();            // or waitEvents() while suspended
dispatch window events;           // InputState and listener.onWindowEvent, in queue order
if (running) {
    input.update();               // pressed/held/released for this frame
    const double dt = clock.tick();
    listener.onUpdate(app, dt);
    if (scripts) scripts->update(dt); // resume due script coroutines (cooperative, never blocks)
    if (framebuffer not empty) {
        if (!graphics.beginFrame()) break; // log failure, run shutdown and return the error
        listener.onRender(app, graphics.renderer());
        graphics.endFrame();
        graphics.present();       // swap; blocks for vblank when VSync is on
    }
    if (audio) audio->update();   // release sounds of finished playbacks
}
```

While suspended, the audio output is paused as well (`AudioDevice::pauseAll()`) and resumed
with the application.

On macOS each iteration runs inside an autorelease pool that `pollEvents()`/`waitEvents()`
drains and renews (see [Platform.md](Platform.md#macos-cocoa--nsopenglcontext-sourceplatformmacos)),
because the engine drives the event loop itself instead of `[NSApp run]`.

This follows the loop structure requested for the milestone. Platform event processing and
`input.update()` are split by an explicit dispatch step, and presenting is part of the graphics
device because the device owns the context.

## Timing

`Clock::tick()` measures with `std::chrono::steady_clock` (QPC / `mach_absolute_time` /
`CLOCK_MONOTONIC`), clamps the returned delta to `ClockSettings::maximumDeltaSeconds`
(0.25 s), and keeps rolling statistics (average/min/max frame time and FPS over 120 frames,
computed from the unclamped measurements). The clamp protects the simulation against stalls
the loop cannot see: debugger breaks, drags on platforms without a refresh callback, system sleep.

## Scripts

The optional `ScriptHost` service is updated once per frame, right after `onUpdate`, with the
same clamped delta, so script `wait()`s run on game time. While the application is suspended
nothing is updated, and the first frame after a resume has a delta of 0, so waits pause with the
game. The listener registers its natives and starts coroutines in `onInitialize`, and stops them
in `onShutdown` (natives usually refer to listener-owned objects). See
[Runtime.md](../Scripting/Runtime.md#scripthost-and-the-game-loop).

## Modal loops and live resize

On Windows (`WM_ENTERSIZEMOVE`…`WM_EXITSIZEMOVE`) and macOS (live resize), the OS runs a nested
event loop *inside* `pollEvents()` while the user drags the window. The backends call the window's
live-resize callback from inside that loop (Windows on `WM_SIZE` and a timer, macOS on
`windowDidResize:` during live resize). `Application` dispatches the queued events and runs one
update and render step. The callback is only honoured while `pollEvents()` is executing and never
re-entrantly, which the unit tests verify. X11 has no such loop.

## Threads

Everything runs on the main thread, except the audio backend's real-time thread, which only
mixes (see [Audio.md](Audio.md#threading-model)). The OpenGL context is made current when created
and before the device is destroyed; no other thread touches it.

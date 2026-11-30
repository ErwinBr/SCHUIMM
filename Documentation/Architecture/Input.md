# Input handling

## Flow

```text
Native backend queues window events
    │
Application drains events after polling
    ├─► InputState ─► per-frame C++ queries
    └─► onWindowEvent ─► AdventureInput ─► ScriptHost
```

## Keys are physical

`Key` names physical positions (US-QWERTY labels). Backends translate layout-independent codes:

| Platform | Source | Table |
|---|---|---|
| Windows | scan code from `lParam` bits 16–23 + extended bit 24 | `Win32KeyMap.cpp` |
| macOS | `NSEvent.keyCode` (kVK_* virtual key codes) | `CocoaKeyMap.cpp` |
| X11 | XKB key names (`AC01`, …) with keysym fallback | `X11KeyMap.cpp` |

So `Key::W` is always the key above `S`, on AZERTY or Dvorak too, which suits movement and shortcut
bindings. Text entry (characters, IME) is a separate concern for a later milestone. Keypad keys and
a few rare keys are not in `Key` yet and arrive as `Key::Unknown` (ignored).

## States

`InputState::update()` turns the edges seen since the previous frame into a per-frame
`ButtonState`:

| State | Meaning |
|---|---|
| `Up` | not down this frame or the previous one |
| `Pressed` | went down this frame (`wasPressed`) |
| `Held` | down this frame and the previous one (`isHeld`) |
| `Released` | went up this frame (`wasReleased`) |

`isDown()` is `Pressed || Held`. Rules covered by unit tests:

* Auto-repeat key-downs for a key that is already down are ignored (all backends also flag them as `repeat`).
* A press and release within one frame is reported as `Pressed`, then `Released` the next frame, so short taps are never lost.
* A release and re-press within one frame is a new `Pressed`.
* Focus loss calls `releaseAll()`, so keys held while switching applications come back `Released`.

## Mouse

* Position in window coordinates (logical units, origin top-left), `mouseDelta()` per frame, and
  `wheelDelta()` accumulated per frame in "lines" (+y away from the user; trackpad pixels on
  macOS are scaled by 0.1).
* Buttons `Left`, `Right`, `Middle`, `Extra1`, `Extra2` follow the same state machine. Windows
  captures the mouse while a button is down so releases outside the window arrive.
* `windowToVirtual()` maps a window position into the renderer's virtual resolution, accounting
  for HiDPI and letterbox bars. The demo's sprite uses it to follow the cursor.

## Adventure games

Forward drained events to `AdventureRuntime::collectInput(event)` through
`ApplicationListener::onWindowEvent`. `attachCursorDisplay` sets the initial window and
framebuffer sizes, presentation settings, focus and minimization for a graphical session.
Headless sessions can set them with `configureInput`. Resize events
update the native geometry in queue order. The renderer and input use the same
virtual viewport and letterbox calculation, including integer scaling and high DPI.

Adventure input has two views of the same events. The button and key queries report
the latest physical state at the time of the query. The event queue preserves each
accepted button or key transition, including a press and release in the same frame.
The queue captures each button's room position using the camera transform in effect when
it arrives. It also captures the entity picked across the visible interfaces and active room.
A suspended handler retains both values even when the camera or scene changes.
Mouse motion is coalesced to the latest relevant position per update. Wheel deltas
are delivered in lines for each accepted event.

Key repeat and duplicate transitions are ignored. Focus loss or minimization clears
held keys and buttons. Leaving the window or its playable viewport also clears held
mouse buttons. These resets do not synthesize script release callbacks. A tracked
pointer inside the viewport becomes eligible again when the window regains focus. A graphical
session samples the native pointer on startup and restoration, including when it is stationary.
Mouse callbacks use the focused, visible playable viewport, including when no room is
active. Button and motion positions use virtual-screen coordinates when there is no room
or camera. Button and keyboard events remain queued across room changes.
A captured reference to an entity from the previous room can expire before dispatch.

See [Adventure scripting input](Adventure.md#global-input-handlers) for examples.

## Testing without a device

`InputStateTests.cpp` drives `InputState` with synthetic events frame by frame; it acts as the
mock input implementation. `ApplicationTests.cpp` goes one level higher: a `MockWindow` queues
`KeyEvent`s and focus changes, and the tests check what the listener observes through `Application::input()`
and `onWindowEvent`. The adventure runtime tests queue synthetic events through `collectInput` and
run real compiled script handlers with no window or graphics device.

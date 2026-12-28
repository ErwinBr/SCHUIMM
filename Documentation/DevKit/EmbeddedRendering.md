# Embedded rendering

**Tools → Rendering Preview** opens a procedural landscape in a notebook page. No project is required. The preview creates no project files. It exercises a small RGBA texture, ordered sprite batches, transparent layers, a translated view, an offscreen render target and presentation into a resized window. The device composites its virtual 640 × 360 scene into the drawable with aspect-preserving borders.

## Boundary and lifetime

`Canvas.h` exposes a wx child window, a callback borrowing `Renderer2D` for one paint and a status callback. Editors can use the engine's evaluation code and renderer through that boundary. Only `Canvas.cpp` knows about wxGLCanvas, OpenGL context attributes and function lookup. A future backend can replace the surface and device factory behind that boundary.

1. wx owns the parent page, child drawable and event loop. There is no nested game application loop. The UI thread processes paint, size, visibility and DPI events. There is no animation timer in normal use.
2. On the first visible paint, the canvas requests a double-buffered core context. Windows uses WGL with an opengl32 fallback, macOS uses the 4.1 core pixel format and dynamic symbol lookup, and GTK uses GLX. wx 3.2's Cocoa CoreProfile helper requests 3.2, below the renderer's 3.3 requirement.
3. The canvas owns the context. The engine device owns the `OpenGLSurface` adapter, which borrows the canvas and context. Make the context current before initialisation and each frame. Convert client units to framebuffer pixels using the current content scale. The device presents through wx's buffer swap.
4. The example flushes queued sprites before releasing its temporary textures. Page deletion destroys the device first, then its context, then the native drawable. Project close, replacement and application exit all remove the preview. Rendering errors appear in the preview and Problems. The rest of the application remains available.
5. Smoke tests request readback to check sky, sun and letterbox colours. Normal painting never reads frames back. A successful window creation alone cannot prove rendering.

The preview stays in the central notebook. Docking a side panel resizes the drawable without reparenting it. Use X11 or Xwayland with `GDK_BACKEND=x11` and GLX on Linux. Native Wayland, driver reset recovery and alternative GPU APIs are outside Part I. See [Testing](Testing.md).

## Failure boundaries

On GTK check the actual GDK display with `GDK_IS_X11_DISPLAY` before building
wxGLAttributes. Those attributes already query GLX. Xwayland works when GTK selected
X11. Native Wayland shows a diagnostic and leaves project management available.
An X11 display also needs GLX and a compatible double-buffered format. wx 3.2.9
requires constructing a canvas on these ports. Hold it in a unique owner and
check its native state before adding it to the page. A failed canvas is disposed
of before substituting a diagnostic.

Context creation, activation and device initialisation report separate errors.
After an unrecoverable frame failure the canvas stops drawing, releases its device
and private context and retains the error in the page and Problems. Hidden pages
can bind a realised drawable directly. If binding fails, the device abandons GL
names and still destroys the C++ owners as described in [Graphics](../Architecture/Graphics.md).
Cocoa explicitly clears the preview's current context and drawable before wx releases
it. A different current context remains untouched on the abandonment path.

## Design canvases

Each [Design page](VisualAuthoring.md) requests a drawable-sized presentation target. After resize settles the canvas releases its texture cache and replaces the device if the target size changed. The context stays private to the tab. Painting and picking use the same presentation transform during resizing.

A tab schedules up to one image decoder and one font loader concurrently. It checks the asset chain and indexed fingerprint, reads up to 128 MiB per PNG and budgets 256 MiB of decoded RGBA textures per tab. Selection changes reuse textures. Only the UI thread uploads results still referenced with the same fingerprint. Project refresh invalidates replaced images. Closing signals cancellation and joins outstanding work. A decode already inside libpng may finish first. Workers never hold a window, session or GPU handle. The canvas releases cached textures before the device and destroys the context before the drawable.

The canvas samples the rendering surface for both frame setup and pointer checks. On GTK the surface queries the X drawable directly, even when another tab owns the current GL context. Size and DPI notifications invalidate the previous mapping immediately. A changed mapping or device replacement cancels an active drag before fitting the view again.

The image budget includes cached animation pages. Each frame reserves space for artwork visible in both the room and the editor. Hidden artwork and previous animation pages can stay cached while capacity remains. Visible elements sharing one page count it once. Rig nodes and sprite frames share page textures. Up to 16 font and size pairs per room use separate glyph atlases. Font sizes use the same visible-first policy. Budget exclusions are recalculated each frame, so hiding elements can restore textures and fonts without a file change. Glyph atlases and the rendering device are additional to the image budget. An inactive room releases its device, textures and fonts when the context can be activated. It retains the CPU scene and can finish an outstanding decode. Reactivating the tab resets the elapsed-time baseline and may require reloading artwork. The animation player keeps its position.

Engine resource parsing and pose evaluation use the indexed project and open buffers on the UI thread. Large dependency graphs can increase the cost of opening or changing a room. Playback reuses the loaded definitions. The timer measures elapsed time and skips manipulation intervals. Rendering uses the current frame rectangle, pivot, actor facing or rig pose. Text uses the same glyph metrics, alignment and paint helpers as the game.

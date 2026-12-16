# Verification and limitations

Run from the [enabled build](Building.md) with tests and tools enabled.

```sh
cmake --build Build/kit --target EditorTests BarePlayer schuimmc DevKit
ctest --test-dir Build/kit -R '^EditorTests$' --output-on-failure
ctest --test-dir Build/kit -R '^(BareGame|DevKit-.*)$' -V
```

On Debian use the following command for the display-dependent tests.

```sh
GDK_BACKEND=x11 LIBGL_ALWAYS_SOFTWARE=1 xvfb-run -a -s "-screen 0 1280x1024x24" ctest --test-dir Build/kit -R '^(BareGame|DevKit-.*)$' -V
```

| Check | Evidence |
| --- | --- |
| DevKit compilation | Validates the wx and engine link on the selected platform. |
| EditorTests | Headless descriptor, creation, damaged resource, relocation, preferences and replacement tests. |
| BareGame | Generates a fresh project, runs `schuimmc --compiled-assets … --archive …` and launches the archive with a five-frame limit and audio disabled through the existing game player. No icon or branding step. |
| DevKit-workspace | Starts wx, checks panes, restores saved and corrupt layouts, creates, closes and reopens a temporary project and exits. |
| DevKit-failure | Simulates unavailable graphics, verifies the diagnostic path and clean shutdown. |
| DevKit-preview | Checks actual engine output, resize, hide/show, repeated creation and destruction. Record the reported renderer and execution environment. |

The separate DevKit workflow compiles on Windows, macOS and Linux and runs headless tests on each. Hosted Windows and macOS jobs run the workspace and simulated failure checks. Linux runs wx tests under Xvfb with Mesa software rendering. The existing engine jobs retain their coverage and include EditorTests and, on display-enabled builds, BareGame. A display-less SSH session may lack desktop OpenGL even if the same computer supports it locally.
On Windows, a separate test copy of the executable beside Mesa's x64 opengl32.dll and
libgallium_wgl.dll can exercise software rendering with GALLIUM_DRIVER=llvmpipe.
Keep those DLLs out of normal build and release directories. The smoke test can request
a frame directly on the UI thread when a noninteractive desktop defers paint events.
For repeated platform creation under Xvfb, add -noreset to the X server arguments if
the display resets between clients.

## Manual checks on each desktop

1. Inspect the gallery, native menus, toolbar, focus order and shortcuts. Switch system appearance and the available preferences. Check contrast and label alignment.
2. Create a game with spaces and non-ASCII characters, close it and reopen through Recent. Try an existing folder and a damaged descriptor. Check that the open project survives. Introduce a game JSON error in a scratch copy and verify Problems.
3. Open the included ActorDemo descriptor. Test association on a game without a descriptor as described in [Projects](Projects.md). Compare the asset tree before and after. Only the adjacent descriptor should be new.
4. Dock, float, close and reopen each pane, resize splitters, maximise, quit and relaunch. Check normal and maximised bounds and restore the default layout. Repeat after disconnecting an external display.
5. Open Preview. Check the sun, mountains and water at different sizes, hide the tab, minimise, restore and move between displays with different scaling. Close the project with Preview visible. Repeat and exit. Record the OS, GPU and driver separately from software CI.

This milestone provides no resource browser, document editor, build launcher or export command. The sample scene is a renderer diagnostic. Artwork and fonts for games remain the designer's choice.

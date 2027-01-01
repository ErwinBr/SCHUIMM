# Reusable components

The UI links `devkit_controls`. Its public surface is [Design.h](../../Applications/DevKit/Design.h). Keep wx types here and in the UI, never in Editor Core.

* `property(grid, control, label)` adds a native label and an already-parented control to a two-column flexible grid. The dialog owns its controls. Use the same parent for labels and editors. The new project form demonstrates text, folder, numeric and checkbox rows.
* `diagnostic(parent, role, message)` creates a native label with semantic foreground colour. Pass a self-contained message that makes sense without colour. The gallery demonstrates the status roles alongside swatches and text styles.
* `onAppearance(window, apply)` applies semantic properties immediately and when system colours change. Bind to the control that owns the property.
* `font`, `colour`, `gap`, `margin` and `icon` are shared design decisions. See [Design System](DesignSystem.md).
* `createCanvas` is the [rendering boundary](EmbeddedRendering.md). A specialised editor should supply a draw callback and handle diagnostics. Keep device setup out of editor panels.

Menus, toolbar actions, overview buttons and accelerators share command IDs and the frame's dispatcher. Use native stock IDs where available. Keep menu state in sync with pane visibility and workspace ownership. Expose a command only when there is an operation to execute. The gallery is a development tool. It never writes game resources.

* `compactButton(parent, title, help)` supplies a native exact-fit button with a descriptive tooltip and accessible name. Inspect Fit in the Component Gallery.
* [DesignView](../../Applications/DevKit/DesignView.h) is what a document page expects from a visual editor: selection, properties, commands, diagnostics and suspension. VisualPanel, SheetPanel and AnimationPanel implement it.
* [TimelineView](../../Applications/DevKit/TimelineView.h) is the base of a timeline: ruler, events, playhead, zoom, scrolling and gestures. EventStrip is its event lane. TimelineBar has its buttons and the controls of a PreviewPlayback. ExposureLane is the timeline of sprite animations.
* [ToolRow](../../Applications/DevKit/ToolRow.h) supplies toggle and icon buttons and a command row that moves commands without room into an overflow menu. [Fields](../../Applications/DevKit/Fields.h) builds rows in the Properties pane. [Artwork](../../Applications/DevKit/Artwork.h) is the bounded image cache of a canvas, with the shared checkerboard and pivot marker.
* [VisualPanel](VisualAuthoring.md#implementation-boundaries) hosts a shared embedded canvas, wrapping toolbars, a status line and a numeric selection dialog. Supply a document reader and callbacks for model changes and selection.

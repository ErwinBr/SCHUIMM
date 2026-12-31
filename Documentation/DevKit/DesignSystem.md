# Design system

Use `Applications/DevKit/Design.h` and the `devkit_controls` target for shared visual decisions. Inspect **Tools → Component Gallery** on each supported desktop. Keep native controls and keyboard behaviour. Application preferences offer System, Light and Dark on macOS 10.14+. wxGTK and wxMSW in this build use the desktop's native appearance capabilities. There is no forced custom palette for native widgets.

| Element | Convention |
| --- | --- |
| Body, heading and code | Start with the parent's font. Use a larger bold heading and a native fixed-width family for code. |
| Layout | Use sizers. Convert the 8 DIP gap, 16 DIP outside margin and 20 DIP tool icons with the owning window's `FromDIP`. |
| Toolbar | Use stock bitmap bundles, text and descriptive help. Group project commands before view tools, separated by a divider. |
| Properties | Right-align labels in the first column and expand the editor in the second. Preserve tab order. |
| Focus, selection and disabled controls | Use native focus rings, selection and `Disable()`. Custom widgets use Focus, Selection and Disabled roles, plus a visible outline or state cue. |
| Diagnostics | Use Error, Warning or Success and an explicit text label. Colour alone is insufficient. |
| Modified document | Reserve Modified and a trailing `*` in the title for shared unsaved state once documents exist. |
| Dialogs | Use native button ordering and standard IDs. Name the affirmative action, preserve Escape to cancel and keep validation feedback actionable. Default to declining file creation for association. |
| Canvas and overlays | Use Canvas for the surround, Grid for guides and Selection and Focus for editor overlays. Keep the game's authored colours intact. |

Resolve semantic colours when drawing or refreshing custom content. Re-evaluate metrics on display changes. Add missing roles and components centrally and demonstrate them in the gallery before introducing a second use. Future editors must share these controls and conventions.

## Resource property controls

Use the shared property grid, numeric field and value dialog for coordinates, rectangles, scalars and collection entries. Use the filtered picker for file properties and keep manual relative path entry available. Use a native colour chooser for hexadecimal colours. The component gallery includes editable numeric, choice and checkbox examples. Source syntax styles use semantic colours with native selection and caret colours. Preserve focus and selection on passive refreshes.

## Live appearance

Resolve `colour(role)` during each paint. For an explicit property, use the window as
the subscription owner. For example, an existing error label can follow changes with

```cpp
onAppearance(*label, [label] { label->SetForegroundColour(colour(Role::Error)); });
```

The helper applies the property immediately and binds to the window's native
`wxEVT_SYS_COLOUR_CHANGED` event. Keep propagation enabled with `Skip()` in other
handlers. Capture only objects that live at least as long as that window. Closing
the window removes the binding.

System is the default. wxWidgets resolves the effective application appearance on
macOS, including an explicit override. Applying a preference also sends the system
colour event to each live top-level window, including open dialogs and floating
panes. GTK follows native settings. wxMSW 3.2 can report a dark preference while
controls still use a light background. Resolve that palette from the actual window
and text colours. Keep selection, focus and disabled
colours tied to system roles. Repaint custom grids and overlays on notification.
The preview resolves Canvas for both the scene surround and the presentation
border every frame. Changing the theme preserves its context and device.

## Source controls

JSON and [script](Scripts.md) editors use the code font, system text and window
colours and native selection colours. Refresh Scintilla styles, caret, fold markers
and indicators when the appearance changes. Keep token styling separate from
diagnostic indicators. Pair error squiggles and warning dots with text in Problems.
Use the workspace tree and report list conventions for the outline and search results.

## Build commands and output

The Build menu and toolbar share command IDs and availability. Keep separate
Cancel and Stop actions for compilation and playtesting. Use stock icons with
labels and tooltips. Show phase names and resource counts in the existing
Output pane using the code font. Prefix player and stderr lines. Keep previous
messages available after exit and provide Follow Output and Clear Output.
Problems uses neutral text with explicit severity, origin, build number and
freshness. Source indicators retain the semantic error and warning roles.

Export Settings uses the shared property grid, native controls, image picker
and dialog buttons. Export Game labels each target with the proposed launcher
path and disables unavailable packages. Progress uses Output and failures
use Problems. No additional colour palette or workspace panel is introduced.

## Design controls

Use wrapping contextual toolbars with native compact buttons, checkboxes and shared DIP spacing. Keep the five equal-sized tool icons together in one row. Give each a name and a tooltip, and keep exactly one pressed. Grid, Snap and Overlays use independent native toggle buttons. Match both types of toggle to the neighbouring Fit button height and native border. Use the same font for the Properties grid and plain text. Separate sections with one empty row. Group transform fields in the editable Properties pane. The Component Gallery includes the Fit button beside numeric and toggle examples. Canvas, Grid, Selection, Focus, Disabled and Error roles colour the surroundings, grid, outlines, anchor, locks and missing-art markers. Outline draggable pivots in black and draw the cross in red, changing to white on hover or drag. Use the same positions and coordinate mapping for drawing and hit testing. Pair markers with text in Properties or Problems. Preserve the authored artwork colours across appearance changes.

Use compact buttons for Elements and preview playback. Keep eye and padlock icons aligned with Project Explorer rows, immediately left of the vertical scrollbar. A dash indicates a mixed folder. Display inherited choices with their resolved values and offer the native colour chooser beside editable hex codes. Show mixed values without applying them until edited. Use the existing resource picker for file selection. The Focus and Canvas roles distinguish the small centre-dot marker for an object without artwork from a crossed placeholder for unavailable artwork.

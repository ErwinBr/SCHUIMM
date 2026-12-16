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

# Text

Text rendering is split over three layers:

| Part | Library | Graphics API? |
|---|---|---|
| `FontFace`: font file loading, glyph lookup, rasterisation, outlines, metrics, kerning (FreeType) | `schuimm_resource` | no |
| `TextBlock`: text block layout with wrapping and alignment, from glyph metrics only | `schuimm_core` | no |
| `GlyphMetricsCache`: a face's metrics at one size, for `TextBlock` | `schuimm_graphics_resources` | no |
| `TextLayout`: UTF-8 decoding, measuring, line breaks, alignment, glyph placement (EngineDemo) | `schuimm_graphics` | no |
| `Font`: glyph cache, outline masks and atlas pages on dynamic textures; `drawTextBlock` | `schuimm_graphics_resources` | through `Renderer2D` only |

Adventure games use text through **text objects** and, later, speech: both are laid out with
`TextBlock` and drawn with `drawTextBlock` (see [Text objects](#text-objects)).

## Unicode

All engine text is UTF-8. `Core/Text/Utf8.h` decodes it to code points (`utf8::decodeNext`):
* every ill-formed sequence becomes U+FFFD: overlong forms, surrogates, values above U+10FFFF,
  stray continuation bytes and truncated sequences;
* following Unicode's "maximal subpart" rule, so decoding never stops or skips valid text.

A character is a code point, never a byte. Glyph lookup uses the font's Unicode character map.
Any code point the font covers can be drawn, which includes all of Latin-1 and Latin Extended
in Noto Sans (é è ë ï ü ö ä ç ñ ß €, ...). There is no shaping: each code point maps to one
glyph, so scripts that need contextual forms (Arabic, Indic) or bidirectional layout are not
supported, and combining sequences are not composed.

## Fonts (`FontFace`)

```cpp
ResourceCache<FontFace> fonts(locator, loadFontFace);
auto face = fonts.load(ResourceId<FontFace>::parse("Fonts/NotoSans-Regular.ttf").value());
```

* Loads TrueType and OpenType fonts (`.ttf`; `.otf` with TrueType or CFF/PostScript outlines;
  the first face of a `.ttc`) from memory; the bytes are kept for FreeType. Designers need not
  know which outline format a font uses. Other data fails with `InvalidData`.
* One FreeType library per face: no global state. Rasterising changes FreeType's state, so a
  face is used from one thread at a time.
* `rasterize(glyph, pixelSize)` produces an 8-bit coverage bitmap with bearings and advance.
  It uses FreeType's light auto-hinting, which keeps glyphs crisp at small sizes without
  distorting their shapes.
* `metrics(pixelSize)` gives ascender, descender and line height; `kerning(left, right, size)`
  the pair adjustment.
* **Kerning** comes from the legacy `kern` table or, with FreeType's
  `TT_CONFIG_OPTION_GPOS_KERNING` (enabled), from simple GPOS pair adjustment. Modern fonts such as
  Noto Sans keep their kerning only in GPOS. FreeType's basic GPOS reader rejected the whole table
  when the `kern` feature also contained contextual lookups. That is patched to skip such
  lookups (see [`ThirdParty/README.md`](../../ThirdParty/README.md)); class-based and contextual
  kerning beyond simple pairs is not applied.

## Glyph atlas (`Font`)

```cpp
auto font = Font::create(renderer, *face, {16 /* px */, TextureFilter::Linear});
drawText(renderer, **font, "Café crème", {16, 10}, {Color::white(), TextAlign::Left});
```

* A `Font` is one face at one pixel size. Glyphs are rasterised on first use and cached by code
  point. Code points that map to the same glyph share one atlas entry.
* Glyph images go into **atlas pages**: 512×512 dynamic textures by default. The pages are
  filled by a shelf packer with one pixel of padding, so linear filtering does not bleed between
  neighbours. When the current page is full, a new page is added, up to `maxPages` (4). Glyphs
  never move, so the atlas is never rebuilt and texture coordinates stay valid. Adding a glyph
  uploads only its rectangle (`updateTexture`).
* Pages hold premultiplied white with the coverage as alpha, so the text colour is the sprite
  tint and text batches with all other sprites (one atlas page is one texture slot).
* By default printable ASCII and Latin-1 are rasterised when the font is created, so typical
  Western European text adds nothing while a frame is drawn.
* **Missing glyphs.** A code point the face does not cover is drawn with the face's `.notdef`
  glyph (glyph 0), or `?` if `.notdef` is empty, and is listed in `missingCodepoints()`. A glyph
  that no longer fits into the atlas is drawn as nothing but still advances the pen
  (`failedGlyphCount()`).
* **Lifetime.** A `Font` owns its atlas textures and shares the `FontFace`; it must be destroyed
  before the graphics device.

## Layout (`TextLayout`)

* `drawText(renderer, glyphs, text, position, style)` draws UTF-8 text through the sprite batch.
  `position` is the top of the first line; `style` sets colour (straight alpha), alignment, layer
  and line spacing.
* `'\n'` starts a new line. Each line is aligned on its own: `Left`, `Center` or `Right` relative
  to `position.x`.
* Kerning is applied between neighbouring glyphs.
* Glyph positions are rounded to whole view units, so with the identity view glyphs map 1:1 onto
  target pixels.
* `measureText` returns the block size: the widest line, and the number of lines times the
  rounded line advance. `measureLine` measures one line. The demo sizes its help panel this way.
* `measureText`/`drawText` do not wrap: they break lines only at `\n` (the EngineDemo uses
  them). Wrapping at a maximum width is done by text blocks (below), which text objects and
  speech use. Neither justifies, shapes or handles bidirectional text.
* Text is drawn in whatever view is current. In world space it moves and scales with the camera
  (the demo's shop signs); in screen space it stays fixed (the UI). Because glyphs are rasterised
  at one pixel size, text magnified by a camera zoom or by the window scale is resampled. For
  sharp text at another size, create a `Font` at that size.

## Text blocks (`Core/Text/TextBlock.h`)

`layoutTextBlock(metrics, text, settings)` lays out a UTF-8 string from **metrics only**: the
glyph index, advance and kerning of each code point and the font's ascender and line height.
It needs no rasteriser, texture or GPU, so a headless session measures text exactly like a
session that draws it, and measuring right after a change needs no frame. The result is every
glyph's pen position (relative to the block's top-left corner), the block size and the line
count. Drawing (`drawTextBlock`) places the glyph images at those positions, and picking uses
the block's rectangle, so text is drawn exactly where it is measured and picked.

* `'\n'` starts a line; `'\r'` is ignored; a tab counts as a space.
* With a maximum width (`maxWidth > 0`), lines wrap at spaces. Spaces at a break are dropped
  from both lines; spaces an author puts at the start of a paragraph stay.
* A word wider than a whole line is broken between code points, at least one per line. A width
  narrower than one glyph therefore gives one code point per line, and layout always ends: its
  work and memory are linear in the text length.
* Every line advances by the font's line height plus `lineSpacing` extra pixels, rounded to
  whole pixels.
* The block is padded on every side by the outline width, and its size includes that padding:
  measuring an outlined text gives the space it really covers. `maxWidth` includes the padding.
* Each line is aligned within the block: left, centre or right. `alignBlock(anchor, size,
  horizontal, vertical)` places the block on its anchor (the object's position): the left edge,
  centre or right edge, and the top, middle or bottom, are on the anchor.
* No shaping, ligatures, bidirectional text or Unicode line breaking (UAX #14): a code point is
  one glyph and only spaces are break opportunities. Text without spaces (Chinese, Japanese)
  breaks between any code points once it reaches the width.

`GlyphMetricsCache` implements the metrics for a `FontFace` at one pixel size and caches each
advance and kerning pair. It loads glyphs with the same FreeType flags as rasterisation, so the
advances agree with the drawn glyphs. A code point the font does not cover maps to `?` (or
`.notdef` without one), the same glyph drawing then shows.

## Outlined text

Adventure speech has to stay readable over busy backgrounds, so text can have an **outline**: a
border of `outline_width` pixels (1 to 32) in its own colour around every glyph.

* **Masks, not offset copies.** `FontFace::rasterizeOutline(glyph, size, width)` strokes the
  glyph's vector contours with FreeType's stroker (`FT_Glyph_StrokeBorder`, round joins and
  caps) and fills the outside border: the glyph grown by `width` pixels on every side. Counters
  (the hole of an `o`) shrink accordingly. This is one rasterised mask per glyph and width, not
  eight offset draws of the glyph, so it is exact at every width and costs one quad.
* **One atlas, two masks.** `Font::glyphImage(glyph)` and `Font::outlineImage(glyph, width)` are
  cached by glyph (and width) in the same atlas pages, both as premultiplied white. The fill and
  outline colours are sprite tints, so changing a colour rasterises nothing. No shader change, no
  signed distance fields.
* **Order.** `drawTextBlock` draws every glyph's outline mask in the outline colour first, then
  every glyph in the fill colour: a glyph's outline never covers its neighbour's fill. Both are
  premultiplied "over", so a translucent fill shows the outline through it instead of a dark
  fringe, and the anti-aliased edges of fill and outline blend correctly.
* **Placement.** Glyph images land on whole units of the current view (the pen position is
  rounded, the bearings are whole pixels), so under an identity view text maps 1:1 onto pixels.
* **Checked by eye** (Milestone 4.6 review): Noto Sans (TrueType) at 14 and 32 px and Source
  Sans 3 (CFF) at 32 px, with outline widths 1, 2 and 4, magnified from an ActorDemo frame. The
  border is even all round, joins are round, accents get their own border, and there is no gap
  or dark seam between fill and outline. A wide outline on small text fills the small counters
  (the holes of `e` and `g` at 14 px with width 4): choose about 1 pixel of outline per 8 to 10
  pixels of font size for small text.

## Text objects

A room or interface object can show text instead of a sprite or animation. Its resource names
one of the game's **fonts** (`"fonts"` in the game resource: an id, a file and a pixel size) and
sets the text's appearance ([Rooms.md](Rooms.md#properties),
[ResourceFormats.md](ResourceFormats.md#the-game-resource)). The adventure session loads each
font once (`Adventure/GameFonts`): its face and metrics for layout at session start, its drawing
`Font` (atlas) when a renderer first draws with it. Up to 8 atlas pages of 512×512 per game font
(the low-level `Font` defaults to 4); a glyph that no longer fits draws as nothing, and the first
time that happens the session logs a warning naming the font ("the glyph atlas is full", or "a
glyph is larger than an atlas page"). Glyphs are never evicted and the atlas does not grow beyond
its pages; filled and outlined glyphs (one mask per outline width) share it.

* The object keeps a mutable copy of its appearance (`RoomObject::setText`) and its laid-out
  block, computed on first use after a change. Nothing is laid out again while it does not change.
* Room text objects are drawn in room space, sorted by depth with the other objects, and move and
  scale with the camera. Interface text objects are drawn in the scene's virtual-screen
  coordinates. With `pixel_perfect`, the block's top-left corner is rounded, and the same
  displacement moves its hit rectangle and an authored hit area.
* **Picking.** Without a hit area, a text object is picked anywhere inside its block's rectangle
  (outline included), so a click between letters or words still hits it. Empty text has no
  rectangle and is never picked. An authored `hit_area` replaces the rectangle.
* **Measuring.** `get_width`, `get_height` and `get_size` return the block's size rounded up to
  whole pixels, also for hidden objects; `get_hotspot` is the object's position inside the block.
* **Scripts** change the text and every property at run time (`set_text`, `set_text_font`,
  `set_text_color`, ...; [Adventure.md](Adventure.md#text-objects)). The new layout is measured
  at once, and the hover target follows it from the next frame.

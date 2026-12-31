# Sprites and spritesheets

A **sprite** is one piece of reusable artwork. A **spritesheet** (`*.sprites.json`) names
sprites across one or more image files, its **texture pages**, so that animations can refer to
artwork by name instead of repeating rectangles and pivots in every frame.

The code is in `Source/Animation` (library `schuimm_animation`):
- `Sprite.h`: `SpriteDefinition`;
- `SpriteSheet.h`: the loaded sheet;
- `SpriteSheetLoader.h`: the format.

Like the rest of that library, it depends on no graphics, actors, rooms or scripts. Animation
resources use it ([Animation.md](Animation.md)).

## Terminology

| Term | Meaning |
|---|---|
| Sprite | One piece of artwork: an image, a source rectangle in it and a pivot |
| Texture page | One image of a spritesheet |
| Spritesheet | A named collection of reusable sprites across one or more texture pages |
| Rig | A hierarchical collection of nodes ([Rigs.md](Rigs.md)) |
| Node | A transformation element that may show a sprite ([Rigs.md](Rigs.md)) |
| Pose | The evaluated appearance and transformations of a rig ([Rigs.md](Rigs.md)) |
| Animation clip | An authored animation timeline ([Animation.md](Animation.md)) |
| Track | A sequence of keyframes controlling a node property ([Rigs.md](Rigs.md)) |
| Playback channel | An independently playing animation (later parts) |
| Timeline frame | An authored unit of time at a clip's FPS |
| Exposure | The number of timeline frames for which a sprite is shown |

A sprite is not a timeline frame. One sprite shown for three timeline frames is still one
sprite, and several clips may show the same sprite.

## Sprites

`SpriteDefinition` holds three things:
- `image`: the image's asset path;
- `source`: a rectangle `[x, y, width, height]` in image pixels from the image's top-left
  corner, lying inside the image;
- `pivot`: the point that is placed at the sprite's position.

The pivot is in pixels relative to the source rectangle, on pixel *edges*:
- `[0, 0]` is the rectangle's top-left corner;
- `[width, height]` is its bottom-right corner.

This is SCHUIMM's pivot convention everywhere (rooms, actors, `SpriteBatcher`). A 64 × 128
character standing on the floor has its pivot at `[32, 128]`, between its feet. A pivot may lie
outside the rectangle, which is what trimmed artwork needs (see below). Mirroring a sprite
mirrors its pivot to `width − pivot.x`.

A sprite holds no pixels: copying one copies a path, a rectangle and a point. Sprites from a
sheet and sprites written directly in an animation frame are the same type, so nothing
downstream distinguishes them.

## The spritesheet format, version 1

```json
{
    "version": 1,
    "pages": {
        "front": "Actors/Hero/hero_1.png",
        "back": "Actors/Hero/hero_2.png"
    },
    "grids": [
        {
            "page": "front",
            "origin": [0, 0],
            "cell_size": [64, 128],
            "columns": 4,
            "rows": 2,
            "spacing": [0, 0],
            "pivot": [32, 128],
            "pivots": { "run_02": [30, 126] },
            "names": [
                "walk_01", "walk_02", "walk_03", "walk_04",
                "run_01", "run_02", null, null
            ]
        }
    ],
    "sprites": {
        "walk_05": { "page": "back", "source": [0, 0, 64, 128], "pivot": [32, 128] },
        "head": { "page": "front", "source": [0, 256, 20, 24], "pivot": [10, 90] }
    }
}
```

| Property | Type | Rules |
|---|---|---|
| `version` | integer, **required** | must be `1`; checked first ([ResourceFormats.md](ResourceFormats.md)) |
| `pages` | object, **required** | 1 to 64 pages; keys are page names (identifiers), values PNG asset paths |
| `grids` | array | at most 256 grids, described below |
| `sprites` | object | manually defined sprites; keys are sprite names (identifiers) |
| `sprites.<name>.page` | string, **required** | a page of this sheet |
| `sprites.<name>.source` | `[x, y, width, height]`, **required** | integers; width and height at least 1; inside the page |
| `sprites.<name>.pivot` | `[x, y]` | default `[0, 0]`; finite, at most 2^20 from the origin; may lie outside the rectangle |

A sheet has at least one sprite and at most 16 384, counting grid cells that have a name.

### Pages

A page is an ordinary image, loaded, cached and turned into a GPU texture like any other image.
Nothing assumes that a sheet's sprites share one texture, and an animation may show sprites from
any of a sheet's pages in any order.

Each page is subject to the image and texture size limits on its own:
- images up to 16 384 pixels per side decode;
- the GPU's texture size limit applies when the texture is made, and a page beyond it fails
  there with `cannot create texture for image '<page>': invalid texture size ...`
  ([Graphics.md](Graphics.md)).

SCHUIMM does not split pages or pack atlases at run time. Keep each page within the texture
limits of the machines you target: the device logs its maximum texture size at startup
([Graphics.md](Graphics.md)). Splitting artwork over several smaller pages costs nothing in
playback.

Several pages, and several sheets, may name the same image. They share one cached image header,
one decoded image and one texture.

### Sprite names and identity

Sprite names are unique in the whole sheet, across every page, grid and manual sprite. A sprite
is identified by its name only, not by its page or rectangle. You can therefore move artwork to
another page, or from a grid to a manual definition, without changing the animations that use
it.

Rectangles may overlap. Two sprites may use the same pixels with different pivots or crops.

### Grids

A grid cuts a regular area of a page into equal cells:

| Property | Type | Rules |
|---|---|---|
| `page` | string, **required** | a page of this sheet |
| `origin` | `[x, y]`, **required** | integers from 0; the top-left corner of the first cell |
| `cell_size` | `[width, height]`, **required** | integers from 1 |
| `columns`, `rows` | integer, **required** | from 1; at most 16 384 cells per grid |
| `spacing` | `[x, y]` | integers from 0, default `[0, 0]`: the gap between neighbouring cells |
| `pivot` | `[x, y]` | default `[0, 0]`; the pivot of every cell without its own, relative to the cell |
| `pivots` | object | optional; individual pivots `[x, y]` by the sprite name of a cell of this grid |
| `names` | array, **required** | exactly `columns × rows` entries: a sprite name, or `null` for an unused cell |

Cells are numbered **row-major**: left to right along the first row, then the next row down. The
cell in column `c` and row `r` (both from 0) is entry `r × columns + c` of `names`, at

```text
x = origin.x + c × (cell_size.width + spacing.x)
y = origin.y + r × (cell_size.height + spacing.y)
```

`pivots` is sparse: list only the cells that differ from the grid's `pivot`. An individual pivot
replaces the shared one completely. It is relative to the cell and follows the same rules as any
other pivot, so it may lie outside the cell. A key that does not name a cell of the same grid is
an error, which catches a renamed or unused cell. As with every optional property, `null` means
that `pivots` is absent.

Every cell must lie inside the page. A grid's cells become ordinary sprites when the sheet is
loaded; nothing about grids remains at run time.

### Mixed and packed sheets

One sheet can combine any number of grids and manual sprites, on any pages. Grids and manual
sprites can share a page. For example, a walk cycle can be a grid on part of a page while heads
and hands elsewhere on the same page are manual sprites.

Manual sprites suit packed and trimmed artwork:
- each has its own size;
- a trimmed sprite keeps the pivot it had before trimming, which may lie outside its rectangle.

For example, a head trimmed to 20 × 24 pixels whose figure stands 90 pixels below its top has
the pivot `[10, 90]`. SCHUIMM does not read rotated atlas entries, polygonal regions or the
formats of external atlas tools.

### Examples in the ActorDemo

- [`cook.sprites.json`](../../Applications/ActorDemo/Assets/Actors/Cook/cook.sprites.json): two
  pages, `cook_1.png` and `cook_2.png`, each with a grid (one cell left unused with `null`), and
  the talking frames as trimmed manual sprites on the second page: their pivots (`[13, 64]`,
  `[7, 64]`) keep the feet where the untrimmed cell had them. The walks, talking and stirring
  alternate pages with every drawing.
- [`mover.sprites.json`](../../Applications/ActorDemo/Assets/Actors/Mover/mover.sprites.json):
  one regular grid on one page.
- [`walker.sprites.json`](../../Applications/ActorDemo/Assets/Actors/Walker/walker.sprites.json):
  packed manual sprites of different sizes and pivots; the wave clip shows two of them twice.

## Validation

The usual rules of every engine format apply:
- unknown properties, duplicate keys and other versions are errors;
- errors are `InvalidData` with `"<file>: <property path>: <reason>"`;
- a missing page image keeps its own code (`NotFound`).

Some errors:

```text
Actors/Hero/hero.sprites.json: sprites.walk_03.source: rectangle [100, 0, 29, 64] is not inside page 'back' (128x64)
Actors/Hero/hero.sprites.json: grids[0].names: expected 8 names (4 columns x 2 rows; null for an unused cell), found 7
Actors/Hero/hero.sprites.json: grids[1].names[0]: duplicate sprite 'walk_01' (first defined by grids[0].names[0])
Actors/Hero/hero.sprites.json: grids[0]: the grid's cells reach [257, 64], outside page 'front' (256x128)
Actors/Hero/hero.sprites.json: sprites.hand.page: unknown page 'side'
Actors/Hero/hero.sprites.json: grids[0].pivots.jump_01: no cell of this grid is named 'jump_01'
```

How the checks work:
- **Page sizes** come from image headers (`loadImageInfo`, [Resources.md](Resources.md)). No
  pixels are decoded, no texture is made, and each distinct image is asked for once.
- **Counts** (pages, grids, cells, sprites) are checked before anything is allocated for them.
- **Grid extents** are computed in 64-bit integers, so they cannot overflow.

## Using sprites in animations

An animation resource gives each sheet it uses an alias and names sprites by alias and name
([Animation.md](Animation.md#the-animation-resource-format-version-1)):

```json
{
    "version": 1,
    "spritesheets": { "cook": "Actors/Cook/cook.sprites.json" },
    "clips": {
        "walk_east": { "fps": 12, "loop": true, "frames": [
            { "sheet": "cook", "sprite": "walk_east_1", "hold": 2 },
            { "sheet": "cook", "sprite": "walk_east_2", "hold": 2 } ] }
    }
}
```

An unknown alias or sprite fails when the animation loads. A clip may freely mix sprites from
different pages and sheets with standalone images: each frame resolves to a `SpriteDefinition`,
and a change of page is only a change of texture for the renderer, never of playback, timing or
saved state. Every page of every referenced sheet counts as media in the save compatibility
fingerprint, whether a clip shows it or not ([Snapshots.md](Snapshots.md#the-content-manifest)).

## Loading and sharing

`ActorLibrary` caches sheets by asset path, next to animation resources and image headers
(`room::ActorLibrary::loadSpriteSheet`). The chain is actor → animation → spritesheet → image
header, so:
- a sheet named by several animation resources is read once;
- a page image named by several pages or sheets has its header read once.

Loaded sheets are immutable and shared through `shared_ptr`. Tests decode them with
`decodeSpriteSheet` and a fake image-size function.

Sheets are edited visually in the [DevKit](../DevKit/Spritesheets.md).

## Tests

`Tests/Animation/SpriteSheetTests.cpp` covers:
- single-page and multi-page sheets;
- grid geometry (origin, spacing, row-major order, unused cells);
- individual grid pivots, their fallback and their validation;
- mixed and packed sheets;
- shared page images;
- every validation rule, including overflow and the count limits;
- loading through the resource caches.

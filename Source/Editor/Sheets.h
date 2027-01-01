#pragma once
#include "Editor/Definitions.h"
#include "Editor/References.h"
#include "Core/Image/Image.h"
#include <unordered_map>

namespace schuimm::editor::visual {
// The design projection of a spritesheet document. It reads whatever is usable, so one broken
// entry never hides the others. Keys are JSON pointers of the entries (/pages/front, /grids/0,
// /grids/0/names/3, /sprites/head); they identify explorer rows and the selection.
struct SheetPage {
    std::string key, name, image;
    Extent2D size{}; // Empty while the image is missing or unreadable.
    std::string defect;
};
struct SheetGrid {
    std::string key;
    int index = 0;
    std::string page;
    // origin, cell_size, columns, rows and spacing can all be read (the grid may still be too large
    // for its page).
    bool placed = false;
    std::array<int,2> origin{}, cell{1,1}, spacing{};
    int columns = 1, rows = 1;
    Vec2 pivot{};
    std::vector<std::string> names; // Row-major, empty for an unused cell.
    std::vector<std::string> strayPivots; // Individual pivots without a cell of that name.
    std::string defect;
    RectI cellRect(int cellIndex) const;
    RectI extent() const;
    std::string title() const;
    // The cells that touch an area of the page: [first, last) columns and rows.
    struct Range { int column=0, columnEnd=0, row=0, rowEnd=0; };
    Range cellsWithin(Vec2 low,Vec2 high) const;
};
struct SheetSprite {
    std::string key, name, page;
    std::optional<RectI> source; // Absent when it cannot be read.
    Vec2 pivot{};                // The resolved pivot.
    bool ownPivot = false;       // A cell that does not use its grid's pivot.
    int grid = -1, cell = -1;    // -1 for a manually defined sprite.
    std::string defect;
};
struct SheetIssue { std::string key, id, message; };
// One component of an array as it is written, for values that cannot be used as a whole.
struct SheetPart {
    enum State { Missing, Valid, Invalid } state=Missing;
    std::string text;
    bool operator==(const SheetPart&) const = default;
};
struct Sheet {
    bool readable = false; // False when the text is not a JSON object without duplicate keys.
    std::vector<SheetPage> pages;
    std::vector<SheetGrid> grids;
    std::vector<SheetSprite> sprites; // Named cells in grid order, then manually defined sprites.
    std::vector<SheetIssue> issues;
    // The components of malformed values, by JSON pointer (/sprites/head/source). A value that is
    // not here can be taken from the typed fields above.
    std::map<std::string,std::vector<SheetPart>,std::less<>> malformed;
    const SheetPart* part(const std::string& pointer,std::size_t index) const;
    std::string incomplete; // What an unfinished sheet still needs, if anything.
    const SheetPage* page(std::string_view name) const;
    const SheetGrid* grid(std::string_view key) const;      // Also for the key of one of its cells.
    const SheetSprite* sprite(std::string_view key) const;  // Null for an unused cell.
    const SheetSprite* named(std::string_view name) const;
    // Also for unused cells: what the cell would be. Null when `key` is neither a cell nor a sprite.
    std::optional<SheetSprite> entry(std::string_view key) const;
    // Called once `sprites` is complete.
    void index();
private:
    struct Hash {
        using is_transparent=void;
        std::size_t operator()(std::string_view text) const noexcept { return std::hash<std::string_view>{}(text); }
    };
    using Lookup=std::unordered_map<std::string,std::size_t,Hash,std::equal_to<>>;
    Lookup byKey,byName; // The first sprite of a duplicate name.
};
inline constexpr auto sheetOrphans="/unplaced"; // Explorer group of entries without a page.
std::string cellKey(int grid,int cell);
// -1 unless `key` names a cell.
int cellIndex(std::string_view key);
Sheet readSheet(const Session&,const std::string& path);
RoomTree sheetTree(const Sheet&);
// Resources whose parts are rows of Project Explorer.
bool hasChildren(Kind);

// --- References to sprites ------------------------------------------------------------------
// Frames, rig nodes and keyframes, by resolved alias.
struct SpriteUses : ReferenceReport {
    std::vector<NamedUse> scripts; // String literals that spell a name. Never rewritten.
};
SpriteUses spriteUses(const Session&,const std::string& sheet,const Names& names);

// How a commit treats sprites that disappear. A sprite that is still used always needs a
// replacement: a commit never leaves a dangling structured reference.
struct SheetResolution {
    bool remove = false;                             // Named sprites may disappear.
    std::map<std::string,std::string> replace;       // Removed sprite -> a sprite of the sheet.
    bool ignoreUnreadable = false;                   // Resources that cannot be checked are accepted.
};

struct GridPatch {
    std::optional<std::array<int,2>> origin, cell, spacing;
    std::optional<int> columns, rows;
};
struct CellName { int cell; std::string name, issue; };
// Names for `cells` in row-major order: prefix + number, padded to `digits`. `issue` tells why a
// name cannot be used (an invalid identifier, or a sprite outside `cells` that has it).
std::vector<CellName> sequentialNames(const Sheet&,int grid,std::set<int> cells,const std::string& prefix,
                                      int first,int digits);
// The cell size that divides an image evenly over `count` columns and rows, in whole pixels. Zero
// when a cell would be smaller than a pixel.
std::array<int,2> dividedCell(Extent2D image,const std::array<int,2>& origin,const std::array<int,2>& count,
                              const std::array<int,2>& spacing);
// The most columns and rows of these cells that fit an image.
std::array<int,2> fittingCells(Extent2D image,const std::array<int,2>& origin,const std::array<int,2>& cell,
                               const std::array<int,2>& spacing);

// One authored change of a sheet, built on a snapshot and published at once. An operation that
// fails leaves the edit unusable for commit only in that nothing was changed. Commit accepts a
// document that is still incomplete or broken elsewhere, but never one with a new problem.
class SheetEdit {
public:
    json::Json root;
    SheetEdit(const Session&,std::shared_ptr<Document>);

    Status addPage(const std::string& name,const std::string& image);
    Status renamePage(const std::string& name,const std::string& next);
    Status setImage(const std::string& page,const std::string& image);
    Status removePage(const std::string& page); // With its grids and sprites.

    Status addSprite(const std::string& name,const std::string& page,RectI source,Vec2 pivot);
    Status duplicateSprite(const std::string& name,const std::string& next);
    Status setSource(const std::string& sprite,RectI source);
    // One value of a sprite's source, or of a grid's origin, cell_size or spacing. The other values
    // stay as they are written, also when they are missing or wrong.
    Status setComponent(const std::string& key,std::string_view field,std::size_t index,int value);
    Status setPage(const std::string& key,const std::string& page); // A manual sprite or a grid.
    Status renameSprite(const std::string& key,const std::string& next);

    Result<std::string> addGrid(const std::string& page,const GridPatch&,Vec2 pivot); // Returns its key.
    // Names and pivots stay with their (column, row). Returns the named sprites that no longer fit.
    Result<std::vector<std::string>> setGrid(int grid,const GridPatch&);
    // Names cells; an empty name marks a cell as unused.
    Status nameCells(int grid,const std::map<int,std::string>&);
    Status remove(const Keys&); // Pages, grids, named cells (which become unused) and sprites.

    // Pivots of sprites, cells and (by a grid's key) every cell that inherits. Absent coordinates
    // are kept as they are written.
    Status setPivot(const Keys&,std::optional<float> x,std::optional<float> y);
    // fraction (0.5, 1) is the bottom centre of each entry's own size.
    Status presetPivot(const Keys&,Vec2 fraction);
    Status resetPivot(const Keys&); // Cells only: back to the grid's pivot.
    // Removes the grid's individual pivots that do not belong to one of its named cells.
    Status dropStrayPivots(int grid);

    // The sprites this edit removes, sorted.
    std::vector<std::string> removed() const;
    // Uses of the sprites the edit removes or renames.
    SpriteUses affected(const Session&) const;
    Status commit(Session&,const SheetResolution& = {}) const;
private:
    std::shared_ptr<Document> doc;
    std::string path;
    std::uint64_t revision;
    std::map<std::string,Extent2D> images;
    json::Json before;                        // The document's own value.
    json::Json expected;                      // `before` with the edit's structural changes: what may stay broken.
    std::map<std::string,int> counts;         // The names in `before`.
    std::map<std::string,std::string> moved;  // Renamed sprites.
    Status checkPage(const std::string& page) const;
    Status freshName(const std::string& name) const;
    Status rename(const std::string& old,const std::string& next);
    std::optional<Extent2D> sizeOf(const std::string& page) const;
};
std::string freeSpriteName(const Sheet&,const std::string& base);
} // namespace schuimm::editor::visual

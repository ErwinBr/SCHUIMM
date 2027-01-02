#pragma once
#include "Animation/Sprite.h"
#include "Editor/Sheets.h"

// Artwork in the resources that refer to spritesheets by a local name, and to images by path: sprite
// animations and rigs. Reading, choosing and changing it works the same in all of them.
namespace schuimm::editor::visual {
// Spritesheet projections, kept while the sheet's text and the sizes of its images stay the same.
class SheetStore {
public:
    // Null when the project has no such spritesheet.
    std::shared_ptr<const Sheet> find(const Session&,const std::string& path);
private:
    struct Entry { std::uint64_t revision=0; std::shared_ptr<const Sheet> sheet; };
    std::map<std::string,Entry> sheets;
};

// A reference to artwork as it is written: a sprite of a spritesheet, or an image of its own.
struct ArtworkView {
    std::string alias, sprite; // From a spritesheet, as written.
    std::string sheet;         // The path the alias stands for, empty when it is unknown.
    std::string image;         // A standalone image, as written.
    std::optional<RectI> source; // Standalone: the written rectangle, if it can be read.
    Vec2 pivot{};
    // What the game draws: empty while the artwork is missing or wrong.
    std::optional<animation::SpriteDefinition> drawing;
    bool standalone() const { return !image.empty(); }
    std::string title() const;
};
struct ArtworkAlias {
    std::string key, name, path, defect;
    std::size_t uses=0; // Readable references to it.
};
inline constexpr auto artworkAliases="/spritesheets";
// Artwork to show in a resource: a sprite of a spritesheet, or an image.
struct Artwork2D {
    std::string sheet, sprite; // The sheet by path. An alias is found or made.
    std::string image;
    std::optional<RectI> source; // Images only. Absent: the whole image.
    Vec2 pivot{};                // Images only.
};
// Artwork to choose from: the sprites of a spritesheet, or with an empty `sheet` the PNG images of
// the project. Grid cells keep their order. Other names are sorted, walk_2 before walk_10.
struct ArtworkChoice {
    std::string name;
    Artwork2D art;
    std::optional<animation::SpriteDefinition> drawing; // Empty when it cannot be used.
};
std::vector<ArtworkChoice> artworkChoices(const Session&,SheetStore&,const std::string& sheet);
// A whole image, with its pivot at a fraction of its size.
Artwork2D wholeImage(const Session&,const std::string& image,Vec2 pivotFraction);
std::string freeName(const std::string& base,const std::function<bool(const std::string&)>& taken);


// What a commit needs to know about the problems of a resource, besides their text. `id` has the entry
// and its wrong content, `slot` the entry and the property: an edit of one value does not change it.
struct Trace {
    struct Extent { values::Reach reach; int limit=0; };
    std::set<std::string> ids, slots, unresolved; // `unresolved`: entries whose artwork is unknown.
    std::map<std::string,std::uint64_t> amounts;  // Limits, by id.
    std::map<std::string,Extent> extents;         // By slot.
    struct Issue {
        std::string id, slot, key;
        bool artwork=false;
        std::string message;
        // The same problem under the key that its entry had before the edit.
        Issue under(const std::string& old) const;
    };
    std::vector<Issue> issues;
};
// Whether an edit may leave this problem: it was there, or a repair made it visible. `old` is the same
// problem under the key that its entry had before the edit.
bool tolerated(const Trace& before,const Trace::Issue& old,const Trace& now,const Trace::Issue& issue);

using Malformed=std::map<std::string,std::vector<ValuePart>,std::less<>>;
// Reads a document and checks every property on its own, with the readers of the runtime. The base of
// the projections of animations and rigs, which add their own structure.
class ArtworkProjector {
protected:
    using Report=std::function<void(const std::string& id,std::string message)>;
    ArtworkProjector(const Session& session,SheetStore& sheets,Trace& log,std::vector<ArtworkAlias>& table,
                     std::vector<ValueIssue>& problems,Malformed& values)
        : owner(session),store(sheets),trace(log),aliasList(table),issues(problems),malformed(values) {}
    const Session& owner;
    SheetStore& store;
    Trace& trace;
    std::vector<ArtworkAlias>& aliasList;
    std::vector<ValueIssue>& issues;
    Malformed& malformed;

    // `scope` is the entry that the problem belongs to, usually `key` itself.
    void add(const std::string& key,const std::string& scope,const std::string& id,std::string message,bool artwork=false);
    void limit(const std::string& key,const std::string& id,std::uint64_t amount,std::uint64_t most,std::string message);
    void known(const std::string& key,const std::string& scope,const json::Json& entry,std::initializer_list<std::string_view> names);
    void unusable(const std::string& pointer,const json::Json* value);
    void readAliases(const json::Json& root);
    // The artwork of `entry`, which belongs to the exposure or node `key`. Its malformed parts are under
    // `place`. Returns the first problem, empty when there is none.
    std::string artwork(const json::Json& entry,const std::string& key,const std::string& place,ArtworkView& out);
private:
    std::map<std::string,std::pair<std::string,std::shared_ptr<const Sheet>>,std::less<>> aliases;
    std::map<std::string,std::size_t,std::less<>> aliasIndex;
    void sheetSprite(const json::Json& entry,const std::string& key,ArtworkView& e,const Report& issue);
    void imageSprite(const json::Json& entry,const std::string& key,const std::string& place,ArtworkView& e,const Report& issue);
};

// One authored change of a resource with artwork, built on a snapshot and published at once (see
// SheetEdit). Commit accepts a document that is unfinished or broken elsewhere, but never one with a
// new problem.
class ArtworkEdit {
public:
    json::Json root;
    virtual ~ArtworkEdit()=default;
    // The alias of a spritesheet. Creates one only when there is none yet, `preferred` if possible.
    Result<std::string> alias(const std::string& sheet,const std::string& preferred={});
    Status addAlias(const std::string& name,const std::string& sheet);
    Status renameAlias(const std::string& name,const std::string& next);
    Status setAlias(const std::string& name,const std::string& sheet);
    // An alias that is in use needs another one to take its place.
    Status removeAlias(const std::string& name,const std::string& replacement={});
protected:
    ArtworkEdit(const Session&,std::shared_ptr<Document>,std::shared_ptr<SheetStore>,const char* users);
    ArtworkEdit(const ArtworkEdit&)=default;
    ArtworkEdit& operator=(const ArtworkEdit&)=default;
    std::shared_ptr<Document> doc;
    std::shared_ptr<SheetStore> store;
    std::string path;
    std::uint64_t revision;
    const Session* owner;
    const char* users;   // What has artwork, for messages: "Exposures".
    json::Json before;   // The document's own value.
    json::Json expected; // `before` with the edit's structural changes: what may stay broken.

    // Every object that may have `sheet` and `sprite` where the format expects them.
    virtual void eachArtwork(json::Json& value,const std::function<void(json::Json&)>& visit) const=0;
    // The first part with an unexpected structure that may refer to this spritesheet name. Changing
    // what the name means would change that reference, unseen.
    virtual std::string hiddenUse(const std::string& sheet) const=0;

    bool current(const Session&) const; // Whether the document is still the snapshot.
    Status checkSheet(const std::string& sheet) const;
    Status checkImage(const std::string& image) const;
    Status writeArtwork(json::Json& entry,const Artwork2D&);
    // Parts of a standalone image.
    Status writeComponent(json::Json& entry,std::size_t index,int value) const; // Of the rectangle.
    Status presetPivot(json::Json& entry,Vec2 fraction) const;
};
// Whether a part of a document has a member `sheet` that may mean this spritesheet name.
bool mayUseSheet(const json::Json& part,const std::string& name);
bool usesSheet(const json::Json& entry,const std::string& name);
Status setPivot(json::Json& entry,std::optional<float> x,std::optional<float> y);
std::string aliasFrom(const std::string& sheet); // An identifier made from a file name.
std::string freeAlias(const std::vector<ArtworkAlias>& taken,const std::string& sheet); // The same, unused.
Extent2D imageSize(const Session&,const std::string& image); // Empty when it cannot be read.
// Runtime decoders with the editor's unsaved spritesheets.
using SheetSource=std::function<Result<std::shared_ptr<const animation::SpriteSheet>>(const AssetPath&)>;
std::function<Result<Extent2D>(const AssetPath&)> imageSource(const Session&);
SheetSource sheetSource(const Session&);
} // namespace schuimm::editor::visual

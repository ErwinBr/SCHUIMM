#pragma once
#include "Animation/AnimationResource.h"
#include "Editor/ClipEvents.h"
#include "Editor/Sheets.h"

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

// The design projection of a sprite animation resource. Like Sheet, it reads whatever is usable and
// its keys are JSON pointers (/clips/walk, /clips/walk/frames/3, /clips/walk/events/0,
// /spritesheets/hero).
//
// An *exposure* is one entry of the JSON array `frames`: a drawing that is shown for `hold` timeline
// frames. A *timeline frame* is the unit of authored time.
struct Exposure {
    std::string key;
    int index=0;
    std::string alias, sprite; // From a spritesheet, as written.
    std::string sheet;         // The path the alias stands for, empty when it is unknown.
    std::string image;         // A standalone image, as written.
    std::optional<RectI> source; // Standalone: the written rectangle, if it can be read.
    Vec2 pivot{};
    // What the game draws: empty while the artwork is missing or wrong.
    std::optional<animation::SpriteDefinition> drawing;
    std::uint64_t start=0;     // The timeline frame at which it begins.
    std::uint32_t hold=1;      // 1 while the authored hold cannot be used.
    std::string defect;
    bool standalone() const { return !image.empty(); }
    std::string title() const;
};
struct ClipView {
    std::string key, name;
    std::optional<int> fps;
    std::optional<bool> loop;
    std::vector<Exposure> exposures;
    std::uint64_t length=0;       // Timeline frames: the sum of the holds.
    std::vector<ClipMark> events; // In file order, the order of events on one frame.
    std::string defect;
    // The exposure shown at a timeline frame: the last one from `length` on. Null without exposures.
    const Exposure* at(std::uint64_t frame) const;
    EventRules rules() const { return {length,loop==true}; }
};
// Onion skinning: the neighbours of an exposure, drawn through it. Never part of a resource.
inline constexpr int maxOnionSkins=5; // On each side.
struct OnionSettings {
    bool on=false;
    int before=1,after=1; // Exposures, not timeline frames.
    float opacity=.4f;    // Of the nearest ones. Further ones are fainter.
};
struct OnionSkin {
    int exposure=0;
    float opacity=0;
    bool following=false;
};
// In drawing order, the furthest first. Stops at both ends of the clip.
std::vector<OnionSkin> onionSkins(const ClipView&,std::uint64_t frame,const OnionSettings&);
struct AnimationAlias {
    std::string key, name, path, defect;
    std::size_t uses=0; // Exposures of all clips.
};
struct Animation {
    bool readable=false;
    std::vector<AnimationAlias> aliases;
    std::vector<ClipView> clips; // Sorted by name.
    std::vector<ValueIssue> issues;
    std::string incomplete;      // What an unfinished resource still needs, if anything.
    // Values that cannot be used, as they are written: the components of `source` and `pivot`, and
    // the single part of `fps`, `loop`, `hold`, `frame` and `event`.
    std::map<std::string,std::vector<ValuePart>,std::less<>> malformed;
    const ValuePart* part(const std::string& pointer,std::size_t index=0) const;
    const ClipView* clip(std::string_view name) const;
    const ClipView* owner(std::string_view key) const;     // The clip of a clip, exposure or event key.
    const Exposure* exposure(std::string_view key) const;
    const ClipMark* event(std::string_view key) const;
};
inline constexpr auto animationClips="/clips";
inline constexpr auto animationAliases="/spritesheets";
std::string clipKey(const std::string& name);
// The names of events, those used most often first.
std::vector<std::string> eventNames(const Animation&);
// Events as the runtime reads them, sorted by frame. Without those that it would refuse.
std::vector<animation::ClipEvent> playedEvents(const ClipView&);
// Explorer rows: the clips, then the spritesheets by alias.
RoomTree animationTree(const Animation&);
// An unused alias for a spritesheet, made from its file name.
std::string freeAlias(const Animation&,const std::string& sheet);
Animation readAnimation(const Session&,const std::string& path,SheetStore&);
// What the game makes of `text`, with the editor's unsaved spritesheets.
Result<animation::AnimationResource> decodeAnimation(const Session&,const std::string& path,std::string_view text);

// Structured references to clips: actors, rooms, interfaces, inventory items and cursors.
NameUses clipUses(const Session&,const std::string& animation,const Names&);

// Artwork to show in an exposure: a sprite of a spritesheet, or an image.
struct Artwork2D {
    std::string sheet, sprite; // The sheet by path. An alias is found or made.
    std::string image;
    std::optional<RectI> source; // Images only. Absent: the whole image.
    Vec2 pivot{};                // Images only.
};
// Exposures taken from one resource to paste into the same or another one.
struct ExposureClipboard {
    struct Item { std::string sheet, alias; json::Json entry; };
    std::vector<Item> items;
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

// An event that an edit leaves without a place of its own.
struct DisplacedEvent {
    std::string clip, name;
    int index=0;
    std::uint32_t from=0, to=0; // `to`: the nearest frame that is left.
    bool before=false;          // Whether it happens before the events that are on `to`.
    bool atEnd=false;           // Whether `to` is the end of the clip.
    std::string reason;
};
enum class EventFix { Move, Remove };

// One authored change of an animation resource, built on a snapshot and published at once (see
// SheetEdit). Commit accepts a document that is unfinished or broken elsewhere, but never one with
// a new problem. Operations on exposures return where the result is, for the selection.
class AnimationEdit {
public:
    json::Json root;
    // Events keep their timeline frame when exposures change. With this they move along with the
    // exposure that they are on, and an event on the end of the clip stays on the end. Inserted
    // exposures, also copies, bring no events.
    bool eventsFollow=false;
    AnimationEdit(const Session&,std::shared_ptr<Document>,std::shared_ptr<SheetStore> = {});

    Status addClip(const std::string& name,int fps,bool loop);
    Status renameClip(const std::string& name,const std::string& next);
    Status duplicateClip(const std::string& name,const std::string& next);
    Status removeClip(const std::string& name);
    Status setFps(const std::string& clip,int fps);
    Status setLoop(const std::string& clip,bool loop);

    // The alias of a spritesheet. Creates one only when there is none yet, `preferred` if possible.
    Result<std::string> alias(const std::string& sheet,const std::string& preferred={});
    Status addAlias(const std::string& name,const std::string& sheet);
    Status renameAlias(const std::string& name,const std::string& next);
    Status setAlias(const std::string& name,const std::string& sheet);
    // An alias that is in use needs another one to take its place.
    Status removeAlias(const std::string& name,const std::string& replacement={});

    // `at` is the exposure to insert before, or the number of exposures.
    Result<Indices> insert(const std::string& clip,int at,const std::vector<Artwork2D>&,int hold=1);
    Result<Indices> paste(const std::string& clip,int at,const ExposureClipboard&);
    Status replaceArtwork(const std::string& clip,const Indices&,const Artwork2D&);
    Result<Indices> move(const std::string& clip,const Indices&,int to);
    Result<Indices> duplicate(const std::string& clip,const Indices&); // As a block behind the last one.
    Status remove(const std::string& clip,const Indices&);
    Status setHold(const std::string& clip,const Indices&,int hold);
    Result<Indices> split(const std::string& clip,std::uint32_t frame); // Returns both halves.

    // Events. See ClipEvents.h.
    Result<Indices> addEvent(const std::string& clip,std::uint64_t frame,const std::string& name);
    Status renameEvents(const std::string& clip,const Indices&,const std::string& name);
    Result<Indices> setEventFrame(const std::string& clip,const Indices&,std::uint64_t frame);
    Result<Indices> moveEvents(const std::string& clip,const Indices&,std::int64_t by);
    Result<Indices> duplicateEvents(const std::string& clip,const Indices&,std::uint64_t frame);
    Result<Indices> orderEvent(const std::string& clip,int event,int step);
    Status removeEvents(const std::string& clip,const Indices&);
    // Events whose frame disappeared through a change of exposures or `loop`. Commit refuses the
    // edit until settleEvents decides about them.
    const std::vector<DisplacedEvent>& displaced() const { return displaced_; }
    Status settleEvents(EventFix);

    // Standalone images. The pivot and rectangle of a sprite belong to its spritesheet.
    Status setImage(const std::string& clip,const Indices&,const std::string& image); // Keeps rectangle and pivot.
    Status setSource(const std::string& clip,int exposure,std::optional<RectI>);      // Empty: the whole image.
    Status setComponent(const std::string& clip,int exposure,std::size_t index,int value); // Of the rectangle.
    Status setPivot(const std::string& clip,const Indices&,std::optional<float> x,std::optional<float> y);
    Status presetPivot(const std::string& clip,const Indices&,Vec2 fraction);

    std::vector<std::string> removed() const; // Clips, sorted.
    NameUses affected(const Session&) const;
    Status commit(Session&,const NameResolution& = {}) const;
private:
    std::shared_ptr<Document> doc;
    std::shared_ptr<SheetStore> store;
    std::string path;
    std::uint64_t revision;
    const Session* owner;
    json::Json before;   // The document's own value.
    json::Json expected; // `before` with the edit's structural changes: what may stay broken.
    std::map<std::string,std::string> moved; // Renamed clips.
    std::vector<DisplacedEvent> displaced_;
    // For every exposure of a clip: its index in `expected`, or -1 when it is new. A copy has the
    // origin of its original. A clip that is not here has its exposures where they were. So a problem
    // may stay with its own exposure and its copies, and never comes to another one.
    std::map<std::string,std::vector<int>> origins;
    std::vector<int>& originsOf(const std::string& clip);
    void copyOrigins(const std::string& clip,const std::string& next);
    // `copied`: the index of the original of every item, -1 for others.
    Result<Indices> insertNew(const std::string& clip,int at,std::vector<json::Json> items,const std::vector<int>& copied={});
    // Events follow or keep their frame. `from` has the old index of every exposure, -1 for new ones.
    void rearranged(const std::string& clip,const std::vector<std::uint64_t>& holds,const std::vector<int>& from);
    Result<EventRules> rules(const std::string& clip);
    Result<json::Json*> clipAt(const std::string& name);
    Result<json::Json*> exposures(const std::string& clip,const Indices& = {}); // Checks the indices.
    Result<json::Json*> standalone(const std::string& clip,int exposure);
    Status checkSheet(const std::string& path) const;
    Status checkImage(const std::string& path) const;
    Status writeArtwork(json::Json& entry,const Artwork2D&);
};
// Refuses an exposure whose alias is unknown: nothing could tell which spritesheet it belongs to.
Result<ExposureClipboard> copyExposures(const Session&,const std::string& path,const std::string& clip,const Indices&);
} // namespace schuimm::editor::visual

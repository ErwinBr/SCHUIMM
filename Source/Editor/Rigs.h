#pragma once
#include "Animation/Pose.h"
#include "Editor/Artwork.h"
#include "Editor/ClipEvents.h"
#include "Editor/RigClips.h"

namespace schuimm::editor::visual {
// The design projection of a rig. Like Sheet and Animation, it reads whatever is usable and its keys are
// JSON pointers (/nodes/3, /spritesheets/hero). A node is addressed by its place in the file, because its
// name may be missing or used twice.
struct RigNodeView : ArtworkView {
    std::string key;
    int index=0;
    std::string name, parent;     // As written, empty when they are no text.
    bool artwork=false;           // Whether it has a `sprite`, usable or not.
    std::optional<int> above;     // The parent. Empty for a root, an unknown parent and a node in a cycle.
    bool rooted=true;             // Whether the parents lead to a real root.
    int depth=1;                  // Counted along `above`.
    animation::NodeValues rest;   // The default where a value cannot be read. `sprite` is always null.
    bool placeable=true;          // Whether everything that decides its place can be read.
    std::string defect;
    std::string title() const;    // Its name, or "Node 4".
};
struct RigView {
    bool readable=false;
    std::vector<ArtworkAlias> aliases;
    std::vector<RigNodeView> nodes; // In declaration order, which decides between equal draw orders.
    std::vector<ValueIssue> issues;
    std::string incomplete;         // What an unfinished resource still needs, if anything.
    // Values that cannot be used, as they are written: the components of `position`, `scale`,
    // `sprite/source` and `sprite/pivot`, and the single part of the others.
    Malformed malformed;
    const ValuePart* part(const std::string& pointer,std::size_t index=0) const;
    const RigNodeView* node(std::string_view key) const;
    const RigNodeView* named(std::string_view name) const; // The first one, which its children refer to.
    std::vector<int> children(std::optional<int> parent) const; // Without a parent: everything without `above`.
};
inline constexpr auto rigNodes="/nodes";
std::string nodeKey(int index);
// Explorer rows: the spritesheets by alias, then the hierarchy.
RoomTree rigTree(const RigView&);
// Where the rows of a rig are after its text changed, by edits, undo or in another program: old key ->
// new key. Nodes follow their name, or their place when only one of them has another name. What is not
// in here is gone.
std::map<std::string,std::string> followRig(const RoomTree& before,const RoomTree& after);
RigView readRig(const Session&,const std::string& path,SheetStore&);
// What the game makes of `text`, with the editor's unsaved spritesheets.
Result<animation::Rig> decodeRigSource(const Session&,const std::string& path,std::string_view text);

// The part of a rig that the runtime can evaluate. For a correct rig that is the rig itself. Otherwise
// nodes whose place is unknown are left out with everything below them, and other values that cannot be
// read have their default. Never written to a resource.
struct RigPreview {
    animation::Rig rig;
    std::vector<int> nodes; // For every node of `rig`, its index in the view.
};
RigPreview previewRig(const RigView&);

// What happens to the children of a deleted node that are not deleted themselves.
enum class Children { Refuse, Delete, Attach }; // Attach: to the parent of the deleted node.

// One authored change of a rig, built on a snapshot and published at once (see ArtworkEdit). Nodes stay in
// declaration order, and new ones come at the end.
class RigEdit : public ArtworkEdit {
public:
    RigEdit(const Session&,std::shared_ptr<Document>,std::shared_ptr<SheetStore> = {});

    // Without a name it gets one from the artwork. Returns where it is.
    Result<int> add(std::optional<int> parent,const std::string& name={},const std::optional<Artwork2D>& = {});
    // Its children follow, in this rig.
    Status rename(int node,const std::string& name);
    // Keeps every value of the nodes, so they may move on the canvas. Nodes below another chosen node stay
    // attached to it. Empty: they become roots.
    Status reparent(const Indices&,std::optional<int> parent);
    // With `branches` everything below the nodes is copied too. Copies are attached to each other like the
    // originals. Returns where they are.
    Result<Indices> duplicate(const Indices&,bool branches);
    Status remove(const Indices&,Children);

    // Any rest value but the sprite, as JSON. `part`: one component of the position or scale.
    Status set(const Indices&,animation::NodeProperty,const json::Json& value,std::optional<std::size_t> part={});
    // To the default, by leaving it out. One component goes back on its own, and the property goes when the
    // other one is the default too.
    Status reset(const Indices&,animation::NodeProperty,std::optional<std::size_t> part={});
    // One place in the drawing order, past the next node with artwork. Changes as few nodes as possible and
    // returns how many. Nothing happens at the end.
    Result<int> bringForward(int node) { return arrange(node,true); }
    Result<int> sendBackward(int node) { return arrange(node,false); }

    Status setArtwork(const Indices&,const Artwork2D&);
    Status clearArtwork(const Indices&);
    // Standalone images. The pivot and rectangle of a sprite belong to its spritesheet.
    Status setImage(const Indices&,const std::string& image); // Keeps rectangle and pivot.
    Status setSource(int node,std::optional<RectI>);          // Empty: the whole image.
    Status setComponent(int node,std::size_t index,int value); // Of the rectangle.
    Status setPivot(const Indices&,std::optional<float> x,std::optional<float> y);
    Status presetPivot(const Indices&,Vec2 fraction);

    // Old name -> new name, and names that no node has any more. Keyframe clips may use them.
    std::map<std::string,std::string> renamed() const;
    std::vector<std::string> removed() const;
    // The keyframe clips that have tracks for those names.
    ClipReport affected(const Session&) const;
    // Also changes the clips that mean a renamed or deleted node, in the same undo step. Refuses while a
    // decision about one of them is missing.
    Status commit(Session&,const ClipResolution& = {}) const;
private:
    // Where a node comes from: its index in `expected`, or -1 when it is new. A problem may stay with its
    // own node and its copies, and never comes to another one.
    struct Origin { int index=-1; bool copy=false; };
    std::vector<Origin> origins;
    void eachArtwork(json::Json& value,const std::function<void(json::Json&)>& visit) const override;
    std::string hiddenUse(const std::string& sheet) const override;
    Result<json::Json*> list(const Indices& = {}); // Checks that these are nodes that can be edited.
    Result<json::Json*> standalone(int node);
    json::Json* origin(int node); // The same node in `expected`.
    Result<int> arrange(int node,bool forward);
};
// The nodes and everything below them.
Indices branchOf(const RigView&,const Indices&);
} // namespace schuimm::editor::visual

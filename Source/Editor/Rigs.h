#pragma once
#include "Animation/Pose.h"
#include "Editor/Artwork.h"
#include "Editor/ClipEvents.h"
#include "Editor/RigClips.h"
#include <functional>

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

// The rest pose on the canvas, evaluated by the runtime. Nodes are indices of the view and places are in
// rig pixels. Nothing in here is ever written to a resource.
class RigScene {
public:
    struct Part { // Artwork that the game draws.
        int node=0;
        const animation::SpriteDefinition* sprite=nullptr;
        Transform2D transform; // Sprite pixels -> rig.
        float opacity=1;
        animation::TintColor tint=animation::whiteTintColor;
    };
    RigScene()=default;
    explicit RigScene(const RigView&);
    RigScene(const RigScene&)=delete; // Parts and the pose point into the rig.
    RigScene& operator=(const RigScene&)=delete;
    RigScene(RigScene&&)=default;
    RigScene& operator=(RigScene&&)=default;
    const std::vector<Part>& parts() const { return drawn; } // Back to front.
    // Empty when the place is unknown or beyond the limits of the runtime.
    std::optional<Vec2> origin(int node) const;
    // The corners of its artwork, also while the game does not show it.
    std::optional<std::array<Vec2,4>> outline(int node) const;
    // Why the canvas does not show the artwork, or the place, of a node. Empty when it does.
    std::string absence(int node) const;
    std::optional<Transform2D> world(int node) const; // Node -> rig, when it has an origin.
    // Shows other rest values for some nodes, during a drag.
    void place(const std::map<int,animation::NodeValues>&);
    RectF bounds() const; // Everything that is drawn, every node and the origin of the rig.

    struct Filter {
        Indices skipped;    // Hidden or locked in the editor.
        bool origins=true;  // Whether the nodes themselves can be picked too. Artwork always can.
        float reach=0;      // How far from its origin a node is picked.
        // Whether a pixel of a sprite is solid. Without it, all of its rectangle is.
        std::function<bool(const animation::SpriteDefinition&,Vec2)> solid;
    };
    // What is at a point, the best choice first: the nearest node, then the artwork from front to back.
    std::vector<int> pick(Vec2 point,const Filter&) const;
    Indices within(Vec2 a,Vec2 b,const Filter&) const; // Also what is only partly inside.
private:
    const animation::EvaluatedNode* evaluated(int node) const;
    void evaluate();
    animation::Rig rig;
    animation::Pose pose;
    std::vector<int> nodes;  // Of the rig -> of the view.
    std::vector<int> places; // Of the view -> of the rig, or -1.
    std::vector<Part> drawn;
};
// An editor-only mark, such as hidden, on nodes and everything below them: whether none (0), all (1) or
// some (2) of them have it. Toggling sets it everywhere, unless they all have it.
int markOf(const Indices& marked,const Indices& nodes);
void toggleMark(Indices& marked,const Indices& nodes);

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
    // returns how many. Nothing happens at the end. Refuses when a `locked` node would have to change.
    Result<int> bringForward(int node,const Indices& locked={}) { return arrange(node,true,locked); }
    Result<int> sendBackward(int node,const Indices& locked={}) { return arrange(node,false,locked); }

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
    // Whether the rig itself may become this, whatever clips use it.
    Status check(const Session& s) const { const auto made=prepare(s); return made ? Status{} : Status(std::unexpected(made.error())); }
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
    Result<int> arrange(int node,bool forward,const Indices& locked);
    struct Prepared { std::string text; Names nodes; };
    Result<Prepared> prepare(const Session&) const;
};
// The nodes and everything below them.
Indices branchOf(const RigView&,const Indices&);
// The node with artwork that is drawn directly after this one, or before it. Empty at the end.
std::optional<int> drawnNext(const RigView&,int node,bool after);
// What the nodes can be attached to: every node with a name of its own that is not below them.
Indices parentsFor(const RigView&,const Indices&);
// The position that puts a new node at this point of the rig. Empty when the parent has no usable place.
std::optional<Vec2> positionUnder(const RigView&,const RigScene&,std::optional<int> parent,Vec2 point);

// What to drag to scale a node about its origin. In the space of the parent, before the node's own rotation:
struct RigHandle {
    Vec2 point;    // In the rig.
    Vec2 arm;      // From the origin of the node to the handle.
    Vec2 unit;     // How far the handle moves when the scale grows by 1.
    bool x=false, y=false; // Both keep the proportions.
};
// Around the artwork, or `reach` from the origin of a node without any. None lies on the origin itself,
// where it could not change anything. Empty when the node cannot be dragged.
std::vector<RigHandle> scaleHandles(const RigView&,const RigScene&,int node,float reach);

// A move, rotation or scaling with the pointer. It works on the rest values themselves, in the space of the
// parent, and never takes an evaluated transform apart. Nothing is written before `write`.
class RigGesture {
public:
    enum class Kind { Move, Rotate, Scale };
    // Fails when the place of a node, or the inverse of its parent, cannot be used. The message tells which.
    // Move: nodes below another chosen node come along with it. The other kinds are for one node.
    static Result<RigGesture> start(const RigView&,const RigScene&,const Indices& nodes,Kind,Vec2 from,const RigHandle& = {});
    // `spacing`: a moved node snaps to multiples of it in the rig (0: no snapping), and the others keep
    // their distance. `steady`: turns by steps, or keeps the proportions.
    void drag(Vec2 to,int spacing=0,bool steady=false);
    Kind kind() const { return what; }
    bool changed() const;
    std::map<int,animation::NodeValues> values() const;   // For the preview.
    std::map<int,animation::NodeValues> original() const; // To take it back.
    Status write(RigEdit&) const; // Only what changed.
private:
    struct Subject { int node=0; animation::NodeValues before, now; Transform2D toParent; int digits=2; };
    Kind what=Kind::Move;
    std::vector<Subject> subjects;
    RigHandle handle;
    Vec2 from{}, anchor{};    // In the rig: where it started, and the origin of the first node.
    double angle=0, turned=0; // The last direction of the pointer and the sum of all turns.
};
} // namespace schuimm::editor::visual

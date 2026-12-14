#pragma once

// A live room: the runtime objects created from a RoomResource's object definitions, the actors
// created from its actor placements, their handles and mutable state, and the association with
// the room's compiled script.
//
// Immutable data (RoomResource, Program) is shared between all instances of a room; everything
// mutable lives here, so instances are independent and the resource never changes.
//
// Object handles: every room object and every actor gets a script::ObjectRef from one
// process-wide counter (Script/Runtime/EntityHandles.h), so handles are unique across objects, actors and all
// instances and never reused (the ObjectRef contract in Script/Runtime/Value.h). After an
// instance is destroyed its handles are stale: they never refer to another object or actor, not
// even to the "same" actor of a new instance of the room.
//
// Actors: created from the room's placements every time the room is instantiated (there is no
// memory of earlier instances: a revisit starts from the authored placements). They live and die
// with the instance. Room objects and actors are separate kinds: object() never finds an actor,
// actor() never an object, and the room script's object declarations refer to objects only.
//
// Lifetime of views: the object and actor collections are fixed when the instance is created, so
// spans, views, pointers and references from objects(), actors(), object() and actor() stay valid
// until the instance is destroyed. Each actor is allocated on its own and can be neither copied
// nor moved, so its address is stable.
//
// Layers: the room's scenery layers (SceneryLayer.h) are created with the instance like its
// objects and die with it; their handles are never reused either.
//
// Updating: update(deltaSeconds) advances every actor, animated object and animated layer once,
// visible or not.
// All receive the same deltas, converted once to animation time (AnimationTime.h), so entities
// that are never paused advance alike, and a frozen one keeps its exact playback position until
// it advances again. drawList() only reads: drawing never advances anything.
//
// Coroutines: the instance is the execution owner of the coroutines it starts (dispatch(),
// dispatchRoom(), start()) and of those they spawn; each actor is the owner of its own
// (dispatchActor()). The instance cancels all of them when it is destroyed, so no coroutine of a
// destroyed room or of its actors keeps running, also when a room handler called a global
// function. Their script state (room, object and actor behaviour instances) is expired. An instance must not be destroyed while the ScriptHost
// updates (from a native or a script event callback): the running coroutine only stops when its
// native call returns, and that native may still use the room. This is checked in every build
// (violating it stops the program). Destroy rooms between frames.
// The ScriptHost must outlive its instances.

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Animation/AnimationPlayer.h"
#include "Room/ActorInstance.h"
#include "Room/ActorRenderState.h"
#include "Room/ArtworkAnimation.h"
#include "Room/EntityProjection.h"
#include "Room/Perspective.h"
#include "Room/RoomDrawList.h"
#include "Room/RoomEvents.h"
#include "Room/ObjectAnimation.h"
#include "Room/RoomLibrary.h"
#include "Room/RoomResource.h"
#include "Room/SceneryLayer.h"
#include "Script/Runtime/Program.h"
#include "Script/Runtime/ScriptHost.h"
#include "Script/Runtime/ScriptState.h"
#include "Script/Runtime/Value.h"

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace schuimm::room {

// One interactive object of a room instance. Its identity (definition and handle) is fixed when
// the instance creates it; its state is initialised from the definition and is the instance's
// own: changing it never changes the definition.
//
// State:
//   * position and visibility, through validated setters (a position must be finite and within
//     maxActorCoordinate, so nothing invalid reaches depth sorting or drawing);
//   * flags, free-form state for the game;
//   * for an animated object (its definition has an animation configuration): its playback
//     channels, each with a logical animation and its own AnimationPlayer. Objects sharing
//     animation resources never share playback. The default animation starts on base when the
//     object is created.
//
// Animation controls act on one playback channel (base unless named; AnimationChannels.h) and
// follow the AnimationPlayer's same-clip rule (AnimationPlayer.h):
// playAnimation of the animation that is playing or paused continues it untouched; of a stopped
// or finished one restarts it; of another one starts that from its beginning. On a static or
// invisible-hotspot object (no animation configuration) every animation control fails with
// InvalidState: an object never becomes animated at run time. Invisible animated objects keep
// playing, like actors.
//
// Assignment is deleted, so the identity cannot be overwritten through objects() either. Copying
// one out gives a snapshot that does not affect the room; so does "moving" one out, because there
// is no move constructor (an rvalue is copied), so the room's object keeps its state.
// A run-time image shown in place of an object's artwork (set_image): the pixels, shared with
// the script value and anything else showing them, and the size they are drawn at.
struct ImageOverride {
    std::shared_ptr<const Image> image;
    Vec2 size;
};
// The largest side of a displayed image, in virtual pixels.
inline constexpr float maxImageDisplaySize = 16384.0f;

class RoomObject {
public:
    [[nodiscard]] static RoomObject create(const RoomObjectDefinition& definition,
                                           std::shared_ptr<const ObjectAnimationSet> animations);
    void setPlaybackEventSink(const RoomEventSink* sink) noexcept { events_ = sink; }
    // What the object shows: its image override if it has one, else its current artwork (the
    // animation frame or the static sprite); nullopt for text objects and objects without artwork.
    [[nodiscard]] std::optional<RoomSprite> sprite(const std::map<AssetPath, Extent2D>& sizes) const;
    // The authored artwork, ignoring an image override.
    [[nodiscard]] std::optional<RoomSprite> artworkSprite(const std::map<AssetPath, Extent2D>& sizes) const;

    // --- Image override (Adventure.md, "Dynamic images") -----------------------------------------
    // The override leaves the artwork, animation and text underneath unchanged (animation goes
    // on; text changes apply) and is drawn in their place. Its hotspot keeps the artwork's anchor
    // relative to the size: the artwork pivot scaled by display size / artwork size (the current
    // frame of an animation), or (0, 0) (the top-left at the position) for text and objects
    // without artwork. It lives as long as the object.
    [[nodiscard]] const ImageOverride* imageOverride() const noexcept { return image_ ? &*image_ : nullptr; }
    // `image` must not be null, `size` positive and finite (the natives check).
    void setImage(std::shared_ptr<const Image> image, Vec2 size);
    void resetImage() noexcept { image_.reset(); }
    // The override's hotspot (see above); (0, 0) without an override.
    [[nodiscard]] Vec2 imageHotspot(const std::map<AssetPath, Extent2D>& sizes) const;
    // A text object whose text is shown (no image override).
    [[nodiscard]] bool showsText() const noexcept { return text_.has_value() && !image_; }

    // A copy is a snapshot: it reports no events (RoomEvents.h).
    RoomObject(const RoomObject& other);
    RoomObject& operator=(const RoomObject&) = delete;
    RoomObject& operator=(RoomObject&&) = delete;

    // In the shared RoomResource.
    [[nodiscard]] const RoomObjectDefinition& definition() const noexcept { return *definition_; }
    // Passed to the object's handlers as self; never null, never reused.
    [[nodiscard]] script::ObjectRef handle() const noexcept { return handle_; }
    [[nodiscard]] const std::string& id() const noexcept { return definition_->id; }
    [[nodiscard]] const std::string& name() const noexcept { return name_; }
    void setName(std::string_view name) { name_ = name; }

    [[nodiscard]] Vec2 position() const noexcept { return position_; }
    // InvalidArgument (state unchanged) for non-finite coordinates or ones beyond
    // maxActorCoordinate.
    [[nodiscard]] Status setPosition(Vec2 position);
    [[nodiscard]] bool visible() const noexcept { return visible_; }
    void setVisible(bool visible) noexcept { visible_ = visible; }
    [[nodiscard]] bool interactive() const noexcept { return interactive_; }
    void setInteractive(bool interactive) noexcept { interactive_ = interactive; }
    // The object's own pauseability: the authored value, replaced by set_pauseable; nullopt
    // inherits its room's or interface's (resolved by the owner, so it follows parent changes).
    [[nodiscard]] std::optional<bool> pauseable() const noexcept { return pauseable_; }
    void setPauseable(bool pauseable) noexcept { pauseable_ = pauseable; }
    // Depth (EntityDepth.h): the ground y, an explicit depth, or the reference depth of the
    // object's depth line (local points; empty without one).
    [[nodiscard]] float depth() const noexcept { return depth_.reference(!depthLine().empty(), position_.y); }
    [[nodiscard]] Status setDepth(float depth) { return depth_.set(depth, !depthLine().empty(), position_.y, what()); }
    [[nodiscard]] std::span<const Vec2> depthLine() const noexcept { return definition_->depthLine; }
    // Projection and appearance (EntityAppearance.h). The setter checks every value and the
    // capability (InvalidArgument, nothing changes); whether the owner allows a projection is the
    // caller's to check (interface entities have none).
    [[nodiscard]] const Appearance& appearance() const noexcept { return appearance_; }
    [[nodiscard]] Status setAppearance(const Appearance& appearance);
    [[nodiscard]] AppearanceCapabilities appearanceCapabilities() const noexcept;
    // Whether the room's light map lights it (Rooms.md, "Light maps"); authored, then scripts.
    [[nodiscard]] bool lightMapEnabled() const noexcept { return lightMapEnabled_; }
    void setLightMapEnabled(bool enabled) noexcept { lightMapEnabled_ = enabled; }
    // Whether the room's scale map scales it (Rooms.md, "Perspective"); authored, then scripts.
    [[nodiscard]] bool perspectiveScaling() const noexcept { return perspectiveScaling_; }
    void setPerspectiveScaling(bool enabled) noexcept { perspectiveScaling_ = enabled; }

    // Free-form state for the game (not used by the engine).
    std::map<std::string, bool, std::less<>> flags;

    // --- Text (objects with a text appearance only) ----------------------------------------------
    [[nodiscard]] bool hasText() const noexcept { return text_.has_value(); }
    // The current text appearance; nullptr for an object without one.
    [[nodiscard]] const TextAppearance* text() const noexcept { return text_ ? &*text_ : nullptr; }
    // Replaces the text appearance (InvalidState for an object without one). The layout is
    // recomputed when it is next needed.
    [[nodiscard]] Status setText(TextAppearance text);
    // The laid-out text, computed on first use after a change and kept until the next one;
    // nullptr without a text appearance or when `fonts` does not know its font.
    [[nodiscard]] const TextBlock* textBlock(TextMetricsProvider* fonts) const;
    // The rectangle the text occupies when its anchor is at `anchor` (alignment applied, outline
    // included); nullopt like textBlock(). Empty text has a zero size.
    [[nodiscard]] std::optional<RectF> textBounds(TextMetricsProvider* fonts, Vec2 anchor) const;

    // --- Animation (animated objects only) ------------------------------------------------------
    [[nodiscard]] bool isAnimated() const noexcept { return artwork_.isAnimated(); }
    // Its resolved animations; nullptr for a static object.
    [[nodiscard]] const ObjectAnimationSet* animations() const noexcept { return artwork_.animations(); }
    // base's logical animation; empty for a static object.
    [[nodiscard]] const std::string& animation() const noexcept { return artwork_.animation(); }
    // The playback channels (AnimationChannels.h; only base for a static object).
    [[nodiscard]] const AnimationChannels& channels() const noexcept { return artwork_.channels(); }
    // base's playback.
    [[nodiscard]] const animation::AnimationPlayer& player() const noexcept { return channels().base().player; }
    // On `channel` (base or a declared one). NotFound for an unknown animation or channel,
    // InvalidState for a static object (state unchanged).
    [[nodiscard]] Status playAnimation(std::string_view name, std::string_view channel = baseChannel);
    [[nodiscard]] Status restartAnimation(std::string_view channel = baseChannel);
    [[nodiscard]] Status pauseAnimation(std::string_view channel = baseChannel);
    [[nodiscard]] Status resumeAnimation(std::string_view channel = baseChannel);
    [[nodiscard]] Status stopAnimation(std::string_view channel = baseChannel);
    // A channel's playback speed (fixed-point units, AnimationTime.h); InvalidState for a static object.
    [[nodiscard]] Result<std::uint32_t> animationSpeed(std::string_view channel) const { return artwork_.speed(channel, what()); }
    [[nodiscard]] Status setAnimationSpeed(std::string_view channel, std::uint32_t units)
    {
        return artwork_.setSpeed(channel, units, what());
    }
    // Advances every channel by flicks of animation time (RoomInstance::update; nothing else does).
    void update(std::uint64_t flicks) noexcept { artwork_.update(flicks, reporter()); }
    // Advances playback by engine time (see ActorInstance::advanceAnimation).
    void advanceAnimation(double seconds) noexcept { artwork_.advance(seconds, reporter()); }

    // Session snapshots (Snapshots.md): the object's own state. The image override is set
    // separately (setImage); the text appearance is checked by the caller (fonts).
    struct State {
        std::string name;
        Vec2 position;
        bool visible = true;
        bool interactive = true;
        std::optional<bool> pauseable;
        std::optional<float> depth; // EntityDepth::state().
        Appearance appearance;
        bool lightMapEnabled = false;
        bool perspectiveScaling = false;
        std::vector<std::pair<std::string, bool>> flags;
        std::optional<TextAppearance> text;
        ArtworkAnimation::State artwork;
    };
    [[nodiscard]] State captureState() const;
    // Applies a captured state: checked first (nothing changes on failure), no events.
    [[nodiscard]] Status restoreState(const State& state);

private:
    friend class RoomInstance;
    RoomObject(const RoomObjectDefinition& definition, script::ObjectRef handle,
               std::shared_ptr<const ObjectAnimationSet> animations);
    [[nodiscard]] PlaybackReporter reporter() const noexcept { return {handle_, events_}; }
    [[nodiscard]] std::string what() const;

    std::string name_;
    const RoomObjectDefinition* definition_;
    script::ObjectRef handle_;
    Vec2 position_;
    bool visible_ = true;
    bool interactive_;
    std::optional<bool> pauseable_;
    EntityDepth depth_;
    Appearance appearance_;
    bool lightMapEnabled_;
    bool perspectiveScaling_;
    ArtworkAnimation artwork_;
    const RoomEventSink* events_ = nullptr; // The room's (set by RoomInstance); null for snapshots.
    std::optional<TextAppearance> text_;
    std::optional<ImageOverride> image_;
    mutable std::optional<TextBlock> layout_;            // Cached textBlock().
    mutable TextMetricsProvider* layoutFonts_ = nullptr; // The provider layout_ was made with.
};

struct ScenePlacement {
    RoomDrawKind kind;
    float depth;
    std::size_t sequence;
    std::size_t index;
};

[[nodiscard]] std::vector<ScenePlacement> scenePlacements(std::span<const SceneryLayer> layers,
                                                          std::span<const RoomObject> objects,
                                                          std::size_t additional = 0);
void sortScenePlacements(std::vector<ScenePlacement>& placements);
[[nodiscard]] bool sceneAreaCovers(const HitArea& area, Vec2 point, Vec2 origin, Vec2 scale);
// Whether a text object's rectangle (RoomObject::textBounds) covers a point; never for empty text.
[[nodiscard]] bool textCovers(const std::optional<RectF>& bounds, Vec2 point) noexcept;
[[nodiscard]] bool sceneSpriteCovers(const RoomSprite& sprite, Vec2 point, const AlphaMask& mask);
// A rigged actor's drawn node sprites, back to front, each with its quad -> room transform and
// inherited opacity and tint; empty for a traditional actor or when no node is drawn.
[[nodiscard]] std::vector<RoomSprite> rigParts(const ActorInstance& actor);
[[nodiscard]] bool sceneSpriteCovers(const RoomSprite& sprite, Vec2 point,
                                     const std::map<AssetPath, std::shared_ptr<const AlphaMask>>& masks);

// A view of a room's actors: ActorInstance& (or const ActorInstance&) in placement order, with
// operator[], size(), empty() and range-for. Like std::span it is a pointer and a size (trivially
// copyable), so references taken from a temporary view, as in `auto& a = room.actors()[0];`,
// refer to the room's actor and stay valid as long as the room (GCC's -Wdangling-reference
// recognises such span-like views; it flags std::views::transform).
template <typename T>
class ActorView {
public:
    using Pointer = std::unique_ptr<std::remove_const_t<T>>;

    class Iterator {
    public:
        explicit Iterator(const Pointer* at) noexcept
            : at_(at)
        {
        }
        T& operator*() const noexcept { return **at_; }
        T* operator->() const noexcept { return at_->get(); }
        Iterator& operator++() noexcept
        {
            ++at_;
            return *this;
        }
        friend bool operator==(Iterator, Iterator) noexcept = default;

    private:
        const Pointer* at_;
    };

    ActorView(const Pointer* data, std::size_t size) noexcept
        : data_(data)
        , size_(size)
    {
    }

    [[nodiscard]] T& operator[](std::size_t index) const noexcept { return *data_[index]; }
    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }
    [[nodiscard]] Iterator begin() const noexcept { return Iterator(data_); }
    [[nodiscard]] Iterator end() const noexcept { return Iterator(data_ + size_); }

private:
    const Pointer* data_;
    std::size_t size_;
};

// An accepted walk request.
struct MovementRequest {
    MovementRequestId id = 0;
    Vec2 requested;
    Vec2 resolved;
    bool completed = false; // Already at the destination: no walking needed.
};

class RoomInstance {
public:
    // Creates the runtime objects and actors of `room`. Checks the script's object declarations
    // (validateRoomScript) and the actors (validateRoomActors) again, so an instance never has a
    // mismatched script. All or nothing: if any actor cannot be created, no instance is returned.
    //
    // Script state: `globals` are the global variables the room's script reads and writes (a
    // game session's); without them the instance creates its own (they then live as long as the
    // instance). Each room object with a declaration in the script gets its own behaviour
    // instance, so its instance variables start at their initial values with every instance of
    // the room. InvalidArgument if `globals` belong to another program than the room's script.
    [[nodiscard]] static Result<std::unique_ptr<RoomInstance>> create(LoadedRoom room, script::ScriptHost& host,
                                                                      std::shared_ptr<script::GlobalState> globals = {});

    ~RoomInstance();
    RoomInstance(const RoomInstance&) = delete;
    RoomInstance& operator=(const RoomInstance&) = delete;

    [[nodiscard]] const RoomResource& resource() const noexcept { return *room_.resource; }
    [[nodiscard]] const std::shared_ptr<const RoomResource>& sharedResource() const noexcept { return room_.resource; }
    // nullptr if the room has no script.
    [[nodiscard]] const std::shared_ptr<const script::Program>& script() const noexcept { return room_.script; }

    // In the order of the resource's layers.
    [[nodiscard]] std::span<SceneryLayer> layers() noexcept { return layers_; }
    [[nodiscard]] std::span<const SceneryLayer> layers() const noexcept { return layers_; }
    // nullptr if there is no such layer (in this instance).
    [[nodiscard]] SceneryLayer* layer(std::string_view id) noexcept;
    [[nodiscard]] SceneryLayer* layer(script::ObjectRef handle) noexcept;
    [[nodiscard]] const SceneryLayer* layer(script::ObjectRef handle) const noexcept;

    // In the order of the resource's objects.
    [[nodiscard]] std::span<RoomObject> objects() noexcept { return objects_; }
    [[nodiscard]] std::span<const RoomObject> objects() const noexcept { return objects_; }
    // nullptr if there is no such object (in this instance).
    [[nodiscard]] RoomObject* object(std::string_view id) noexcept;
    [[nodiscard]] const RoomObject* object(std::string_view id) const noexcept;
    [[nodiscard]] RoomObject* object(script::ObjectRef handle) noexcept;
    [[nodiscard]] const RoomObject* object(script::ObjectRef handle) const noexcept;

    // In the order of the resource's actor placements (ActorView: actors()[i], size(), range-for).
    [[nodiscard]] ActorView<ActorInstance> actors() noexcept { return {actors_.data(), actors_.size()}; }
    [[nodiscard]] ActorView<const ActorInstance> actors() const noexcept { return {actors_.data(), actors_.size()}; }
    // nullptr if there is no such actor (in this instance).
    [[nodiscard]] ActorInstance* actor(std::string_view id) noexcept;
    [[nodiscard]] const ActorInstance* actor(std::string_view id) const noexcept;
    [[nodiscard]] ActorInstance* actor(script::ObjectRef handle) noexcept;
    [[nodiscard]] const ActorInstance* actor(script::ObjectRef handle) const noexcept;

    // Advances the room by `deltaSeconds` of engine time: first it settles any idle animation
    // still pending from the last update (settlePendingIdles), then moves every walking actor
    // along its path (position, facing, walk animation; an arrival leaves the idle pending), then
    // advances every actor's animation playback.
    // While `gamePaused`, the pauseable actors and objects are frozen: they neither move nor
    // animate, and keep their paths, movement requests and animation frames as they are.
    void update(double deltaSeconds, bool gamePaused = false);

    // Walks `actor` (one of this room's) towards `destination` (room coordinates) along a path
    // through the walkable areas, replacing any walk in progress from where the actor stands. With
    // NearestReachable a destination outside the walkable area, or in an area that cannot be
    // reached, becomes the nearest reachable point. Transactional: on failure nothing changes.
    //   * InvalidArgument: not this room's actor, or a non-finite destination;
    //   * InvalidState: the actor has no movement configuration, or the room no walkable areas;
    //   * NotFound: the actor stands outside the walkable area, the destination is unreachable
    //     (Strict), or the walk or idle animation has no clip for a facing the path needs.
    // A destination the actor is already at completes immediately (MovementRequest::completed).
    [[nodiscard]] Result<MovementRequest> walkTo(ActorInstance& actor, Vec2 destination,
                                                 navigation::DestinationPolicy policy =
                                                     navigation::DestinationPolicy::NearestReachable);
    // Walks `actor` in a straight line to `destination`, ignoring the walkable areas (it may start
    // and end anywhere, also outside the room), with everything else as walkTo: speed, perspective,
    // facing, walk and idle animations, replacement and cancellation. Transactional:
    //   * InvalidArgument: not this room's actor, or a destination that is not finite or lies
    //     beyond maxActorCoordinate;
    //   * InvalidState: the actor has no movement configuration;
    //   * NotFound: the walk or idle animation has no clip for the facing of the line.
    // A destination the actor is already at completes immediately.
    [[nodiscard]] Result<MovementRequest> forceWalk(ActorInstance& actor, Vec2 destination);
    // Replaces the path of an in-progress nearest-reachable request under the same request ID
    // (InvalidState for a forced walk: it is never replanned).
    [[nodiscard]] Result<MovementRequest> replanWalk(ActorInstance& actor, MovementRequestId request, Vec2 destination);
    // Continuous walking (ActorInstance.h, "Movement"): whether an actor arrived and its idle
    // animation is still pending, and selecting it for every such actor.
    [[nodiscard]] bool hasPendingIdles() const noexcept;
    void settlePendingIdles() noexcept;
    // The room's navigation (null if it has no walkable areas).
    [[nodiscard]] const navigation::NavigationMap* navigation() const noexcept { return room_.navigation.get(); }
    // The visible layers, objects and actors, in drawing order (RoomDrawList.h), seen through
    // `view` (the camera; the default draws room coordinates as they are).
    [[nodiscard]] RoomDrawList drawList(const SceneView& view = {}) const;
    [[nodiscard]] Extent2D imageSize(const AssetPath& path) const noexcept;
    // The sizes of the room's images (RoomObject::sprite).
    [[nodiscard]] const std::map<AssetPath, Extent2D>& imageSizes() const noexcept { return room_.imageSizes; }
    // The foremost eligible entity at a screen point seen through `view` (with the default view
    // a room point). A blocking layer can occlude the point, in which case this returns the same
    // null entity reference as a miss. Never a layer, never a fully transparent entity (an
    // artwork-free object region stays pickable).
    [[nodiscard]] script::Value entityAt(Vec2 position, const SceneView& view = {}) const;
    // The screen rectangle an entity's artwork covers through `view` (rotation and projection
    // applied; conservative), and the projection of its room position; for speech.
    [[nodiscard]] std::optional<RectF> artworkScreenBounds(const ActorInstance& actor, const SceneView& view) const;
    [[nodiscard]] std::optional<RectF> artworkScreenBounds(const RoomObject& object, const SceneView& view) const;
    // The screen rectangle an actor of this room takes in scene composition (depth lines): its
    // turned artwork and its turned hit area, each boxed after turning. Null for another room's.
    [[nodiscard]] std::optional<RectF> screenFootprint(const ActorInstance& actor, const SceneView& view) const;
    [[nodiscard]] static Transform2D projectionOf(const Appearance& appearance, const SceneView& view) noexcept
    {
        return sceneProjection(view, appearance.parallax, appearance.zoomFactor);
    }
    // The room's scale map (Perspective.h; inactive without one).
    [[nodiscard]] const Perspective& perspective() const noexcept { return perspective_; }
    // An object's or layer's perspective scale: the scale map at its position when it takes part
    // (perspectiveScaling()), else 1. Its artwork, hit area and text scale about its position.
    // Manual x perspective, per axis (the perspective part only where the entity takes part).
    [[nodiscard]] Vec2 effectiveScale(const RoomObject& object) const noexcept;
    [[nodiscard]] Vec2 effectiveScale(const SceneryLayer& layer) const noexcept;
    // --- Light maps (Rooms.md, "Light maps") ------------------------------------------------------
    // The selected light map's name; empty when none is selected (neutral white light).
    [[nodiscard]] const std::string& lightMap() const noexcept { return lightMap_; }
    // Selects one of the room's light maps by name, "" none. NotFound (selection unchanged) for a
    // name the room does not declare.
    [[nodiscard]] Status setLightMap(std::string_view name);
    // The selected map's light at a room position (neutralLight without a selection): the same
    // for every camera, projection and appearance.
    [[nodiscard]] LightColor lightAt(Vec2 position) const noexcept;

    // The groups of entities whose depth lines contradicted each other, as warned about.
    [[nodiscard]] const std::set<std::string>& reportedDepthCycles() const noexcept { return reportedDepthCycles_; }

    // The integration point for event dispatch: invokes the handler `event` of the object with
    // identifier `objectId`, with that object's handle as self (ScriptHost::dispatch).
    //   * NotFound: the room has no object `objectId`;
    //   * {handled = false}: the room has no script, or the script has no such handler;
    //   * otherwise the started coroutine.
    [[nodiscard]] Result<script::DispatchResult> dispatch(std::string_view objectId, std::string_view event,
                                                          std::vector<script::Value> arguments = {},
                                                          script::CompletionRef completion = {});
    // Invokes the handler `event` of the script's "room:" declaration, running for this room's
    // behaviour instance (its room variables). {handled = false} without a script, a room
    // declaration or that handler. A supplied completion resolves when the handler ends.
    [[nodiscard]] Result<script::DispatchResult> dispatchRoom(std::string_view event,
                                                              std::vector<script::Value> arguments = {},
                                                              script::CompletionRef completion = {});
    // Runs the room handler `event` to completion now, without suspending (ScriptHost::invokeNow):
    // the room's init().
    [[nodiscard]] Result<script::InvokeResult> invokeRoom(std::string_view event);
    // Invokes the handler `event` of actor `actorId`'s behaviour (the "actor:" declaration of its
    // actor resource's script), running for that actor: self is the actor, its instance variables
    // are its own. The coroutine (and what it spawns) belongs to the actor's execution owner.
    // NotFound: no such actor; {handled = false}: its script has no actor declaration or no such
    // handler.
    [[nodiscard]] Result<script::DispatchResult> dispatchActor(std::string_view actorId, std::string_view event,
                                                               std::vector<script::Value> arguments = {},
                                                               script::CompletionRef completion = {});
    // Starts a global function of the script (e.g. "enter"). NotFound without a script.
    [[nodiscard]] Result<script::CoroutineHandle> start(std::string_view function,
                                                        std::vector<script::Value> arguments = {});

    // The global variables the room's script uses (null without a script).
    [[nodiscard]] const std::shared_ptr<script::GlobalState>& globals() const noexcept { return globals_; }
    // The script state of object `objectId` (its instance variables); null if the object has no
    // declaration in the script (or there is no such object).
    [[nodiscard]] std::shared_ptr<script::BehaviourInstance> objectScript(std::string_view objectId) const;
    // The script state of actor `actorId` (its instance variables); null without an actor
    // declaration (or there is no such actor).
    [[nodiscard]] std::shared_ptr<script::BehaviourInstance> actorScript(std::string_view actorId) const;
    // The execution owner of actor `actorId`'s coroutines (noExecutionOwner if there is none).
    [[nodiscard]] script::ExecutionOwner actorOwner(std::string_view actorId) const;
    // The script state of the room's "room:" declaration (its room variables); null without one.
    [[nodiscard]] const std::shared_ptr<script::BehaviourInstance>& roomScript() const noexcept { return roomScript_; }

    // Pausing: the room's pauseability (the resource's, replaced by set_pauseable) and the key its
    // handlers' coroutines carry (unique, never reused). An object inherits the room's value
    // unless it has its own.
    [[nodiscard]] bool pauseable() const noexcept { return pauseable_; }
    void setPauseable(bool pauseable) noexcept { pauseable_ = pauseable; }
    [[nodiscard]] bool isPauseable(const RoomObject& object) const noexcept { return object.pauseable().value_or(pauseable_); }
    [[nodiscard]] bool isPauseable(const SceneryLayer& layer) const noexcept { return layer.pauseable().value_or(pauseable_); }
    [[nodiscard]] script::PauseKey pauseKey() const noexcept { return pauseKey_; }
    // The execution owner of the room's own coroutines (and what they spawn).
    [[nodiscard]] script::ExecutionOwner owner() const noexcept { return owner_; }

    // Coroutines of this instance (started by it, or spawned by those) that have not ended yet.
    [[nodiscard]] std::size_t activeCoroutineCount() const;

    // Receives the room's operation events (RoomEvents.h): walks and playbacks ending, and the
    // room's destruction. At most one listener; nullptr detaches. The listener must detach (or
    // outlive the room) before it is destroyed.
    void setEventListener(RoomEventListener* listener) noexcept { events_.listener = listener; }
    [[nodiscard]] RoomEventListener* eventListener() const noexcept { return events_.listener; }
    // The fonts text objects are laid out with (drawing, picking, measuring); without them text
    // objects have no extent. Must outlive the room or be reset.
    void setTextMetrics(TextMetricsProvider* fonts) noexcept { textMetrics_ = fonts; }
    // The room rectangle an actor's current frame, or an object's sprite, frame or text, covers;
    // nullopt for an entity without artwork (speech places itself above it, Speech.md).
    [[nodiscard]] std::optional<RectF> artworkBounds(const ActorInstance& actor) const;
    // The room-space bounds of an actor's artwork turned by its rotation (before projection).
    [[nodiscard]] std::optional<RectF> turnedArtworkBounds(const ActorInstance& actor) const;
    [[nodiscard]] std::optional<RectF> artworkBounds(const RoomObject& object) const;
    // An object's artwork as drawn: scaled by its perspective about its position, then mirrored.
    [[nodiscard]] std::optional<RoomSprite> objectSprite(const RoomObject& object) const;
    // A text object's laid-out text as drawn (perspective scale included); nullopt without fonts.
    [[nodiscard]] std::optional<RectF> objectTextBounds(const RoomObject& object) const;
    [[nodiscard]] TextMetricsProvider* textMetrics() const noexcept { return textMetrics_; }

private:
    [[nodiscard]] Result<MovementRequest> planWalk(ActorInstance& actor, Vec2 destination,
                                                   navigation::DestinationPolicy policy, MovementRequestId request);

    [[nodiscard]] std::vector<ScenePlacement> sceneOrder(const SceneView& view) const;
    [[nodiscard]] std::optional<RectF> compositionBounds(const ScenePlacement& item, const SceneView& view) const;
    [[nodiscard]] const Appearance& appearanceOf(const ScenePlacement& item) const noexcept;
    [[nodiscard]] Vec2 anchorOf(const ScenePlacement& item) const noexcept;
    // The light an item takes: lightAt(its position) if it takes part, else neutral.
    [[nodiscard]] LightColor lightOf(const ScenePlacement& item) const noexcept;
    // Room-space artwork of the item (its sprite or text rectangle) to the screen: rotation
    // around the anchor, then the item's projection.
    [[nodiscard]] Transform2D artworkTransform(const ScenePlacement& item, const SceneView& view) const noexcept;
    [[nodiscard]] std::span<const Vec2> depthLineOf(const ScenePlacement& item) const noexcept;
    [[nodiscard]] std::string describePlacement(const ScenePlacement& item) const;
    [[nodiscard]] std::optional<RoomSprite> spriteFor(const ScenePlacement& item) const;
    [[nodiscard]] std::optional<RoomSprite> sizedSprite(const AssetPath& image, Vec2 position, Vec2 pivot) const;

    RoomInstance(LoadedRoom room, script::ScriptHost& host, std::shared_ptr<script::GlobalState> globals,
                 std::vector<std::unique_ptr<ActorInstance>> actors);

    LoadedRoom room_;
    script::ScriptHost& host_;
    script::ExecutionOwner owner_; // Of every coroutine this instance starts (and they spawn).
    script::PauseKey pauseKey_;
    bool pauseable_;
    RoomEventSink events_;         // Shared by the actors and objects (stable address).
    TextMetricsProvider* textMetrics_ = nullptr;
    std::string lightMap_;                           // Selected light map ("" none).
    const EnvironmentMap* activeLightMap_ = nullptr; // Its data (owned by room_.lightMaps).
    Perspective perspective_;                        // Refers to room_.resource's scale map.
    // The contradictory depth-line groups already warned about (sorted names, joined): each is
    // reported once per room instance (Rooms.md, "Depth lines").
    mutable std::set<std::string> reportedDepthCycles_;
    std::vector<SceneryLayer> layers_;
    std::vector<RoomObject> objects_;
    std::vector<std::unique_ptr<ActorInstance>> actors_;
    std::shared_ptr<script::GlobalState> globals_;
    // Per object (objectScripts_[i] for objects_[i]): its behaviour instance, or null.
    std::vector<std::shared_ptr<script::BehaviourInstance>> objectScripts_;
    std::shared_ptr<script::BehaviourInstance> roomScript_;
    // Per actor (actorScripts_[i], actorOwners_[i] for actors_[i]): its behaviour instance (or
    // null) and the owner of its coroutines.
    std::vector<std::shared_ptr<script::BehaviourInstance>> actorScripts_;
    std::vector<script::ExecutionOwner> actorOwners_;
};

} // namespace schuimm::room

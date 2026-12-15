#pragma once

// RoomResource: the immutable, authored description of a room, as read from a room resource file
// (*.room.json, format described in Documentation/Architecture/Rooms.md). Plain data: no
// mutable gameplay state, no loaded images, no script program. A RoomInstance (RoomInstance.h)
// adds the live state; the same RoomResource is shared by every instance of the room.
//
// Coordinates are room-space pixels: origin at the top-left corner of the room, x to the right,
// y down (the engine's convention, see Graphics.md). A room is `size.width` x `size.height`
// pixels.

#include "Core/Common/Geometry.h"
#include "Resource/AssetPath.h"
#include "Room/AnimationEnd.h"
#include "Room/EntityAppearance.h"
#include "Room/Facing.h"
#include "Room/HitArea.h"
#include "Room/InteractionPoint.h"
#include "Room/SpeechStyle.h"
#include "Room/TextAppearance.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::room {

// The room resource format version this engine reads (the only one: formats are provisional
// before release, see Documentation/Architecture/ResourceFormats.md).
inline constexpr int roomResourceVersion = 1;

// Limits of a room or interface resource, enforced by the JSON loader and the compiled reader.
inline constexpr int maxRoomSize = 65536;            // Pixels, per side.
inline constexpr std::size_t maxSceneryLayers = 4096; // Per room or interface.
inline constexpr std::size_t maxLightMaps = 64;       // Per room.
inline constexpr std::size_t maxSceneObjects = 65536; // Per room or interface.
inline constexpr std::size_t maxRegions = 65536;      // Per room.
inline constexpr std::size_t maxPlacements = 65536;   // Actors placed in a room.
inline constexpr std::size_t maxScaleMapPoints = 65536;
// Animation resources, and animations, of one animated layer, object or item.
inline constexpr std::size_t maxAnimationEntries = 4096;

// A logical animation of a room object: one clip of one of its animation resources. Objects
// have no facings, so there are no directional variants.
struct ObjectClipMapping {
    std::string resource; // Name in ObjectAnimationConfig::resources.
    std::string clip;
    AnimationEnd end = AnimationEnd::Hold; // on_finish.

    friend bool operator==(const ObjectClipMapping&, const ObjectClipMapping&) = default;
};

// The animation configuration of an animated room object, as authored. The clips are resolved
// when the room is loaded (LoadedRoom::objectAnimations).
struct ObjectAnimationConfig {
    std::map<std::string, AssetPath, std::less<>> resources;         // Name -> .anim.json.
    std::map<std::string, ObjectClipMapping, std::less<>> animations; // Logical name -> clip.
    std::string defaultAnimation;                                     // Plays on base when the room starts.
    std::vector<std::string> channels; // Declared playback channels besides base (AnimationChannels.h).

    friend bool operator==(const ObjectAnimationConfig&, const ObjectAnimationConfig&) = default;
};

// A room object's visual is one of four, chosen by the resource:
//   * a static sprite (`sprite`, placed with `pivot`);
//   * an animation configuration (`animation`; each frame carries its own pivot);
//   * text (`text`, laid out at `position` by its alignment);
//   * no artwork (an optional hit area can still make the object selectable).
// A definition has at most one of sprite, animation and text; the loader rejects more.
// This constrains the definition, not what scripts may show at run time.
struct RoomObjectDefinition {
    std::string id;
    std::optional<AssetPath> sprite;
    std::optional<ObjectAnimationConfig> animation;
    std::optional<TextAppearance> text;
    SpeechStyle speech{};
    Vec2 position;
    Vec2 pivot;

    bool interactive = true;
    std::optional<HitArea> hitArea = std::nullopt;
    InteractionPoint interaction{};

    std::optional<std::string> name{};
    // Whether the object keeps progressing while the game is paused; nullopt: as its room (or
    // interface) does. An explicit value overrides the parent.
    std::optional<bool> pauseable = std::nullopt;
    // Rooms only (Rooms.md, "Depth"): an explicit depth that replaces the ground y, and a depth
    // line: at least two local points, x relative to `position.x` and strictly increasing, y
    // relative to the reference depth (`depth`, or the ground y without it).
    std::optional<float> depth = std::nullopt;
    std::vector<Vec2> depthLine = {};
    // Projection and appearance (Rooms.md): parallax and zoom factor in rooms only; no flipping
    // for a text object.
    Appearance appearance = {};
    // Rooms only (Rooms.md, "Light maps"): whether the room's light map lights the object.
    bool lightMapEnabled = false;
    // Rooms only (Rooms.md, "Perspective"): whether the room's scale map scales the object.
    bool perspectiveScale = false;

    friend bool operator==(const RoomObjectDefinition&, const RoomObjectDefinition&) = default;
};

// A scenery layer (Rooms.md, "Scenery layers"): non-interactive artwork of a room or interface
// that scripts can change (position, visibility, animation) but that has no handlers, no name and
// no interaction. Its artwork is a static sprite placed with `pivot`, or an animation
// configuration (each frame carries its own pivot); exactly one of them. `position` is where the
// pivot lands. A blocking layer stops picking where its artwork covers the point.
struct SceneryLayerDefinition {
    std::string id;
    std::optional<AssetPath> sprite;
    std::optional<ObjectAnimationConfig> animation;
    Vec2 position;
    Vec2 pivot;
    bool visible = true;
    // nullopt: as its room (or interface) does; an explicit value overrides the parent.
    std::optional<bool> pauseable = std::nullopt;
    bool blocksPicking = false;
    // Rooms only (Rooms.md, "Depth"): an explicit depth that replaces the ground y, and a depth
    // line: at least two local points, x relative to `position.x` and strictly increasing, y
    // relative to the reference depth (`depth`, or the ground y without it).
    std::optional<float> depth = std::nullopt;
    std::vector<Vec2> depthLine = {};
    // Projection and appearance (Rooms.md): parallax and zoom factor in rooms only; no flipping
    // for a text object.
    Appearance appearance = {};
    // Rooms only (Rooms.md, "Light maps"): whether the room's light map lights the layer.
    bool lightMapEnabled = false;
    // Rooms only (Rooms.md, "Perspective"): whether the room's scale map scales the layer.
    bool perspectiveScale = false;

    friend bool operator==(const SceneryLayerDefinition&, const SceneryLayerDefinition&) = default;
};

struct ScalePoint {
    float y = 0.0f;
    float scale = 1.0f;

    friend bool operator==(ScalePoint, ScalePoint) = default;
};

// Scales of a scale map's points.
inline constexpr double minScaleMapScale = 0.001;
inline constexpr double maxScaleMapScale = 1000.0;

// Perspective scale by ground position (Room/Perspective.h).
// Linear: at least two points with strictly increasing y (as stored), each scale in
// [minScaleMapScale, maxScaleMapScale]; evaluated by evaluateScaleMap: piecewise linear in y,
// clamped beyond the first and last point.
// Texture: a greyscale image stretched over the room (EnvironmentMap.h), black giving minScale
// and white maxScale, minScale <= maxScale, both in [minScaleMapScale, maxScaleMapScale].
struct ScaleMap {
    enum class Type { Linear, Texture };
    Type type = Type::Linear;
    std::vector<ScalePoint> points; // Linear only.
    std::optional<AssetPath> image = std::nullopt; // Texture only.
    float minScale = 1.0f;                         // Texture only.
    float maxScale = 1.0f;                         // Texture only.

    friend bool operator==(const ScaleMap&, const ScaleMap&) = default;
};

// A walkable polygon: simple (Navigation/Polygon.h) and inside the room.
struct WalkableArea {
    std::string id;
    std::vector<Vec2> points;

    friend bool operator==(const WalkableArea&, const WalkableArea&) = default;
};

// Named geometry for future scripts and runtime systems; it declares no behaviour.
struct RoomRegion {
    enum class Shape { Rectangle, Polygon };
    std::string id;
    Shape shape = Shape::Rectangle;
    RectF rectangle;          // Shape::Rectangle: top-left corner and size.
    std::vector<Vec2> points; // Shape::Polygon.

    friend bool operator==(const RoomRegion&, const RoomRegion&) = default;
};

// Where and how an actor appears in this room: the initial state of the room's actor instance,
// applied every time the room is instantiated. `id` is room-local (another room may use the same
// one); `actor` names the reusable actor resource. Unset values come from the actor resource's
// defaults (visible: true).
struct ActorPlacement {
    std::string id;
    AssetPath actor;
    Vec2 position; // Ground point.
    std::optional<Facing> facing;
    std::optional<std::string> animation;
    std::optional<Vec2> scale;      // The manual scale (overrides the resource's default_scale).
    std::optional<bool> visible;
    std::optional<float> walkSpeed; // Overrides the actor resource's movement speed.

    std::optional<bool> interactive = std::nullopt;
    std::optional<HitArea> hitArea = std::nullopt;

    std::optional<std::string> name{};
    std::optional<float> depth = std::nullopt; // An explicit depth that replaces the ground y.
    // Parallax, zoom factor, opacity and tint; never flipped. Its scale stays [1, 1]: the
    // placement's own `scale` above overrides the resource default instead.
    Appearance appearance = {};
    std::optional<bool> lightMapEnabled = std::nullopt; // Overrides the actor resource's light_map_enabled.

    friend bool operator==(const ActorPlacement&, const ActorPlacement&) = default;
};

inline constexpr float minRoomCameraZoom = 0.05f; // The engine camera's zoom limits.
inline constexpr float maxRoomCameraZoom = 64.0f;
inline constexpr float defaultCameraSmoothing = 4.0f; // Camera following (Adventure.md, "The camera").
inline constexpr float maxCameraSmoothing = 1.0e6f;
inline constexpr float maxCameraDeadZone = 1.0e6f; // Virtual-screen pixels.

// The room's camera when it is entered (`"camera"`): the centre of the view in room coordinates
// and the zoom, and how the camera follows its target: the smoothing (0: at once) and the dead
// zone's half extents in virtual-screen pixels (0: none along that axis). Without it the camera
// starts at (0, 0) with zoom 1 (kept inside the room's bounds), smoothing 4 and no dead zone.
struct RoomCamera {
    Vec2 position{0.0f, 0.0f};
    float zoom = 1.0f;
    float smoothing = defaultCameraSmoothing;
    Vec2 deadZone{0.0f, 0.0f};

    friend bool operator==(const RoomCamera&, const RoomCamera&) = default;
};

struct RoomResource {
    std::string id;
    Extent2D size;
    std::optional<AssetPath> script;     // The room's script source (.sch), if any (a source of the game program).
    std::vector<SceneryLayerDefinition> layers;
    std::vector<RoomObjectDefinition> objects;
    std::optional<ScaleMap> scaleMap;
    std::vector<WalkableArea> walkableAreas;
    std::vector<RoomRegion> regions;
    std::vector<ActorPlacement> actors;
    RoomCamera camera = {};
    bool pauseable = true; // Whether the room freezes while the game is paused.
    // Light maps (Rooms.md, "Light maps"): RGB images by name, stretched over the room, and the
    // one selected when the room starts (none: neutral white).
    std::map<std::string, AssetPath, std::less<>> lightMaps = {};
    std::optional<std::string> lightMap = std::nullopt;

    [[nodiscard]] const RoomObjectDefinition* findObject(std::string_view objectId) const noexcept
    {
        for (const RoomObjectDefinition& object : objects) {
            if (object.id == objectId) return &object;
        }
        return nullptr;
    }

    friend bool operator==(const RoomResource&, const RoomResource&) = default;
};

} // namespace schuimm::room

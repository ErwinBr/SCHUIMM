#pragma once

// Rigs (*.rig.json): reusable hierarchies of named nodes. A node is a 2D transform with visual
// properties and, optionally, a sprite; nodes without artwork group and move their children
// (a "hip" that carries both legs). Clips (KeyframeClip.h) animate node properties by name; a
// rig is immutable once loaded and shared by every actor that uses it.
//
// Every node has a rest pose: the value of each animatable property when no clip controls it.
// Pose evaluation (Pose.h) always starts from the rest pose, so a property a clip does not
// animate shows its rest value.
//
// Hierarchy and drawing order are independent: a child inherits its parent's transform,
// visibility, opacity and tint, but is drawn by its own draw_order (ties: the order the nodes are
// declared in), so an arm can pass behind the torso while staying attached to the shoulder.
// Documentation/Architecture/Rigs.md describes the format.

#include "Animation/Sprite.h"
#include "Core/Common/Geometry.h"
#include "Resource/AssetPath.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::animation {

inline constexpr int rigVersion = 1;
inline constexpr std::size_t maxRigNodes = 1024;
// The deepest chain of parents, counting the root node as depth 1.
inline constexpr std::size_t maxRigDepth = 64;
// Limits of the animatable values (rest pose and keyframes alike).
inline constexpr double maxNodeRotation = 1'000'000.0; // Degrees, either way: many turns.
inline constexpr double maxNodeScale = 1000.0;           // |x| and |y|; 0 and negatives allowed.
inline constexpr int maxDrawOrder = 1'000'000;            // |draw_order|.

// The animatable properties of a node, as clip tracks name them.
enum class NodeProperty : std::uint8_t {
    Sprite,     // Discrete: the node's sprite, or none.
    Position,   // Continuous: offset from the parent's origin, in the parent's space (pixels).
    Rotation,   // Continuous: degrees, clockwise on screen; never wrapped (720 is two turns).
    Scale,      // Continuous: x and y factors.
    Opacity,    // Continuous: 0 to 1, multiplied down the hierarchy.
    Tint,       // Continuous: an opaque colour, multiplied down the hierarchy.
    Visible,    // Discrete: an invisible node hides its children too.
    FlipX,      // Discrete: mirrors the node (and its children) horizontally about its origin.
    FlipY,      // Discrete: the same vertically.
    DrawOrder,  // Discrete: integer, lower drawn first.
};
inline constexpr std::size_t nodePropertyCount = 10;

[[nodiscard]] const char* nodePropertyName(NodeProperty property) noexcept;
[[nodiscard]] std::optional<NodeProperty> parseNodeProperty(std::string_view name) noexcept;
// Discrete properties change only in steps; continuous ones may interpolate.
[[nodiscard]] constexpr bool isDiscrete(NodeProperty property) noexcept
{
    switch (property) {
    case NodeProperty::Position:
    case NodeProperty::Rotation:
    case NodeProperty::Scale:
    case NodeProperty::Opacity:
    case NodeProperty::Tint: return false;
    default: return true;
    }
}

// Straight RGB factors, 0 to 1 (white: unchanged).
using TintColor = std::array<float, 3>;
inline constexpr TintColor whiteTintColor{1.0f, 1.0f, 1.0f};
// 0xRRGGBB(AA) -> factors (alpha ignored).
[[nodiscard]] TintColor tintColor(std::uint32_t rgba) noexcept;

// The values of a node's animatable properties. `sprite` points at a sprite owned by the rig or
// by a clip, which outlive the pose that uses it; nullptr: no artwork.
struct NodeValues {
    const SpriteDefinition* sprite = nullptr;
    Vec2 position{};
    float rotation = 0.0f;
    Vec2 scale{1.0f, 1.0f};
    float opacity = 1.0f;
    TintColor tint = whiteTintColor;
    bool visible = true;
    bool flipX = false;
    bool flipY = false;
    int drawOrder = 0;

    friend bool operator==(const NodeValues&, const NodeValues&) = default;
};

struct RigNode {
    std::string name;
    std::optional<std::size_t> parent; // Index into Rig::nodes; none for a root.
    std::size_t depth = 1;             // 1 for a root.
    std::optional<SpriteDefinition> restSprite;
    NodeValues rest; // rest.sprite is unused (nullptr): the rest sprite is restSprite.

    // The rest pose, with its sprite.
    [[nodiscard]] NodeValues restValues() const noexcept
    {
        NodeValues values = rest;
        values.sprite = restSprite ? &*restSprite : nullptr;
        return values;
    }

    friend bool operator==(const RigNode&, const RigNode&) = default;
};

struct Rig {
    // In declaration order, which breaks drawing-order ties. Names are unique.
    std::vector<RigNode> nodes;
    // Node indices with every parent before its children: the evaluation order.
    std::vector<std::size_t> evaluationOrder;
    std::vector<AssetPath> spriteSheets; // The sheets it references, sorted, without repeats.
    std::vector<AssetPath> images;       // Images it names directly, sorted, without repeats.

    [[nodiscard]] std::optional<std::size_t> findNode(std::string_view name) const noexcept;

    friend bool operator==(const Rig&, const Rig&) = default;
};

} // namespace schuimm::animation

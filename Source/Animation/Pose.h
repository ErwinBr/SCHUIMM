#pragma once

// Pose evaluation: the state of every node of a rig at one moment, from its rest pose and the
// clips that currently contribute to it. Shared by drawing, hit testing and measuring, so they
// always agree. No graphics API is involved.
//
// Binding. A clip names nodes; bindClip resolves every track's node to an index of one rig, once,
// when the clip is loaded for that rig. A clip that names a node the rig does not have is
// rejected then, never during playback.
//
// Precedence. evaluate() takes the contributing clips in ascending precedence (the playback
// started last comes last). It starts every node from its rest pose and applies each
// contribution's tracks in that order, so for each node property the latest-started contribution
// that animates it wins and a property nobody animates keeps its rest value. Nothing carries
// over from earlier evaluations.
//
// Composition (Documentation/Architecture/Rigs.md, "Transforms"). A node's local transform is
//
//     local = translate(position) * rotate(rotation) * scale(scale.x * fx, scale.y * fy)
//
// with fx = -1 when flip_x (fy likewise), mapping the node's own space into its parent's. Its
// world transform (node space -> rig space) is parent.world * local, and its sprite's quad, in
// sprite pixels with the pivot on the node's origin, is placed by
//
//     spriteTransform = world * translate(-pivot)
//
// The matrices are composed as they are, never decomposed into position, rotation and scale, so
// a rotated child of a non-uniformly scaled parent shears as it should. Visibility, opacity and
// tint are inherited: a node is shown only if it and all its ancestors are visible; its opacity
// and tint are its own times its parent's (effective) ones.
//
// Numerical limits. Every property is limited on its own (Rig.h), but scales multiply down the
// hierarchy (64 levels of 1000 would overflow a float many times over). So the composition is
// done in double and every node's world transform is checked: it is *valid* when all its
// coefficients are finite, its linear part (a, b, c, d) is within maxRigLinearFactor, its origin
// within maxRigExtent of the rig's, and its parent is valid. An invalid node and all its
// descendants have no geometry: they are not drawn, picked or measured, until a later
// evaluation (another moment of the animation) brings them back in range. Nothing is clamped,
// which would distort rotations and shear. A node's sprite is drawn only if its four corners
// also lie within maxRigExtent; a valid node whose sprite is too large, or that has no sprite,
// still places its children. A singular transform (a scale of 0) is valid: its sprite has no
// area, covers nothing and is never given an artificial inverse.
//
// Drawing order. drawOrder() lists the nodes that are drawn (shown, valid, with a sprite whose
// geometry is within the limits, opacity above 0), back to front: by draw_order, then by
// declaration order.
//
// Memory: the buffers are sized for the rig on the first evaluation and reused; evaluating the
// same rig again allocates nothing.

#include "Animation/KeyframeClip.h"
#include "Animation/Rig.h"
#include "Core/Common/Error.h"
#include "Core/Common/Transform2D.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace schuimm::animation {

// The largest distance along either axis from the rig's origin, in rig pixels, of any evaluated
// node origin or drawn sprite corner: the engine's coordinate range (maxCoordinate, the limit of
// every authored position and of actor positions).
inline constexpr double maxRigExtent = 1048576.0;
// The largest magnitude of a composed node transform's linear coefficients: how many rig pixels
// one pixel of a node's own space may become (the width of the largest room).
inline constexpr double maxRigLinearFactor = 65536.0;

// A clip bound to a rig: the clip and, per track, the index of the node it animates.
struct BoundClip {
    std::shared_ptr<const KeyframeClip> clip;
    std::vector<std::uint32_t> trackNodes; // Parallel to clip->tracks.
};

// InvalidData naming `clipName` and `rigName` if a track's node is not in `rig`.
[[nodiscard]] Result<BoundClip> bindClip(const Rig& rig, std::shared_ptr<const KeyframeClip> clip,
                                         std::string_view rigName, std::string_view clipName);

// One clip's contribution to a pose: the bound clip (of the pose's rig) and its playback
// position (AnimationPlayer units).
struct PoseContribution {
    const BoundClip* clip = nullptr;
    std::uint64_t position = 0;
};

struct EvaluatedNode {
    NodeValues local;        // The node's own values: rest pose with the contributions applied.
    Transform2D world;       // Node space -> rig space (identity when not valid).
    bool valid = true;       // The world transform is within the numerical limits (see above).
    bool visible = true;     // Inherited: the node and every ancestor are visible.
    float opacity = 1.0f;    // Inherited (multiplied).
    TintColor tint = whiteTintColor; // Inherited (multiplied).
};

class Pose {
public:
    // Evaluates `rig` with `contributions` in ascending precedence (see above). Contributions with
    // a null clip are skipped.
    void evaluate(const Rig& rig, std::span<const PoseContribution> contributions);

    [[nodiscard]] std::span<const EvaluatedNode> nodes() const noexcept { return nodes_; }
    // Node indices drawn, back to front.
    [[nodiscard]] std::span<const std::size_t> drawOrder() const noexcept { return drawOrder_; }
    // Sprite pixels (pivot on the node's origin) -> rig space. Requires a valid node with a
    // sprite.
    [[nodiscard]] Transform2D spriteTransform(std::size_t node) const noexcept;
    // The smallest rectangle around every drawn sprite's quad, transformed by `outer`; nullopt
    // if nothing is drawn.
    [[nodiscard]] std::optional<RectF> bounds(const Transform2D& outer = Transform2D::identity()) const noexcept;

private:
    std::vector<EvaluatedNode> nodes_;
    // The world transforms as composed, in double (a, b, c, d, tx, ty).
    std::vector<std::array<double, 6>> exact_;
    std::vector<std::size_t> drawOrder_;
};

// A node's local transform from its values (see above).
[[nodiscard]] Transform2D nodeLocalTransform(const NodeValues& values) noexcept;

} // namespace schuimm::animation

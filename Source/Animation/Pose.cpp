#include "Animation/Pose.h"

#include "Animation/NodeValueDecoder.h"
#include "Core/Common/StringBuilder.h"

#include <algorithm>
#include <array>
#include <utility>
#include <cmath>
#include <limits>
#include <numbers>

namespace schuimm::animation {

Result<BoundClip> bindClip(const Rig& rig, std::shared_ptr<const KeyframeClip> clip, std::string_view rigName,
                           std::string_view clipName)
{
    BoundClip bound;
    bound.trackNodes.reserve(clip->tracks.size());
    for (std::size_t i = 0; i < clip->tracks.size(); ++i) {
        const Track& track = clip->tracks[i];
        const auto node = rig.findNode(track.node);
        if (!node) {
            return makeError(ErrorCode::InvalidData,
                             concat(clipName, ": tracks[", i, "].node: rig '", rigName, "' has no node '", track.node,
                                    "' (the clip does not fit the rig)"));
        }
        bound.trackNodes.push_back(static_cast<std::uint32_t>(*node));
    }
    bound.clip = std::move(clip);
    return bound;
}

namespace {

// A rotation by `degrees`, exact for whole quarter turns (sin(pi) is not 0 in floating point,
// which would blur pixel art and make measurements off by a hair).
Transform2D rotationByDegrees(float degrees) noexcept
{
    const double turns = static_cast<double>(degrees) / 90.0;
    if (turns == std::floor(turns)) {
        const auto quarter = static_cast<long long>(std::fmod(turns, 4.0) + 4.0) % 4;
        constexpr float cosines[] = {1.0f, 0.0f, -1.0f, 0.0f};
        constexpr float sines[] = {0.0f, 1.0f, 0.0f, -1.0f};
        return {cosines[quarter], sines[quarter], -sines[quarter], cosines[quarter], 0.0f, 0.0f};
    }
    return Transform2D::rotation(static_cast<float>(static_cast<double>(degrees) * std::numbers::pi / 180.0));
}

using Exact = std::array<double, 6>;

Exact exactOf(const Transform2D& t) noexcept
{
    const auto wide = [](float v) { return static_cast<double>(v); };
    return {wide(t.a), wide(t.b), wide(t.c), wide(t.d), wide(t.tx), wide(t.ty)};
}

// outer * inner, in double.
Exact compose(const Exact& o, const Exact& i) noexcept
{
    return {o[0] * i[0] + o[2] * i[1], o[1] * i[0] + o[3] * i[1], o[0] * i[2] + o[2] * i[3],
            o[1] * i[2] + o[3] * i[3], o[0] * i[4] + o[2] * i[5] + o[4], o[1] * i[4] + o[3] * i[5] + o[5]};
}

bool withinExtent(double x, double y) noexcept
{
    // NaN fails both comparisons.
    return std::fabs(x) <= maxRigExtent && std::fabs(y) <= maxRigExtent;
}

bool validWorld(const Exact& m) noexcept
{
    for (std::size_t k = 0; k < 4; ++k) {
        if (!(std::fabs(m[k]) <= maxRigLinearFactor)) return false;
    }
    return withinExtent(m[4], m[5]);
}

// Whether the node's sprite quad, placed by `world`, lies within the limits.
bool spriteWithinLimits(const Exact& world, const SpriteDefinition& sprite) noexcept
{
    const double w = sprite.source.width;
    const double h = sprite.source.height;
    const double px = static_cast<double>(sprite.pivot.x);
    const double py = static_cast<double>(sprite.pivot.y);
    for (const auto& [x, y] : {std::pair{0.0, 0.0}, std::pair{w, 0.0}, std::pair{w, h}, std::pair{0.0, h}}) {
        const double u = x - px;
        const double v = y - py;
        if (!withinExtent(world[0] * u + world[2] * v + world[4], world[1] * u + world[3] * v + world[5])) return false;
    }
    return true;
}

} // namespace

Transform2D nodeLocalTransform(const NodeValues& values) noexcept
{
    Transform2D local = Transform2D::translation(values.position);
    if (values.rotation != 0.0f) local = local * rotationByDegrees(values.rotation);
    return local * Transform2D::scaling(values.scale.x * (values.flipX ? -1.0f : 1.0f),
                                        values.scale.y * (values.flipY ? -1.0f : 1.0f));
}

void Pose::evaluate(const Rig& rig, std::span<const PoseContribution> contributions)
{
    nodes_.resize(rig.nodes.size());
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) nodes_[i].local = rig.nodes[i].restValues();

    for (const PoseContribution& contribution : contributions) {
        if (contribution.clip == nullptr || contribution.clip->clip == nullptr) continue;
        const KeyframeClip& clip = *contribution.clip->clip;
        for (std::size_t t = 0; t < clip.tracks.size(); ++t) {
            const Track& track = clip.tracks[t];
            NodeValues& values = nodes_[contribution.clip->trackNodes[t]].local;
            const KeyValue value = sampleTrack(track, contribution.position);
            if (track.property == NodeProperty::Sprite) {
                values.sprite = value.integer >= 0 ? &clip.sprites[static_cast<std::size_t>(value.integer)] : nullptr;
            } else {
                applyNodeValue(track.property, value, values);
            }
        }
    }

    exact_.resize(rig.nodes.size());
    for (const std::size_t index : rig.evaluationOrder) {
        EvaluatedNode& node = nodes_[index];
        const Exact local = exactOf(nodeLocalTransform(node.local));
        const auto parent = rig.nodes[index].parent;
        exact_[index] = parent ? compose(exact_[*parent], local) : local;
        node.valid = (!parent || nodes_[*parent].valid) && validWorld(exact_[index]);
        const Exact& m = exact_[index];
        node.world = node.valid ? Transform2D{static_cast<float>(m[0]), static_cast<float>(m[1]), static_cast<float>(m[2]),
                                              static_cast<float>(m[3]), static_cast<float>(m[4]), static_cast<float>(m[5])}
                                : Transform2D::identity();
        if (parent) {
            const EvaluatedNode& above = nodes_[*parent];
            node.visible = above.visible && node.local.visible;
            node.opacity = above.opacity * node.local.opacity;
            for (std::size_t c = 0; c < node.tint.size(); ++c) node.tint[c] = above.tint[c] * node.local.tint[c];
        } else {
            node.visible = node.local.visible;
            node.opacity = node.local.opacity;
            node.tint = node.local.tint;
        }
    }

    drawOrder_.clear();
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const EvaluatedNode& node = nodes_[i];
        if (node.visible && node.valid && node.local.sprite != nullptr && node.opacity > 0.0f &&
            spriteWithinLimits(exact_[i], *node.local.sprite)) {
            drawOrder_.push_back(i);
        }
    }
    std::sort(drawOrder_.begin(), drawOrder_.end(), [this](std::size_t a, std::size_t b) {
        const int left = nodes_[a].local.drawOrder;
        const int right = nodes_[b].local.drawOrder;
        return left != right ? left < right : a < b;
    });
}

Transform2D Pose::spriteTransform(std::size_t node) const noexcept
{
    const EvaluatedNode& evaluated = nodes_[node];
    const Vec2 pivot = evaluated.local.sprite != nullptr ? evaluated.local.sprite->pivot : Vec2{};
    return evaluated.world * Transform2D::translation({-pivot.x, -pivot.y});
}

std::optional<RectF> Pose::bounds(const Transform2D& outer) const noexcept
{
    float left = std::numeric_limits<float>::infinity();
    float top = left;
    float right = -left;
    float bottom = -left;
    for (const std::size_t index : drawOrder_) {
        const Transform2D toOuter = outer * spriteTransform(index);
        const RectI& source = nodes_[index].local.sprite->source;
        const float w = static_cast<float>(source.width);
        const float h = static_cast<float>(source.height);
        for (const Vec2 corner : {Vec2{0.0f, 0.0f}, Vec2{w, 0.0f}, Vec2{w, h}, Vec2{0.0f, h}}) {
            const Vec2 p = toOuter.apply(corner);
            left = std::min(left, p.x);
            top = std::min(top, p.y);
            right = std::max(right, p.x);
            bottom = std::max(bottom, p.y);
        }
    }
    if (left > right) return std::nullopt;
    return RectF{left, top, right - left, bottom - top};
}

} // namespace schuimm::animation

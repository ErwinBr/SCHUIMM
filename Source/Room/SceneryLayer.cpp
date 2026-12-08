#include "Room/SceneryLayer.h"

#include "Core/Common/StringBuilder.h"
#include "Room/ActorInstance.h"
#include "Script/Runtime/EntityHandles.h"

#include <cmath>
#include <utility>

namespace schuimm::room {

SceneryLayer SceneryLayer::create(const SceneryLayerDefinition& definition,
                                  std::shared_ptr<const ObjectAnimationSet> animations)
{
    return SceneryLayer(definition, script::allocateEntityHandle(), std::move(animations));
}

SceneryLayer::SceneryLayer(const SceneryLayerDefinition& definition, script::ObjectRef handle,
                           std::shared_ptr<const ObjectAnimationSet> animations)
    : definition_(&definition)
    , handle_(handle)
    , position_(definition.position)
    , visible_(definition.visible)
    , pauseable_(definition.pauseable)
    , blocksPicking_(definition.blocksPicking)
    , depth_(EntityDepth::authored(definition.depth, !definition.depthLine.empty(), definition.position.y))
    , appearance_(definition.appearance)
    , lightMapEnabled_(definition.lightMapEnabled)
    , perspectiveScaling_(definition.perspectiveScale)
    , artwork_(std::move(animations))
{
}

SceneryLayer::SceneryLayer(const SceneryLayer& other)
    : definition_(other.definition_)
    , handle_(other.handle_)
    , position_(other.position_)
    , visible_(other.visible_)
    , pauseable_(other.pauseable_)
    , blocksPicking_(other.blocksPicking_)
    , depth_(other.depth_)
    , appearance_(other.appearance_)
    , lightMapEnabled_(other.lightMapEnabled_)
    , perspectiveScaling_(other.perspectiveScaling_)
    , artwork_(other.artwork_)
{
}

std::string SceneryLayer::what() const
{
    return concat("layer '", id(), "'");
}

Status SceneryLayer::setPosition(Vec2 position)
{
    const auto valid = [](float c) { return std::isfinite(c) && std::fabs(c) <= maxActorCoordinate; };
    if (!valid(position.x) || !valid(position.y)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat(what(), ": position (", position.x, ", ", position.y, ") must be finite and within ",
                                static_cast<double>(maxActorCoordinate), " pixels of the origin"));
    }
    position_ = position;
    return {};
}

std::optional<RoomSprite> SceneryLayer::sprite(const std::map<AssetPath, Extent2D>& sizes) const
{
    if (auto frame = artwork_.frameSprite(position_)) return frame;
    if (definition_->sprite) return makeStaticSceneSprite(sizes, *definition_->sprite, position_, definition_->pivot);
    return std::nullopt;
}

SceneryLayer::State SceneryLayer::captureState() const
{
    return {position_, visible_, pauseable_, blocksPicking_, depth_.state(), appearance_, artwork_.captureState(),
            lightMapEnabled_, perspectiveScaling_};
}

Status SceneryLayer::restoreState(const State& state)
{
    const auto valid = [](float c) { return std::isfinite(c) && std::fabs(c) <= maxActorCoordinate; };
    if (!valid(state.position.x) || !valid(state.position.y)) {
        return makeError(ErrorCode::InvalidData, concat(what(), ": invalid position"));
    }
    if (!EntityDepth::valid(state.depth, !depthLine().empty(), state.position.y)) {
        return makeError(ErrorCode::InvalidData, concat(what(), ": invalid depth"));
    }
    if (auto status = checkAppearance(state.appearance, appearanceCapabilities(), what()); !status) return status;
    auto artwork = artwork_.restored(state.artwork, what());
    if (!artwork) return std::unexpected(artwork.error());
    position_ = state.position;
    visible_ = state.visible;
    pauseable_ = state.pauseable;
    blocksPicking_ = state.blocksPicking;
    depth_.restore(state.depth);
    appearance_ = state.appearance;
    lightMapEnabled_ = state.lightMapEnabled;
    perspectiveScaling_ = state.perspectiveScaling;
    artwork_ = std::move(*artwork);
    return {};
}

} // namespace schuimm::room

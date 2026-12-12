#pragma once

// A live scenery layer of a room or interface (Rooms.md, "Scenery layers"): non-interactive
// artwork scripts can move, show, hide, pause and animate. It has a handle like objects and
// actors (from the same process-wide counter, never reused), but no handlers, no name, no flags
// and no interaction: picking never returns a layer, it can only stop picking behind it
// (blocksPicking).
//
// Its state is its own: changing it never changes the definition. Animation follows the same
// rules as an animated object's (ArtworkAnimation.h); a layer with a static sprite has no
// animations. Like RoomObject, assignment is deleted and a copy is a snapshot that reports
// nothing.

#include "Core/Common/Error.h"
#include "Core/Common/Geometry.h"
#include "Room/ArtworkAnimation.h"
#include "Room/EntityDepth.h"
#include "Room/RoomDrawList.h"
#include "Room/RoomResource.h"
#include "Script/Runtime/Value.h"

#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace schuimm::room {

class SceneryLayer {
public:
    [[nodiscard]] static SceneryLayer create(const SceneryLayerDefinition& definition,
                                             std::shared_ptr<const ObjectAnimationSet> animations);
    SceneryLayer(const SceneryLayer& other);
    SceneryLayer& operator=(const SceneryLayer&) = delete;
    SceneryLayer& operator=(SceneryLayer&&) = delete;

    void setPlaybackEventSink(const RoomEventSink* sink) noexcept { events_ = sink; }

    [[nodiscard]] const SceneryLayerDefinition& definition() const noexcept { return *definition_; }
    [[nodiscard]] script::ObjectRef handle() const noexcept { return handle_; }
    [[nodiscard]] const std::string& id() const noexcept { return definition_->id; }

    [[nodiscard]] Vec2 position() const noexcept { return position_; }
    // InvalidArgument (state unchanged) for non-finite coordinates or ones beyond
    // maxActorCoordinate.
    [[nodiscard]] Status setPosition(Vec2 position);
    [[nodiscard]] bool visible() const noexcept { return visible_; }
    void setVisible(bool visible) noexcept { visible_ = visible; }
    // nullopt inherits its room's or interface's pauseability (resolved by the owner).
    [[nodiscard]] std::optional<bool> pauseable() const noexcept { return pauseable_; }
    void setPauseable(bool pauseable) noexcept { pauseable_ = pauseable; }
    [[nodiscard]] bool blocksPicking() const noexcept { return blocksPicking_; }
    void setBlocksPicking(bool blocks) noexcept { blocksPicking_ = blocks; }
    // Depth (EntityDepth.h), as for objects.
    [[nodiscard]] float depth() const noexcept { return depth_.reference(!depthLine().empty(), position_.y); }
    [[nodiscard]] Status setDepth(float depth) { return depth_.set(depth, !depthLine().empty(), position_.y, what()); }
    [[nodiscard]] std::span<const Vec2> depthLine() const noexcept { return definition_->depthLine; }
    // Projection and appearance (EntityAppearance.h). The setter checks every value and the
    // capability (InvalidArgument, nothing changes); whether the owner allows a projection is the
    // caller's to check (interface entities have none).
    [[nodiscard]] const Appearance& appearance() const noexcept { return appearance_; }
    [[nodiscard]] Status setAppearance(const Appearance& appearance)
    {
        if (auto status = checkAppearance(appearance, appearanceCapabilities(), what()); !status) {
            return makeError(ErrorCode::InvalidArgument, status.error().message);
        }
        appearance_ = appearance;
        return {};
    }
    [[nodiscard]] static AppearanceCapabilities appearanceCapabilities() noexcept { return {true, true, true}; }
    // Whether the room's light map lights it (Rooms.md, "Light maps"); authored, then scripts.
    [[nodiscard]] bool lightMapEnabled() const noexcept { return lightMapEnabled_; }
    void setLightMapEnabled(bool enabled) noexcept { lightMapEnabled_ = enabled; }
    // Whether the room's scale map scales it (Rooms.md, "Perspective"); authored, then scripts.
    [[nodiscard]] bool perspectiveScaling() const noexcept { return perspectiveScaling_; }
    void setPerspectiveScaling(bool enabled) noexcept { perspectiveScaling_ = enabled; }

    // The current artwork: the animation frame, or the static sprite placed with its pivot.
    [[nodiscard]] std::optional<RoomSprite> sprite(const std::map<AssetPath, Extent2D>& sizes) const;

    // --- Animation (animated layers only; InvalidState otherwise) --------------------------------
    [[nodiscard]] bool isAnimated() const noexcept { return artwork_.isAnimated(); }
    [[nodiscard]] const ObjectAnimationSet* animations() const noexcept { return artwork_.animations(); }
    [[nodiscard]] const std::string& animation() const noexcept { return artwork_.animation(); }
    [[nodiscard]] const AnimationChannels& channels() const noexcept { return artwork_.channels(); }
    // base's playback.
    [[nodiscard]] const animation::AnimationPlayer& player() const noexcept { return channels().base().player; }
    // On `channel` (base or a declared one), like RoomObject's.
    [[nodiscard]] Status playAnimation(std::string_view name, std::string_view channel = baseChannel)
    {
        return artwork_.play(name, channel, reporter(), what());
    }
    [[nodiscard]] Status restartAnimation(std::string_view channel = baseChannel)
    {
        return artwork_.restart(channel, reporter(), what());
    }
    [[nodiscard]] Status pauseAnimation(std::string_view channel = baseChannel) { return artwork_.pause(channel, what()); }
    [[nodiscard]] Status resumeAnimation(std::string_view channel = baseChannel) { return artwork_.resume(channel, what()); }
    [[nodiscard]] Result<std::uint32_t> animationSpeed(std::string_view channel) const { return artwork_.speed(channel, what()); }
    [[nodiscard]] Status setAnimationSpeed(std::string_view channel, std::uint32_t units)
    {
        return artwork_.setSpeed(channel, units, what());
    }
    [[nodiscard]] Status stopAnimation(std::string_view channel = baseChannel)
    {
        return artwork_.stop(channel, reporter(), what());
    }
    void advanceAnimation(double seconds) noexcept { artwork_.advance(seconds, reporter()); }

    // Session snapshots (Snapshots.md).
    struct State {
        Vec2 position;
        bool visible = true;
        std::optional<bool> pauseable;
        bool blocksPicking = false;
        std::optional<float> depth; // EntityDepth::state().
        Appearance appearance;
        ArtworkAnimation::State artwork;
        bool lightMapEnabled = false;
        bool perspectiveScaling = false;
    };
    [[nodiscard]] State captureState() const;
    // Applies a captured state: checked first (nothing changes on failure), no events.
    [[nodiscard]] Status restoreState(const State& state);

private:
    SceneryLayer(const SceneryLayerDefinition& definition, script::ObjectRef handle,
                 std::shared_ptr<const ObjectAnimationSet> animations);
    [[nodiscard]] PlaybackReporter reporter() const noexcept { return {handle_, events_}; }
    [[nodiscard]] std::string what() const;

    const SceneryLayerDefinition* definition_;
    script::ObjectRef handle_;
    Vec2 position_;
    bool visible_;
    std::optional<bool> pauseable_;
    bool blocksPicking_;
    EntityDepth depth_;
    Appearance appearance_;
    bool lightMapEnabled_;
    bool perspectiveScaling_;
    ArtworkAnimation artwork_;
    const RoomEventSink* events_ = nullptr; // The owner's; null for copies.
};

} // namespace schuimm::room

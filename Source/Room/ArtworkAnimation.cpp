#include "Room/ArtworkAnimation.h"

#include "Core/Common/Assert.h"
#include "Core/Common/StringBuilder.h"

#include <utility>

namespace schuimm::room {

RoomSprite frameSprite(ActorRenderState state)
{
    return {std::move(state.image), state.source, state.destination, state.flipX, nullptr};
}

ArtworkAnimation::ArtworkAnimation(std::shared_ptr<const ObjectAnimationSet> animations)
    : animations_(std::move(animations))
{
    if (!animations_) return;
    channels_ = AnimationChannels(animations_->channels);
    // Validated when loading: the default animation exists.
    const ObjectAnimation* entry = animations_->find(animations_->defaultAnimation);
    SCHUIMM_ASSERT(entry != nullptr, "the default animation is validated when the scene is loaded");
    if (entry != nullptr) {
        (void)channels_.select(0, animations_->defaultAnimation, {entry->clip, false, entry->end},
                               AnimationChannels::Selection::Play, {});
    }
}

Status ArtworkAnimation::requireAnimated(std::string_view operation, std::string_view what) const
{
    if (animations_) return {};
    return makeError(ErrorCode::InvalidState, concat(what, " has no animations (", operation, " needs animations)"));
}

Result<std::size_t> ArtworkAnimation::channel(std::string_view channel, std::string_view what) const
{
    return channels_.require(channel, what);
}

Status ArtworkAnimation::play(std::string_view name, std::string_view channel, const PlaybackReporter& reporter,
                              std::string_view what)
{
    if (auto status = requireAnimated("playing an animation", what); !status) return status;
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    const ObjectAnimation* entry = animations_->find(name);
    if (entry == nullptr) return makeError(ErrorCode::NotFound, concat(what, " has no animation '", name, "'"));
    (void)channels_.select(*index, name, {entry->clip, false, entry->end}, AnimationChannels::Selection::Request, reporter);
    return {};
}

Status ArtworkAnimation::restart(std::string_view channel, const PlaybackReporter& reporter, std::string_view what)
{
    if (auto status = requireAnimated("restarting an animation", what); !status) return status;
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    channels_.restart(*index, reporter);
    return {};
}

Status ArtworkAnimation::pause(std::string_view channel, std::string_view what)
{
    if (auto status = requireAnimated("pausing an animation", what); !status) return status;
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    channels_.pause(*index);
    return {};
}

Result<std::uint32_t> ArtworkAnimation::speed(std::string_view channel, std::string_view what) const
{
    if (auto status = requireAnimated("reading an animation speed", what); !status) return std::unexpected(status.error());
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    return channels_.channel(*index).player.speed();
}

Status ArtworkAnimation::setSpeed(std::string_view channel, std::uint32_t units, std::string_view what)
{
    if (auto status = requireAnimated("setting an animation speed", what); !status) return status;
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    channels_.setSpeed(*index, units);
    return {};
}

Status ArtworkAnimation::resume(std::string_view channel, std::string_view what)
{
    if (auto status = requireAnimated("resuming an animation", what); !status) return status;
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    channels_.resume(*index);
    return {};
}

Status ArtworkAnimation::stop(std::string_view channel, const PlaybackReporter& reporter, std::string_view what)
{
    if (auto status = requireAnimated("stopping an animation", what); !status) return status;
    const auto index = channels_.require(channel, what);
    if (!index) return std::unexpected(index.error());
    channels_.stop(*index, reporter);
    return {};
}

std::optional<RoomSprite> ArtworkAnimation::frameSprite(Vec2 position) const
{
    const auto shown = channels_.shown();
    if (!shown) return std::nullopt;
    return room::frameSprite(makeActorRenderState(*shown->sprite, position, Vec2{1.0f, 1.0f}, false));
}

Result<ArtworkAnimation> ArtworkAnimation::restored(const State& state, std::string_view what) const
{
    if (!animations_) {
        if (state != State{AnimationChannels().captureState()}) {
            return makeError(ErrorCode::InvalidData, concat(what, ": static artwork has no animation state"));
        }
        return *this;
    }
    // An object's or layer's animation always has its clip.
    const auto resolve = [this](std::size_t, std::string_view name) -> Result<ChannelClip> {
        const ObjectAnimation* entry = animations_->find(name);
        if (entry == nullptr) return makeError(ErrorCode::InvalidData, concat("no animation '", name, "'"));
        return ChannelClip{entry->clip, false, entry->end};
    };
    auto channels = channels_.restored(state.channels, resolve);
    if (!channels) return makeError(ErrorCode::InvalidData, concat(what, ": ", channels.error().message));
    ArtworkAnimation result;
    result.animations_ = animations_;
    result.channels_ = std::move(*channels);
    return result;
}

} // namespace schuimm::room

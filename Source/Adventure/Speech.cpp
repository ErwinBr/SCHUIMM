// Speech (Speech.md): lines that entities, or nobody, say. A line is laid out once with the
// game's speech font settings and the speaker's style, placed every frame above the speaker (or
// where the script put it) inside the screen margins, drawn in screen space, and ended by its
// timer, by skip_speech(), by replacement, by its speaker going away or by its caller being
// cancelled. say() waits for its line through a completion token, like walk_to.

#include "Adventure/AdventureContext.h"
#include "Adventure/GameAudio.h"
#include "Adventure/GameFonts.h"
#include "Adventure/GameResource.h"
#include "Adventure/InterfaceScene.h"
#include "Adventure/Inventory.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Text/ColorCode.h"
#include "Core/Text/Utf8.h"
#include "GraphicsResources/TextDrawing.h"
#include "RoomGraphics/RoomRenderer.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace schuimm::adventure {

namespace {

using script::NativeContext;
using script::NativeResult;
using script::Value;
using Arguments = std::span<const Value>;

// A line stays at least this long, plus a reading allowance and its characters at the speech speed.
constexpr double minimumSpeechSeconds = 1.0;
constexpr double speechAllowanceSeconds = 0.5;
// Speech without an artwork to stand on, and its gap above artwork, in virtual-screen pixels.
constexpr float speechGap = 6.0f;

Value vec2(Vec2 v) { return Value::fromVec2(static_cast<double>(v.x), static_cast<double>(v.y)); }

} // namespace

void AdventureContext::resetSpeech(const GameResource* game)
{
    speech_.clear();
    speechOverrides_.clear();
    narrationAnchor_.reset();
    speechSpeed_ = game != nullptr ? static_cast<double>(game->speech.speed) : 20.0;
    speechAutoAdvance_ = game != nullptr ? game->speech.autoAdvance : true;
    speechTextEnabled_ = true;
    speechVoiceEnabled_ = true;
}

bool AdventureContext::persistentEntity(script::ObjectRef handle) const
{
    if (inventory_ != nullptr && inventory_->find(handle) != nullptr) return true;
    if (interfaces_ != nullptr) {
        for (const auto& scene : *interfaces_) {
            if (scene->object(handle) != nullptr) return true;
        }
    }
    return false;
}

room::SpeechStyle AdventureContext::resourceSpeechStyle(const Entity& entity) const
{
    if (entity.actor != nullptr) return entity.actor->resource().speech;
    if (entity.object != nullptr) return entity.object->definition().speech;
    if (entity.item != nullptr) return entity.item->resource->speech;
    return {};
}

std::string AdventureContext::speechFont(script::ObjectRef speaker, const room::SpeechStyle& resource) const
{
    if (const auto found = speechOverrides_.find(speaker.id); found != speechOverrides_.end() && found->second.font) {
        return *found->second.font;
    }
    if (resource.font) return *resource.font;
    if (cursorGame_ != nullptr) {
        if (cursorGame_->speech.font) return *cursorGame_->speech.font;
        if (!cursorGame_->fonts.empty()) return cursorGame_->fonts.front().id;
    }
    return {};
}

bool AdventureContext::stillTalking(const room::ActorInstance& actor, std::size_t channel, std::uint64_t mark) const
{
    // Base: a walk or any later animation request took over (even one of the talking animation
    // itself). A facing change is not a request, so the line still owns its talking animation
    // in the new facing.
    if (channel == 0) return !actor.isWalking() && actor.animationSelection() == mark;
    // Another channel: the line's playback is still the channel's, and has not been stopped. A
    // play, restart or stop by a script makes a new generation or a stopped one.
    if (channel >= actor.channels().size()) return false;
    const animation::AnimationPlayer& player = actor.channels().channel(channel).player;
    return player.playbackGeneration() == mark && player.status() != animation::PlaybackStatus::Stopped;
}

bool AdventureContext::canHandOver(const room::ActorInstance& actor, std::size_t channel, std::uint64_t mark) const
{
    // Ownership (stillTalking) also covers a finished playback, which the line still cleans up;
    // only an active one goes on into the next line. A finished one is played again by it.
    if (!stillTalking(actor, channel, mark)) return false;
    const animation::PlaybackStatus status = actor.channels().channel(channel).player.status();
    return status == animation::PlaybackStatus::Playing || status == animation::PlaybackStatus::Paused;
}

void AdventureContext::endTalking(const SpeechLine& line)
{
    // Without a room (it is being destroyed) its actors are gone with it.
    if (!line.talking || line.speaker.isNull() || room_ == nullptr) return;
    // Released once the frame's scripts have run, so the next line of a conversation can take it
    // over without restarting it (say).
    talkingReleases_.push_back({line.speaker, line.talkingChannel, *line.talking});
}

void AdventureContext::settleTalking()
{
    for (const TalkingRelease& release : std::exchange(talkingReleases_, {})) {
        room::ActorInstance* actor = room_ != nullptr ? room_->actor(release.speaker) : nullptr;
        if (actor == nullptr || !stillTalking(*actor, release.channel, release.mark)) continue;
        if (release.channel == 0) {
            // Back to idle. No other animation is restored.
            const auto& resource = actor->resource();
            (void)actor->playAnimation(resource.movement ? resource.movement->idleAnimation : resource.defaultAnimation);
        } else {
            // The channel contributes nothing again: the actor's other channels and its rest
            // pose show.
            (void)actor->stopAnimation(actor->channels().channel(release.channel).name);
        }
    }
}

void AdventureContext::playbackRetargeted(script::ObjectRef entity, bool isActor, std::size_t channel,
                                          std::uint64_t previous, std::uint64_t next)
{
    // Turning to a clip that loops differently ended the playback a line owned and went on with
    // a new one: the line owns that instead (base is owned through its selection, which turning
    // does not change).
    if (!isActor || channel == 0) return;
    for (SpeechLine& line : speech_) {
        if (line.speaker == entity && line.talking == previous && line.talkingChannel == channel) line.talking = next;
    }
    for (TalkingRelease& release : talkingReleases_) {
        if (release.speaker == entity && release.mark == previous && release.channel == channel) release.mark = next;
    }
}

void AdventureContext::endSpeech(std::size_t index, bool completed, std::string_view reason)
{
    SpeechLine line = std::move(speech_[index]);
    speech_.erase(speech_.begin() + static_cast<std::ptrdiff_t>(index));
    // Its voice and its talking animation end with it (skipped, replaced, cancelled or played out).
    if (!line.voice.isNull() && audio_ != nullptr) audio_->stop(line.voice);
    endTalking(line);
    if (completed) {
        line.token->recordCompleted();
    } else {
        line.token->recordCancelled(std::string(reason));
    }
    recorded_.push_back(std::move(line.token));
}

void AdventureContext::abandonSpeech(std::uint64_t id)
{
    const auto it = std::find_if(speech_.begin(), speech_.end(), [id](const SpeechLine& l) { return l.id == id; });
    if (it != speech_.end()) endSpeech(static_cast<std::size_t>(it - speech_.begin()), false, "cancelled");
}

void AdventureContext::endSpeechWhere(const std::function<bool(const SpeechLine&)>& predicate, bool completed,
                                      std::string_view reason)
{
    for (std::size_t i = speech_.size(); i-- > 0;) {
        if (predicate(speech_[i])) endSpeech(i, completed, reason);
    }
}

NativeResult AdventureContext::say(const NativeContext& context, const Value* speaker, std::string text,
                                   std::optional<double> duration, std::optional<std::string> voice)
{
    if (voice && (audio_ == nullptr || !audio_->contains(*voice))) {
        return NativeResult::error(concat("unknown audio '", *voice, "' (declare it in the game's \"audio\")"));
    }
    if (duration && (!std::isfinite(*duration) || *duration < 0.0)) {
        return NativeResult::error(concat("the duration must be a finite number of seconds >= 0, not ", *duration));
    }
    SpeechLine line;
    room::SpeechStyle style;
    if (speaker != nullptr) {
        auto entity = resolve(*speaker);
        if (!entity) return NativeResult::error(entity.error().message);
        style = resourceSpeechStyle(*entity);
        line.speaker = speaker->asReference();
        line.speakerValue = *speaker;
        line.pause = script::PauseContext{line.speaker.id};
    } else {
        line.pause = callerPause(context);
    }
    const SpeechSettings defaults = cursorGame_ != nullptr ? cursorGame_->speech : SpeechSettings{};
    const auto found = speechOverrides_.find(line.speaker.id);
    const SpeechOverride* override = speaker != nullptr && found != speechOverrides_.end() ? &found->second : nullptr;
    line.font = speechFont(line.speaker, style);
    line.color = override && override->color ? *override->color : style.color.value_or(defaults.color);
    line.outlineColor = override && override->outlineColor ? *override->outlineColor : style.outlineColor.value_or(defaults.outlineColor);
    line.outlineWidth = override && override->outlineWidth ? *override->outlineWidth : style.outlineWidth.value_or(defaults.outlineWidth);
    // Timing is fixed now: later changes of the speed or of advancement leave this line alone.
    line.timed = speechAutoAdvance_;
    line.remaining = duration ? *duration
                              : std::max(minimumSpeechSeconds, speechAllowanceSeconds +
                                                                   static_cast<double>(utf8::codepointCount(text)) / speechSpeed_);
    line.text = std::move(text);
    line.id = nextSpeechLine_++;
    line.token = script::CompletionToken::create();
    // Text and voice preferences are fixed when the line starts, like its timing. A line shows
    // its text unless the text is turned off and its recording is heard: without a recording,
    // with both preferences off, or when the recording cannot be heard (no audio device, no free
    // voice) the text is shown. The voice starts before anything else changes: if it cannot be
    // loaded, the say() fails and the speaker's current line goes on.
    if (voice && speechVoiceEnabled_) {
        GameAudio::Settings settings;
        settings.bus = AudioBus::Speech;
        settings.pause = line.pause;
        auto playback = audio_->play(*voice, callerOwner(context), settings);
        if (!playback) return NativeResult::error(playback.error().message);
        line.voice = *playback;
    }
    line.showText = speechTextEnabled_ || line.voice.isNull() || !audio_->isAudible(line.voice);
    // An entity says one line at a time, and there is one line without a speaker: a new line
    // replaces the old one, whose say() is cancelled.
    endSpeechWhere([&](const SpeechLine& other) { return other.speaker == line.speaker; }, false, "replaced");
    // The caller was cancelled: its line goes, and only its line.
    line.token->setAbandonHandler([this, id = line.id] { abandonSpeech(id); });
    // An actor plays its talking animation while it speaks (Speech.md, "Talking animations"):
    // on base only when it is not walking (speech never stops a walk); on a channel of its own
    // whatever base does.
    if (speaker != nullptr) {
        if (auto entity = resolve(*speaker); entity && entity->actor != nullptr && style.animation) {
            room::ActorInstance& actor = *entity->actor;
            const std::size_t channel = style.channel ? actor.channels().find(*style.channel).value_or(0) : 0;
            line.talkingChannel = channel;
            // A line of the speaker that ended in this frame hands its talking animation on, if
            // it is still the line's, the same animation, and still playing or paused:
            // consecutive lines do not restart it, and a finished one is played again below.
            const auto adopted = std::ranges::find_if(talkingReleases_, [&](const TalkingRelease& release) {
                return release.speaker == line.speaker && release.channel == channel && canHandOver(actor, channel, release.mark) &&
                       actor.channels().channel(channel).animation == *style.animation;
            });
            if (adopted != talkingReleases_.end()) {
                line.talking = adopted->mark;
                talkingReleases_.erase(adopted);
            } else if (channel == 0) {
                // The line owns the animation only if its request selected it: if the talking
                // animation was already the actor's (a designer's request), the request is a no-op.
                const std::uint64_t before = actor.animationSelection();
                if (!actor.isWalking() && actor.playAnimation(*style.animation) && actor.animationSelection() != before) {
                    line.talking = actor.animationSelection();
                }
            } else {
                // Likewise, the line owns only a playback its request started: an active playback
                // of the talking animation that a script started goes on and stays the script's.
                const animation::AnimationPlayer& player = actor.channels().channel(channel).player;
                const std::uint64_t before = player.playbackGeneration();
                if (actor.playAnimation(*style.animation, *style.channel) && player.playbackGeneration() != before) {
                    line.talking = player.playbackGeneration();
                }
            }
        }
    }
    script::CompletionRef token = line.token;
    speech_.push_back(std::move(line));
    return NativeResult::await(std::move(token), true);
}

void AdventureContext::updateSpeech(double deltaSeconds)
{
    for (std::size_t i = speech_.size(); i-- > 0;) {
        SpeechLine& line = speech_[i];
        if (!line.speaker.isNull() && !resolve(line.speakerValue)) {
            endSpeech(i, false, "the speaker is gone");
            continue;
        }
        if (!line.timed || frozen(line.pause)) continue;
        if (!line.voice.isNull()) {
            // A voiced line lasts as long as its recording (a muted bus changes nothing).
            if (audio_ == nullptr || !audio_->isActive(line.voice)) endSpeech(i, true);
            continue;
        }
        line.remaining -= deltaSeconds;
        if (line.remaining <= 0.0) endSpeech(i, true);
    }
}

std::optional<Vec2> AdventureContext::speechAnchor(const SpeechLine& line)
{
    const Extent2D screen = input_.screenSize();
    const auto toScreen = [this](const SpeechAnchor& anchor) {
        return anchor.space == SpeechSpace::Room ? roomToScreen(anchor.position) : anchor.position;
    };
    if (line.speaker.isNull()) {
        if (narrationAnchor_) return toScreen(*narrationAnchor_);
        return Vec2{static_cast<float>(screen.width) * 0.5f, static_cast<float>(screen.height) / 3.0f};
    }
    auto entity = resolve(line.speakerValue);
    if (!entity) return std::nullopt;
    const auto found = speechOverrides_.find(line.speaker.id);
    const SpeechOverride* override = found != speechOverrides_.end() ? &found->second : nullptr;
    if (override && override->anchor) return toScreen(*override->anchor);
    const room::SpeechStyle style = resourceSpeechStyle(*entity);
    // A plain flag and value (GCC -O3 misreads an optional<Vec2> here as maybe uninitialised).
    bool hasOffset = style.offset.has_value();
    Vec2 offsetValue = style.offset.value_or(Vec2{});
    if (override && override->offsetMode == SpeechOverride::Offset::Explicit) {
        hasOffset = true;
        offsetValue = override->offset;
    }
    if (override && override->offsetMode == SpeechOverride::Offset::Automatic) hasOffset = false;

    if (entity->item != nullptr) {
        // An item shown in an interface speaks there; otherwise like a line without a speaker.
        InterfaceScene* scene = nullptr;
        if (interfaces_ != nullptr) {
            for (const auto& candidate : *interfaces_) {
                if (candidate->handle() == entity->item->scene && candidate->visible()) scene = candidate.get();
            }
        }
        if (scene == nullptr) {
            SpeechLine narration;
            return speechAnchor(narration);
        }
        if (hasOffset) return scene->toScreen(entity->item->position + room::scaledBy(offsetValue, entity->item->appearance.scale));
        const RectF bounds = scene->itemScreenBounds(*entity->item);
        return Vec2{bounds.x + bounds.width * 0.5f, bounds.y - speechGap};
    }
    if (entity->scene != nullptr) { // An interface object, in its scene's screen space.
        if (hasOffset) {
            return entity->scene->toScreen(entity->object->position() + room::scaledBy(offsetValue, entity->object->appearance().scale));
        }
        if (const auto bounds = entity->scene->artworkScreenBounds(*entity->object)) {
            return Vec2{bounds->x + bounds->width * 0.5f, bounds->y - speechGap};
        }
        return entity->scene->toScreen(entity->object->position());
    }
    if (room_ == nullptr) return std::nullopt;
    // Through the speaker's own projection (parallax, zoom factor). An offset is the logical
    // speaker anchor: it is scaled like an actor but never turned or mirrored with the artwork.
    const room::SceneView view = sceneView();
    if (entity->actor != nullptr) {
        const room::ActorInstance& actor = *entity->actor;
        const Transform2D projection = room::RoomInstance::projectionOf(actor.appearance(), view);
        if (hasOffset) return projection.apply(actor.position() + room::scaledBy(offsetValue, actor.effectiveScale()));
        if (const auto bounds = room_->artworkScreenBounds(actor, view)) {
            return Vec2{bounds->x + bounds->width * 0.5f, bounds->y - speechGap};
        }
        return projection.apply(actor.position());
    }
    const room::RoomObject& object = *entity->object;
    const Transform2D projection = room::RoomInstance::projectionOf(object.appearance(), view);
    if (hasOffset) return projection.apply(object.position() + room::scaledBy(offsetValue, room_->effectiveScale(object)));
    if (const auto bounds = room_->artworkScreenBounds(object, view)) {
        return Vec2{bounds->x + bounds->width * 0.5f, bounds->y - speechGap};
    }
    return projection.apply(object.position());
}

std::optional<AdventureContext::SpeechView> AdventureContext::placeSpeech(SpeechLine& line)
{
    if (fonts_ == nullptr || !line.showText) return std::nullopt;
    GlyphMetrics* metrics = fonts_->metrics(line.font);
    if (metrics == nullptr) return std::nullopt;
    const SpeechSettings settings = cursorGame_ != nullptr ? cursorGame_->speech : SpeechSettings{};
    const Extent2D screen = input_.screenSize();
    const bool hasScreen = screen.width > 0 && screen.height > 0;
    // The width is the game's maximum, narrowed to the screen inside its margins.
    float width = settings.maxWidth;
    if (hasScreen) width = std::min(width, std::max(static_cast<float>(screen.width) - 2.0f * settings.margin, 1.0f));
    if (width != line.layoutWidth) {
        line.block = layoutTextBlock(*metrics, line.text, {width, 0.0f, HorizontalAlignment::Center, line.outlineWidth});
        line.layoutWidth = width;
    }
    const auto anchor = speechAnchor(line);
    if (!anchor) return std::nullopt;
    // The block stands centred on its anchor, then moves inside the screen margins if it fits.
    // A block taller than the screen keeps its top at the margin and overflows at the bottom.
    Vec2 topLeft{anchor->x - line.block.size.x * 0.5f, anchor->y - line.block.size.y};
    if (hasScreen) {
        const auto fit = [margin = settings.margin](float position, float size, float extent) {
            const float low = margin;
            const float high = extent - margin - size;
            if (high < low) return low;
            return std::clamp(position, low, high);
        };
        topLeft.x = fit(topLeft.x, line.block.size.x, static_cast<float>(screen.width));
        topLeft.y = fit(topLeft.y, line.block.size.y, static_cast<float>(screen.height));
    }
    if (cursorGame_ != nullptr && cursorGame_->pixelPerfect) topLeft = {std::round(topLeft.x), std::round(topLeft.y)};
    return SpeechView{line.speaker, line.text, {topLeft.x, topLeft.y, line.block.size.x, line.block.size.y}};
}

std::vector<AdventureContext::SpeechView> AdventureContext::speechViews()
{
    std::vector<SpeechView> views;
    for (SpeechLine& line : speech_) {
        if (auto view = placeSpeech(line)) views.push_back(std::move(*view));
    }
    return views;
}

void AdventureContext::drawSpeech(Renderer2D& renderer, GameFonts& fonts)
{
    if (speech_.empty()) return;
    const Transform2D saved = renderer.view();
    renderer.resetView();
    for (SpeechLine& line : speech_) {
        const auto view = placeSpeech(line);
        Font* font = view ? fonts.font(line.font, renderer) : nullptr;
        if (font == nullptr) continue;
        const TextPaint paint{room::colorFromCode(line.color), room::colorFromCode(line.outlineColor), line.outlineWidth, 0};
        drawTextBlock(renderer, *font, line.block, {view->bounds.x, view->bounds.y}, paint);
    }
    renderer.setView(saved);
}

void AdventureContext::addSpeechNatives(std::unordered_map<std::string, script::NativeImplementation>& natives)
{
    natives["say"] = [this](NativeContext& context, Arguments a) {
        // say(entity, text[, seconds | voice]), say(text[, seconds | voice]).
        const bool withSpeaker = !context.argumentTypes.empty() && context.argumentTypes[0].kind != script::ScriptType::String;
        const Value* speaker = withSpeaker ? &a[0] : nullptr;
        const std::size_t textIndex = withSpeaker ? 1 : 0;
        std::optional<double> duration;
        std::optional<std::string> voice;
        if (a.size() > textIndex + 1) {
            if (context.argumentTypes[textIndex + 1].kind == script::ScriptType::String) {
                voice = std::string(a[textIndex + 1].asString());
            } else {
                duration = a[textIndex + 1].asFloat();
            }
        }
        return say(context, speaker, std::string(a[textIndex].asString()), duration, std::move(voice));
    };
    natives["set_speech_text_enabled"] = [this](NativeContext&, Arguments a) {
        speechTextEnabled_ = a[0].asBool();
        return NativeResult::returnValue();
    };
    natives["is_speech_text_enabled"] = [this](NativeContext&, Arguments) { return NativeResult::returnValue(Value::fromBool(speechTextEnabled_)); };
    natives["set_speech_voice_enabled"] = [this](NativeContext&, Arguments a) {
        speechVoiceEnabled_ = a[0].asBool();
        return NativeResult::returnValue();
    };
    natives["is_speech_voice_enabled"] = [this](NativeContext&, Arguments) { return NativeResult::returnValue(Value::fromBool(speechVoiceEnabled_)); };
    natives["skip_speech"] = [this](NativeContext&, Arguments a) {
        if (a.empty()) {
            // The lines speaking now; lines their callers start next are not touched.
            endSpeechWhere([](const SpeechLine&) { return true; }, true, {});
            return NativeResult::returnValue();
        }
        const script::ObjectRef speaker = a[0].asReference();
        endSpeechWhere([speaker](const SpeechLine& line) { return line.speaker == speaker; }, true, {});
        return NativeResult::returnValue();
    };
    natives["is_speaking"] = [this](NativeContext&, Arguments a) {
        if (a.empty()) return NativeResult::returnValue(Value::fromBool(!speech_.empty()));
        const script::ObjectRef speaker = a[0].asReference();
        return NativeResult::returnValue(Value::fromBool(
            std::any_of(speech_.begin(), speech_.end(), [speaker](const SpeechLine& line) { return line.speaker == speaker; })));
    };
    natives["set_speech_speed"] = [this](NativeContext&, Arguments a) {
        const double speed = a[0].asFloat();
        if (!std::isfinite(speed) || speed < static_cast<double>(minSpeechSpeed) || speed > static_cast<double>(maxSpeechSpeed)) {
            return NativeResult::error(concat("the speed must be between ", minSpeechSpeed, " and ",
                                              maxSpeechSpeed, " characters per second, not ", speed));
        }
        speechSpeed_ = speed;
        return NativeResult::returnValue();
    };
    natives["get_speech_speed"] = [this](NativeContext&, Arguments) { return NativeResult::returnValue(Value::fromFloat(speechSpeed_)); };
    natives["set_speech_auto_advance"] = [this](NativeContext&, Arguments a) {
        speechAutoAdvance_ = a[0].asBool();
        return NativeResult::returnValue();
    };
    natives["get_speech_auto_advance"] = [this](NativeContext&, Arguments) {
        return NativeResult::returnValue(Value::fromBool(speechAutoAdvance_));
    };

    // Per-entity settings. The override belongs to the entity instance.
    const auto withOverride = [this](auto change) {
        return [this, change](NativeContext&, Arguments a) {
            auto entity = resolve(a[0]);
            if (!entity) return NativeResult::error(entity.error().message);
            if (auto problem = change(speechOverrides_[a[0].asReference().id], a, *entity)) return NativeResult::error(*problem);
            return NativeResult::returnValue();
        };
    };
    using Problem = std::optional<std::string>;
    natives["set_speech_color"] = withOverride([](SpeechOverride& o, Arguments a, const Entity&) -> Problem {
        const auto code = parseColorCode(a[1].asString());
        if (!code) return concat("'", a[1].asString(), "' is not a colour: write \"#RRGGBB\" or \"#RRGGBBAA\"");
        o.color = *code;
        return std::nullopt;
    });
    natives["set_speech_outline_color"] = withOverride([](SpeechOverride& o, Arguments a, const Entity&) -> Problem {
        const auto code = parseColorCode(a[1].asString());
        if (!code) return concat("'", a[1].asString(), "' is not a colour: write \"#RRGGBB\" or \"#RRGGBBAA\"");
        o.outlineColor = *code;
        return std::nullopt;
    });
    natives["set_speech_outline_width"] = withOverride([](SpeechOverride& o, Arguments a, const Entity&) -> Problem {
        const std::int64_t width = a[1].asInt();
        if (width < 0 || width > room::maxTextOutlineWidth) {
            return concat("the outline width must be between 0 and ", room::maxTextOutlineWidth, " pixels, not ", width);
        }
        o.outlineWidth = static_cast<int>(width);
        return std::nullopt;
    });
    natives["set_speech_font"] = withOverride([this](SpeechOverride& o, Arguments a, const Entity&) -> Problem {
        if (fonts_ == nullptr || fonts_->metrics(a[1].asString()) == nullptr) {
            return concat("unknown font '", a[1].asString(), "' (declare it in the game's \"fonts\")");
        }
        o.font = std::string(a[1].asString());
        return std::nullopt;
    });
    natives["set_speech_offset"] = withOverride([](SpeechOverride& o, Arguments a, const Entity&) -> Problem {
        const Vec2 offset{static_cast<float>(a[1].vec2X()), static_cast<float>(a[1].vec2Y())};
        if (!std::isfinite(offset.x) || !std::isfinite(offset.y)) return std::string("the speech offset must be finite");
        o.offsetMode = SpeechOverride::Offset::Explicit;
        o.offset = offset;
        return std::nullopt;
    });
    natives["clear_speech_offset"] = withOverride([](SpeechOverride& o, Arguments, const Entity&) -> Problem {
        o.offsetMode = SpeechOverride::Offset::Automatic; // Above the artwork, ignoring the resource's offset too.
        return std::nullopt;
    });
    natives["set_speech_position"] = withOverride([](SpeechOverride& o, Arguments a, const Entity&) -> Problem {
        const Vec2 position{static_cast<float>(a[1].vec2X()), static_cast<float>(a[1].vec2Y())};
        if (!std::isfinite(position.x) || !std::isfinite(position.y)) return std::string("the speech position must be finite");
        o.anchor = SpeechAnchor{position, static_cast<SpeechSpace>(a[2].enumOrdinal())};
        return std::nullopt;
    });
    natives["clear_speech_position"] = withOverride([](SpeechOverride& o, Arguments, const Entity&) -> Problem {
        o.anchor.reset();
        return std::nullopt;
    });
    natives["set_narration_position"] = [this](NativeContext&, Arguments a) {
        const Vec2 position{static_cast<float>(a[0].vec2X()), static_cast<float>(a[0].vec2Y())};
        if (!std::isfinite(position.x) || !std::isfinite(position.y)) {
            return NativeResult::error("the position must be finite");
        }
        narrationAnchor_ = SpeechAnchor{position, static_cast<SpeechSpace>(a[1].enumOrdinal())};
        return NativeResult::returnValue();
    };
    natives["clear_narration_position"] = [this](NativeContext&, Arguments) {
        narrationAnchor_.reset();
        return NativeResult::returnValue();
    };

    // Getters: the effective setting (the override, the resource, the game).
    const auto withStyle = [this](auto read) {
        return [this, read](NativeContext&, Arguments a) {
            auto entity = resolve(a[0]);
            if (!entity) return NativeResult::error(entity.error().message);
            const auto found = speechOverrides_.find(a[0].asReference().id);
            const SpeechOverride none;
            const SpeechOverride& override = found != speechOverrides_.end() ? found->second : none;
            const SpeechSettings defaults = cursorGame_ != nullptr ? cursorGame_->speech : SpeechSettings{};
            return NativeResult::returnValue(read(override, resourceSpeechStyle(*entity), defaults, a[0].asReference()));
        };
    };
    natives["get_speech_color"] = withStyle([](const SpeechOverride& o, const room::SpeechStyle& s, const SpeechSettings& d, script::ObjectRef) {
        return Value::fromString(formatColorCode(o.color.value_or(s.color.value_or(d.color))));
    });
    natives["get_speech_outline_color"] = withStyle([](const SpeechOverride& o, const room::SpeechStyle& s, const SpeechSettings& d, script::ObjectRef) {
        return Value::fromString(formatColorCode(o.outlineColor.value_or(s.outlineColor.value_or(d.outlineColor))));
    });
    natives["get_speech_outline_width"] = withStyle([](const SpeechOverride& o, const room::SpeechStyle& s, const SpeechSettings& d, script::ObjectRef) {
        return Value::fromInt(o.outlineWidth.value_or(s.outlineWidth.value_or(d.outlineWidth)));
    });
    natives["get_speech_font"] = withStyle([this](const SpeechOverride&, const room::SpeechStyle& s, const SpeechSettings&, script::ObjectRef speaker) {
        return Value::fromString(speechFont(speaker, s));
    });
    natives["get_speech_offset"] = withStyle([](const SpeechOverride& o, const room::SpeechStyle& s, const SpeechSettings&, script::ObjectRef) {
        if (o.offsetMode == SpeechOverride::Offset::Explicit) return vec2(o.offset);
        if (o.offsetMode == SpeechOverride::Offset::Automatic) return vec2({});
        return vec2(s.offset.value_or(Vec2{}));
    });
    natives["has_speech_offset"] = withStyle([](const SpeechOverride& o, const room::SpeechStyle& s, const SpeechSettings&, script::ObjectRef) {
        return Value::fromBool(o.offsetMode == SpeechOverride::Offset::Explicit ||
                               (o.offsetMode == SpeechOverride::Offset::FromResource && s.offset.has_value()));
    });
}

} // namespace schuimm::adventure

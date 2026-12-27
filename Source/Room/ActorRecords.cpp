#include "Room/ActorRecords.h"

#include "Resource/ResourceName.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/CompiledResource.h"
#include "Resource/RecordIO.h"
#include "Room/SceneFields.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace schuimm {

// A named animation resource: a placeholder path until the record's path is read.
template <>
struct RecordBlank<room::ActorAnimationResource> {
    static room::ActorAnimationResource make() { return {RecordBlank<AssetPath>::make(), nullptr}; }
};

} // namespace schuimm

namespace schuimm::room {

namespace {

constexpr CompiledFormat actorFormat{{'S', 'C', 'A', 'C'}, compiledActorFormatMajor, compiledActorFormatMinor,
                                     maxCompiledActorBytes, "compiled actor"};

constexpr std::size_t animationEndCount = 2;

template <class Io, class M>
Status mappingFields(Io& io, M& mapping)
{
    SCHUIMM_RECORD_TRY(io.text("resource", mapping.resource));
    SCHUIMM_RECORD_TRY(io.text("clip", mapping.clipName));
    return io.boolean("flip_x", mapping.flipX);
}

template <class Io, class A>
Status actorAnimationFields(Io& io, A& animation)
{
    const auto mapping = [](auto& io2, auto& m) -> Status { return mappingFields(io2, m); };
    SCHUIMM_RECORD_TRY(io.enumeration("on_finish", animation.end, animationEndCount));
    SCHUIMM_RECORD_TRY(io.boolean("preserve_phase", animation.preservePhase));
    for (const Facing facing : allFacings) {
        SCHUIMM_RECORD_TRY(io.optional(facingName(facing), animation.directions[facingIndex(facing)], mapping));
    }
    SCHUIMM_RECORD_TRY(io.optional("any", animation.any, mapping));
    return io.optional("fallback", animation.fallback,
                       [](auto& io2, auto& facing) -> Status { return io2.enumeration({}, facing, facingCount); });
}

template <class Io, class M>
Status movementFields(Io& io, M& movement)
{
    SCHUIMM_RECORD_TRY(io.number("speed", movement.speed, minWalkSpeed, maxWalkSpeed));
    SCHUIMM_RECORD_TRY(io.identifier("walk_animation", movement.walkAnimation));
    SCHUIMM_RECORD_TRY(io.identifier("idle_animation", movement.idleAnimation));
    return io.boolean("perspective_speed", movement.perspectiveSpeed);
}

template <class Io, class R>
Status actorFields(Io& io, R& actor)
{
    SCHUIMM_RECORD_TRY(io.identifier("id", actor.id));
    SCHUIMM_RECORD_TRY(io.optional("name", actor.displayName));
    SCHUIMM_RECORD_TRY(io.optional("script", actor.script));
    SCHUIMM_RECORD_TRY(io.map("animation_resources", actor.animationResources, maxActorEntries,
                              [](auto& io2, auto& resource) -> Status { return io2.path({}, resource.path); }));
    std::optional<AssetPath> rig;
    if constexpr (!Io::reading) {
        if (actor.rig) rig = actor.rig->path;
    }
    SCHUIMM_RECORD_TRY(io.optional("rig", rig));
    if constexpr (Io::reading) {
        if (rig) actor.rig = ActorRig{std::move(*rig), nullptr, {}};
    }
    SCHUIMM_RECORD_TRY(io.map("animations", actor.animations, maxActorEntries,
                              [](auto& io2, auto& animation) -> Status { return actorAnimationFields(io2, animation); }));
    SCHUIMM_RECORD_TRY(io.identifier("default_animation", actor.defaultAnimation));
    SCHUIMM_RECORD_TRY(io.list("channels", actor.channels, maxAnimationChannels));
    SCHUIMM_RECORD_TRY(io.enumeration("default_facing", actor.defaultFacing, facingCount));
    SCHUIMM_RECORD_TRY(io.point("default_scale", actor.defaultScale));
    SCHUIMM_RECORD_TRY(io.boolean("perspective_scale", actor.perspectiveScale));
    SCHUIMM_RECORD_TRY(io.boolean("light_map_enabled", actor.lightMapEnabled));
    SCHUIMM_RECORD_TRY(io.optional("movement", actor.movement, [](auto& io2, auto& m) -> Status { return movementFields(io2, m); }));
    SCHUIMM_RECORD_TRY(io.boolean("interactive", actor.interactive));
    SCHUIMM_RECORD_TRY(io.boolean("pauseable", actor.pauseable));
    SCHUIMM_RECORD_TRY(io.optional("hit_area", actor.hitArea, [](auto& io2, auto& a) -> Status { return codec::hitAreaFields(io2, a); }));
    SCHUIMM_RECORD_TRY(io.group("interaction", [&](auto& io2) -> Status {
        for (const Facing facing : allFacings) {
            SCHUIMM_RECORD_TRY(io2.group(facingName(facing), [&](auto& io3) -> Status {
                return codec::interactionFields(io3, actor.interaction[facingIndex(facing)]);
            }));
        }
        return {};
    }));
    return io.group("speech", [&](auto& io2) -> Status { return codec::speechFields(io2, actor.speech); });
}

// The rules across fields the runtime relies on (what the JSON loader checked while reading).
Status checkActor(const RecordReader& reader, const ActorResource& actor)
{
    const auto fail = [&reader](std::string_view field, std::string_view reason) { return reader.fail(field, reason); };
    if (actor.script && actor.script->extension() != ".sch") return fail("script", "must name a script source (.sch)");
    if (actor.rig) {
        if (!actor.animationResources.empty()) {
            return fail("rig", "an actor has either animation_resources (sprite animations) or a rig, not both");
        }
        if (!hasResourceSuffix(actor.rig->path.view(), ".rig.json")) return fail("rig", "must name a rig (*.rig.json)");
    } else if (actor.animationResources.empty()) {
        return fail("animation_resources", "an actor needs at least one animation resource");
    }
    for (const auto& [name, resource] : actor.animationResources) {
        if (!hasResourceSuffix(resource.path.view(), ".anim.json"))
            return fail(concat("animation_resources.", name), "expected a file ending in .anim.json");
    }
    if (actor.animations.empty()) return fail("animations", "an actor needs at least one animation");
    for (const auto& [name, animation] : actor.animations) {
        const std::string path = concat("animations.", name);
        const auto mapping = [&](const ActorClipMapping& m, std::string_view facing) -> Status {
            const std::string at = concat(path, ".", facing);
            if (actor.rig) {
                if (!m.resource.empty()) return fail(concat(at, ".resource"), "a rigged actor's mapping names no resource");
                auto clip = AssetPath::parse(m.clipName);
                if (!clip || !hasResourceSuffix(clip->view(), ".clip.json")) {
                    return fail(concat(at, ".clip"), "must name a keyframe clip (*.clip.json)");
                }
            } else if (!actor.animationResources.contains(m.resource)) {
                return fail(concat(at, ".resource"), concat("no animation resource '", m.resource, "' in animation_resources"));
            }
            return {};
        };
        bool anyDirection = false;
        for (const Facing facing : allFacings) {
            if (const auto& m = animation.directions[facingIndex(facing)]) {
                anyDirection = true;
                SCHUIMM_RECORD_TRY(mapping(*m, facingName(facing)));
            }
        }
        if (animation.any) {
            if (anyDirection || animation.fallback) return fail(path, "an animation with \"any\" has no facing mappings");
            SCHUIMM_RECORD_TRY(mapping(*animation.any, "any"));
        } else if (!anyDirection) {
            return fail(path, "an animation needs a clip for at least one facing, or \"any\"");
        }
        if (animation.fallback && !animation.directions[facingIndex(*animation.fallback)]) {
            return fail(concat(path, ".fallback"), concat("facing '", facingName(*animation.fallback), "' has no clip in this animation"));
        }
    }
    if (auto status = checkChannelNames(actor.channels); !status) return fail("channels", status.error().message);
    if (!actor.hasAnimation(actor.defaultAnimation)) {
        return fail("default_animation", concat("no animation '", actor.defaultAnimation, "'"));
    }
    if (auto status = checkScale(actor.defaultScale); !status) return fail("default_scale", status.error().message);
    if (actor.movement) {
        if (!actor.hasAnimation(actor.movement->walkAnimation)) {
            return fail("movement.walk_animation", concat("no animation '", actor.movement->walkAnimation, "'"));
        }
        if (!actor.hasAnimation(actor.movement->idleAnimation)) {
            return fail("movement.idle_animation", concat("no animation '", actor.movement->idleAnimation, "'"));
        }
    }
    if (actor.speech.animation && !actor.hasAnimation(*actor.speech.animation)) {
        return fail("speech.animation", concat("no animation '", *actor.speech.animation, "'"));
    }
    if (actor.speech.channel && *actor.speech.channel != baseChannel &&
        std::ranges::find(actor.channels, *actor.speech.channel) == actor.channels.end()) {
        return fail("speech.channel", concat("no animation channel '", *actor.speech.channel, "'"));
    }
    return {};
}

// Loads what the record names, as the JSON loader does while reading: the animation resources
// and their clips, or the rig and every keyframe clip bound to it once.
Status resolveActor(ActorResource& actor, std::string_view source, const AnimationResolver& animations,
                    const RigResolvers& rigs)
{
    const auto referenceError = [source](const Error& error, std::string_view field) {
        return makeError(error.code, concat(source, ": ", field, ": ", error.message));
    };
    for (auto& [name, resource] : actor.animationResources) {
        auto loaded = animations(resource.path);
        if (!loaded) return referenceError(loaded.error(), concat("animation_resources.", name));
        resource.resource = std::move(*loaded);
    }
    std::map<AssetPath, std::shared_ptr<const animation::BoundClip>> bound;
    if (actor.rig) {
        if (!rigs.rigs || !rigs.clips) {
            return makeError(ErrorCode::InvalidData, concat(source, ": rig: rigs cannot be loaded here"));
        }
        auto rig = rigs.rigs(actor.rig->path);
        if (!rig) return referenceError(rig.error(), "rig");
        actor.rig->rig = std::move(*rig);
    }
    const auto resolve = [&](ActorClipMapping& mapping, const std::string& field) -> Status {
        if (actor.rig) {
            const AssetPath clipPath = AssetPath::parse(mapping.clipName).value(); // checkActor parsed it.
            if (const auto existing = bound.find(clipPath); existing != bound.end()) {
                mapping.clip = animation::AnimationClipRef::keyframes(existing->second);
                return {};
            }
            auto clip = rigs.clips(clipPath);
            if (!clip) return referenceError(clip.error(), concat(field, ".clip"));
            auto fitted = animation::bindClip(*actor.rig->rig, std::move(*clip), actor.rig->path.view(), clipPath.view());
            if (!fitted) return referenceError(fitted.error(), concat(field, ".clip"));
            auto shared = std::make_shared<const animation::BoundClip>(std::move(*fitted));
            bound.emplace(clipPath, shared);
            mapping.clip = animation::AnimationClipRef::keyframes(std::move(shared));
            return {};
        }
        const ActorAnimationResource& resource = actor.animationResources.find(mapping.resource)->second;
        auto clip = animation::AnimationClipRef::find(resource.resource, mapping.clipName);
        if (!clip) {
            return makeError(ErrorCode::InvalidData, concat(source, ": ", field, ".clip: animation resource '", resource.path.view(),
                                                            "' has no clip '", mapping.clipName, "'"));
        }
        mapping.clip = std::move(*clip);
        return {};
    };
    for (auto& [name, animation] : actor.animations) {
        for (const Facing facing : allFacings) {
            if (auto& mapping = animation.directions[facingIndex(facing)]) {
                SCHUIMM_RECORD_TRY(resolve(*mapping, concat("animations.", name, ".", facingName(facing))));
            }
        }
        if (animation.any) SCHUIMM_RECORD_TRY(resolve(*animation.any, concat("animations.", name, ".any")));
    }
    if (actor.rig) actor.rig->clips = std::move(bound);
    if (auto resolved = actor.resolve(actor.defaultAnimation, actor.defaultFacing); !resolved) {
        return makeError(ErrorCode::InvalidData,
                         concat(source, ": default_facing: the default animation does not resolve: ", resolved.error().message));
    }
    return {};
}

} // namespace

std::vector<std::byte> encodeActorRecord(const ActorResource& actor)
{
    ByteWriter out;
    beginCompiledResource(out, actorFormat);
    RecordWriter writer(out);
    [[maybe_unused]] const Status status = actorFields(writer, actor);
    return finishCompiledResource(std::move(out));
}

Result<ActorResource> decodeActorRecord(std::span<const std::byte> data, std::string_view sourceName,
                                        const AnimationResolver& animations, const RigResolvers& rigs)
{
    auto body = openCompiledResource(data, actorFormat, sourceName);
    if (!body) return std::unexpected(body.error());
    RecordReader reader(*body, compiledResourceHeaderSize, sourceName, actorFormat.what);
    ActorResource actor;
    SCHUIMM_RECORD_TRY(actorFields(reader, actor));
    SCHUIMM_RECORD_TRY(reader.finish());
    SCHUIMM_RECORD_TRY(checkActor(reader, actor));
    SCHUIMM_RECORD_TRY(resolveActor(actor, sourceName, animations, rigs));
    return actor;
}

Result<AssetPath> compiledActorPath(const AssetPath& actor)
{
    return compiledResourcePath(actor, ".actor.json", ".actorb", "an actor resource");
}

} // namespace schuimm::room

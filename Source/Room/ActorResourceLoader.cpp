#include "Room/ActorResourceLoader.h"
#include "Resource/ResourceName.h"
#include "Room/AppearanceLoader.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/Json/JsonDecoder.h"
#include "Room/AnimationEnd.h"
#include "Room/AnimationEndLoader.h"
#include "Room/HitAreaLoader.h"
#include "Room/InteractionPointLoader.h"
#include "Room/SpeechStyleLoader.h"

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>

namespace schuimm::room {

namespace {

using json::element;
using json::Json;
using json::member;

constexpr std::uint64_t maxActorFileBytes = 16u << 20;

class Decoder : public json::Decoder {
public:
    Decoder(std::string_view source, const AnimationResolver& animations, const RigResolvers& rigs)
        : json::Decoder(source)
        , animations_(animations)
        , rigs_(rigs)
    {
    }

    Result<ActorResource> decodeRoot(const Json& root) const
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "actor resource", 1, actorResourceVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "id", "name", "script", "animation_resources", "rig", "animations",
                                              "default_animation", "channels", "default_facing", "default_scale",
                                              "perspective_scale", "light_map_enabled", "movement", "interactive", "hit_area", "interaction",
                                              "speech", "pauseable"}));
        ActorResource actor;
        const Json* value = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "id", value));
        SCHUIMM_JSON_TRY(readIdentifier(*value, "id", actor.id));

        if (const Json* name = optional(root, "name")) {
            SCHUIMM_JSON_TRY(readString(*name, "name", actor.displayName.emplace()));
        }
        if (const Json* script = optional(root, "script")) {
            SCHUIMM_JSON_TRY(readAssetPath(*script, "script", actor.script));
            if (actor.script->extension() != ".sch") {
                return fail("script", concat("must name a script source (.sch), found '", actor.script->view(), "'"));
            }
        }

        // Traditional artwork (animation resources) or a rig, never both.
        const Json* rig = optional(root, "rig");
        const Json* resources = optional(root, "animation_resources");
        if (rig != nullptr && resources != nullptr) {
            return fail("rig", "an actor has either animation_resources (sprite animations) or a rig, not both");
        }
        if (rig != nullptr) {
            SCHUIMM_JSON_TRY(readRig(*rig, "rig", actor));
        } else {
            SCHUIMM_JSON_TRY(required(root, "", "animation_resources", value));
            SCHUIMM_JSON_TRY(readAnimationResources(*value, "animation_resources", actor));
        }
        SCHUIMM_JSON_TRY(required(root, "", "animations", value));
        SCHUIMM_JSON_TRY(readAnimations(*value, "animations", actor));
        if (actor.rig) actor.rig->clips = boundClips_;

        if (const Json* channels = optional(root, "channels")) {
            SCHUIMM_JSON_TRY(readChannels(*this, *channels, "channels", actor.channels));
        }
        SCHUIMM_JSON_TRY(required(root, "", "default_animation", value));
        SCHUIMM_JSON_TRY(readIdentifier(*value, "default_animation", actor.defaultAnimation));
        if (!actor.hasAnimation(actor.defaultAnimation)) {
            return fail("default_animation", concat("no animation '", actor.defaultAnimation, "'"));
        }
        SCHUIMM_JSON_TRY(required(root, "", "default_facing", value));
        SCHUIMM_JSON_TRY(readFacing(*value, "default_facing", actor.defaultFacing));
        if (const Json* scale = optional(root, "default_scale")) {
            SCHUIMM_JSON_TRY(readManualScale(*this, *scale, "default_scale", actor.defaultScale));
        }
        if (const Json* perspective = optional(root, "perspective_scale")) {
            SCHUIMM_JSON_TRY(readBool(*perspective, "perspective_scale", actor.perspectiveScale));
        }
        if (const Json* light = optional(root, "light_map_enabled")) {
            SCHUIMM_JSON_TRY(readBool(*light, "light_map_enabled", actor.lightMapEnabled));
        }
        if (const Json* interactive = optional(root, "interactive")) {
            SCHUIMM_JSON_TRY(readBool(*interactive, "interactive", actor.interactive));
        }
        if (const Json* pauseable = optional(root, "pauseable")) {
            SCHUIMM_JSON_TRY(readBool(*pauseable, "pauseable", actor.pauseable));
        }
        if (const Json* area = optional(root, "hit_area")) {
            SCHUIMM_JSON_TRY(readHitArea(*this, *area, "hit_area", actor.hitArea));
        }
        if (const Json* interaction = optional(root, "interaction")) {
            SCHUIMM_JSON_TRY(readJsonObject(*interaction, "interaction"));
            for (const auto& entry : interaction->items()) {
                const auto facing = parseFacing(entry.key());
                const auto path = member("interaction", entry.key());
                if (!facing) return fail(path, concat("unknown facing '", entry.key(), "'"));
                SCHUIMM_JSON_TRY(readInteractionPoint(*this, entry.value(), path, actor.interaction[facingIndex(*facing)]));
            }
        }
        if (const Json* movement = optional(root, "movement")) {
            ActorMovementConfig config;
            SCHUIMM_JSON_TRY(readMovement(*movement, "movement", actor, config));
            actor.movement = std::move(config);
        }
        if (const Json* speech = optional(root, "speech")) {
            SCHUIMM_JSON_TRY(readSpeechStyle(*this, *speech, "speech", true, actor.speech));
            if (actor.speech.animation && !actor.hasAnimation(*actor.speech.animation)) {
                return fail("speech.animation", concat("no animation '", *actor.speech.animation, "'"));
            }
            if (actor.speech.channel && *actor.speech.channel != baseChannel &&
                std::ranges::find(actor.channels, *actor.speech.channel) == actor.channels.end()) {
                return fail("speech.channel", concat("no animation channel '", *actor.speech.channel,
                                                     "' (declare it in \"channels\", or use \"base\")"));
            }
        }
        if (auto resolved = actor.resolve(actor.defaultAnimation, actor.defaultFacing); !resolved) {
            return fail("default_facing", concat("the default animation does not resolve: ", resolved.error().message));
        }
        return actor;
    }

    Status readFacing(const Json& value, std::string_view path, Facing& out) const
    {
        std::string name;
        SCHUIMM_JSON_TRY(readString(value, path, name));
        const auto facing = parseFacing(name);
        if (!facing) {
            return fail(path, concat("unknown facing '", name,
                                     "' (north, north_east, east, south_east, south, south_west, west, north_west)"));
        }
        out = *facing;
        return {};
    }

private:
    Status readMovement(const Json& value, const std::string& path, const ActorResource& actor,
                        ActorMovementConfig& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"speed", "walk_animation", "idle_animation", "perspective_speed"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "speed", field));
        SCHUIMM_JSON_TRY(readFloatInRange(*field, member(path, "speed"), minWalkSpeed, maxWalkSpeed, out.speed));
        const auto readAnimationName = [&](const char* key, std::string& name) -> Status {
            const Json* animation = nullptr;
            SCHUIMM_JSON_TRY(required(value, path, key, animation));
            SCHUIMM_JSON_TRY(readIdentifier(*animation, member(path, key), name));
            if (!actor.hasAnimation(name)) return fail(member(path, key), concat("no animation '", name, "'"));
            return {};
        };
        SCHUIMM_JSON_TRY(readAnimationName("walk_animation", out.walkAnimation));
        SCHUIMM_JSON_TRY(readAnimationName("idle_animation", out.idleAnimation));
        if (const Json* perspective = optional(value, "perspective_speed")) {
            SCHUIMM_JSON_TRY(readBool(*perspective, member(path, "perspective_speed"), out.perspectiveSpeed));
        }
        return {};
    }

    Status readAnimationResources(const Json& value, const std::string& path, ActorResource& actor) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(readCount(value, path, maxActorEntries, "animation resources"));
        if (value.empty()) return fail(path, "an actor needs at least one animation resource");
        for (const auto& item : value.items()) {
            const std::string itemPath = member(path, item.key());
            SCHUIMM_JSON_TRY(checkName(item.key(), itemPath, "animation resource"));
            std::optional<AssetPath> asset;
            SCHUIMM_JSON_TRY(readAssetPath(item.value(), itemPath, asset));
            if (!hasResourceSuffix(asset->view(), ".anim.json"))
                return fail(itemPath, "expected a file ending in .anim.json");
            auto resource = animations_(*asset);
            if (!resource) {
                return makeError(resource.error().code, concat(source(), ": ", itemPath, ": ", resource.error().message));
            }
            actor.animationResources.emplace(item.key(), ActorAnimationResource{std::move(*asset), std::move(*resource)});
        }
        return {};
    }

    Status readRig(const Json& value, const std::string& path, ActorResource& actor) const
    {
        std::optional<AssetPath> asset;
        SCHUIMM_JSON_TRY(readAssetPath(value, path, asset));
        if (!hasResourceSuffix(asset->view(), ".rig.json")) {
            return fail(path, concat("must name a rig (*.rig.json), found '", asset->view(), "'"));
        }
        if (!rigs_.rigs || !rigs_.clips) return fail(path, "rigs cannot be loaded here");
        auto rig = rigs_.rigs(*asset);
        if (!rig) return makeError(rig.error().code, concat(source(), ": ", path, ": ", rig.error().message));
        actor.rig = ActorRig{std::move(*asset), std::move(*rig), {}};
        return {};
    }

    // A rigged actor's clip file, bound to its rig once however many mappings name it.
    Status readRigClip(const Json& value, const std::string& path, const ActorRig& rig, ActorClipMapping& out) const
    {
        std::optional<AssetPath> asset;
        SCHUIMM_JSON_TRY(readAssetPath(value, path, asset));
        if (!hasResourceSuffix(asset->view(), ".clip.json")) {
            return fail(path, concat("must name a keyframe clip (*.clip.json), found '", asset->view(), "'"));
        }
        out.clipName = std::string(asset->view());
        if (const auto bound = boundClips_.find(*asset); bound != boundClips_.end()) {
            out.clip = animation::AnimationClipRef::keyframes(bound->second);
            return {};
        }
        auto clip = rigs_.clips(*asset);
        if (!clip) return makeError(clip.error().code, concat(source(), ": ", path, ": ", clip.error().message));
        auto bound = animation::bindClip(*rig.rig, std::move(*clip), rig.path.view(), asset->view());
        if (!bound) return makeError(bound.error().code, concat(source(), ": ", path, ": ", bound.error().message));
        auto shared = std::make_shared<const animation::BoundClip>(std::move(*bound));
        boundClips_.emplace(*asset, shared);
        out.clip = animation::AnimationClipRef::keyframes(std::move(shared));
        return {};
    }

    Status readAnimations(const Json& value, const std::string& path, ActorResource& actor) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(readCount(value, path, maxActorEntries, "animations"));
        if (value.empty()) return fail(path, "an actor needs at least one animation");
        for (const auto& item : value.items()) {
            const std::string animationPath = member(path, item.key());
            SCHUIMM_JSON_TRY(checkName(item.key(), animationPath, "animation"));
            ActorAnimation animation;
            SCHUIMM_JSON_TRY(readAnimation(item.value(), animationPath, actor, animation));
            actor.animations.emplace(item.key(), std::move(animation));
        }
        return {};
    }

    Status readAnimation(const Json& value, const std::string& path, const ActorResource& actor,
                         ActorAnimation& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        if (const Json* end = optional(value, "on_finish")) {
            SCHUIMM_JSON_TRY(readAnimationEnd(*this, *end, member(path, "on_finish"), out.end));
        }
        if (const Json* phase = optional(value, "preserve_phase")) {
            SCHUIMM_JSON_TRY(readBool(*phase, member(path, "preserve_phase"), out.preservePhase));
        }
        if (const Json* any = optional(value, "any")) {
            for (const auto& item : value.items()) {
                if (item.key() != "any" && item.key() != "on_finish" && item.key() != "preserve_phase") {
                    return fail(member(path, item.key()), "not allowed in an animation that uses \"any\"");
                }
            }
            ActorClipMapping mapping;
            SCHUIMM_JSON_TRY(readMapping(*any, member(path, "any"), actor, mapping));
            out.any = std::move(mapping);
            return {};
        }
        for (const auto& item : value.items()) {
            if (item.key() == "fallback" || item.key() == "any" || item.key() == "on_finish" ||
                item.key() == "preserve_phase") {
                continue;
            } // "any" here is null: omitted.
            const std::string itemPath = member(path, item.key());
            const auto facing = parseFacing(item.key());
            if (!facing) {
                return fail(itemPath, "unknown property (expected a facing name, \"any\" or \"fallback\")");
            }
            if (item.value().is_null()) continue; // Optional properties may be null.
            ActorClipMapping mapping;
            SCHUIMM_JSON_TRY(readMapping(item.value(), itemPath, actor, mapping));
            out.directions[facingIndex(*facing)] = std::move(mapping);
        }
        bool anyDirection = false;
        for (const auto& direction : out.directions) anyDirection = anyDirection || direction.has_value();
        if (!anyDirection) {
            return fail(path, "an animation needs a clip for at least one facing, or \"any\"");
        }
        if (const Json* fallback = optional(value, "fallback")) {
            const std::string fallbackPath = member(path, "fallback");
            Facing facing = Facing::South;
            SCHUIMM_JSON_TRY(readFacing(*fallback, fallbackPath, facing));
            if (!out.directions[facingIndex(facing)]) {
                return fail(fallbackPath, concat("facing '", facingName(facing), "' has no clip in this animation"));
            }
            out.fallback = facing;
        }
        return {};
    }

    Status readMapping(const Json& value, const std::string& path, const ActorResource& actor,
                       ActorClipMapping& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        const Json* field = nullptr;
        if (actor.rig) {
            SCHUIMM_JSON_TRY(onlyKnown(value, path, {"clip", "flip_x"}));
            SCHUIMM_JSON_TRY(required(value, path, "clip", field));
            SCHUIMM_JSON_TRY(readRigClip(*field, member(path, "clip"), *actor.rig, out));
            if (const Json* flip = optional(value, "flip_x")) {
                SCHUIMM_JSON_TRY(readBool(*flip, member(path, "flip_x"), out.flipX));
            }
            return {};
        }
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"resource", "clip", "flip_x"}));
        SCHUIMM_JSON_TRY(required(value, path, "resource", field));
        const std::string resourcePath = member(path, "resource");
        SCHUIMM_JSON_TRY(readString(*field, resourcePath, out.resource));
        const auto resource = actor.animationResources.find(out.resource);
        if (resource == actor.animationResources.end()) {
            return fail(resourcePath, concat("no animation resource '", out.resource, "' in animation_resources"));
        }
        SCHUIMM_JSON_TRY(required(value, path, "clip", field));
        const std::string clipPath = member(path, "clip");
        SCHUIMM_JSON_TRY(readString(*field, clipPath, out.clipName));
        auto clip = animation::AnimationClipRef::find(resource->second.resource, out.clipName);
        if (!clip) {
            return fail(clipPath, concat("animation resource '", resource->second.path.view(), "' has no clip '",
                                         out.clipName, "'"));
        }
        out.clip = std::move(*clip);
        if (const Json* flip = optional(value, "flip_x")) {
            SCHUIMM_JSON_TRY(readBool(*flip, member(path, "flip_x"), out.flipX));
        }
        return {};
    }

    Status checkName(const std::string& name, const std::string& path, std::string_view what) const
    {
        if (!json::isValidIdentifier(name)) {
            return fail(path, concat("invalid ", what, " name '", name,
                                     "' (letters, digits and '_' only, not starting with a digit)"));
        }
        return {};
    }

    const AnimationResolver& animations_;
    const RigResolvers& rigs_;
    mutable std::map<AssetPath, std::shared_ptr<const animation::BoundClip>> boundClips_;
};

} // namespace

Result<ActorResource> decodeActorResource(std::span<const std::byte> data, std::string_view sourceName,
                                          const AnimationResolver& animations, const RigResolvers& rigs)
{
    if (!hasResourceSuffix(sourceName, ".actor.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .actor.json filename");
    const Decoder decoder(sourceName, animations, rigs);
    return json::decodeDocument<ActorResource>(decoder, data,
                                               [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Status checkAssetExists(const AssetLocator& locator, const AssetPath& asset, std::string_view sourceName,
                        std::string_view path)
{
    const std::string prefix = sourceName.empty() ? std::string() : concat(sourceName, ": ", path, ": ");
    auto info = locator.info(asset);
    if (!info) return makeError(info.error().code, concat(prefix, info.error().message));
    if (info->type != fs::FileType::Regular) {
        return makeError(ErrorCode::NotFound, concat(prefix, "asset '", asset.view(), "' is not a regular file"));
    }
    return {};
}

Result<ActorResource> loadActorResource(const AssetLocator& locator, const AssetPath& asset,
                                        const AnimationResolver& animations, const RigResolvers& rigs)
{
    auto bytes = locator.readBytes(asset, maxActorFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    return decodeActorResource(*bytes, asset.view(), animations, rigs);
}

} // namespace schuimm::room

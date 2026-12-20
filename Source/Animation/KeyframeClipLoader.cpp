#include "Animation/KeyframeClipLoader.h"

#include "Resource/ResourceName.h"
#include "Animation/AnimationResource.h"
#include "Animation/ClipEventDecoder.h"
#include "Animation/NodeValueDecoder.h"
#include "Animation/SpriteReferenceDecoder.h"
#include "Core/Common/StringBuilder.h"
#include "Resource/Json/JsonDecoder.h"

#include <map>
#include <set>
#include <string>
#include <tuple>
#include <utility>

namespace schuimm::animation {

namespace {

using json::element;
using json::Json;
using json::member;

constexpr std::uint64_t maxClipFileBytes = 16u << 20;

std::optional<Interpolation> parseInterpolation(std::string_view name) noexcept
{
    for (const Interpolation interpolation : {Interpolation::Step, Interpolation::Linear, Interpolation::EaseIn,
                                              Interpolation::EaseOut, Interpolation::EaseInOut}) {
        if (name == interpolationName(interpolation)) return interpolation;
    }
    return std::nullopt;
}

class Decoder : public json::Decoder {
public:
    Decoder(std::string_view source, const ImageSizeFunction& imageSize, const SpriteSheetFunction& spriteSheet)
        : json::Decoder(source)
        , sprites_(*this, imageSize, spriteSheet)
    {
    }

    Result<KeyframeClip> decodeRoot(const Json& root)
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "clip", 1, keyframeClipVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "fps", "length", "loop", "spritesheets", "tracks", "events"}));
        KeyframeClip clip;
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "fps", field));
        int number = 0;
        SCHUIMM_JSON_TRY(readInteger(*field, "fps", minClipFps, maxClipFps, number));
        clip.fps = static_cast<std::uint32_t>(number);
        SCHUIMM_JSON_TRY(required(root, "", "length", field));
        SCHUIMM_JSON_TRY(readInteger(*field, "length", 1, static_cast<int>(maxClipLength), number));
        clip.length = static_cast<std::uint32_t>(number);
        SCHUIMM_JSON_TRY(required(root, "", "loop", field));
        SCHUIMM_JSON_TRY(readBool(*field, "loop", clip.loop));
        if (const Json* events = optional(root, "events")) {
            SCHUIMM_JSON_TRY(readClipEvents(*this, *events, "events", clip.length, clip.loop, clip.events));
        }
        if (const Json* sheets = optional(root, "spritesheets")) {
            SCHUIMM_JSON_TRY(sprites_.readSpriteSheets(*sheets, "spritesheets"));
        }
        SCHUIMM_JSON_TRY(required(root, "", "tracks", field));
        SCHUIMM_JSON_TRY(readArray(*field, "tracks"));
        if (field->empty()) return fail("tracks", "a clip needs at least one track");
        if (field->size() > maxClipTracks) {
            return fail("tracks", concat("a clip has at most ", maxClipTracks, " tracks, found ", field->size()));
        }
        std::map<std::pair<std::string, NodeProperty>, std::size_t> seen;
        std::size_t keyframes = 0;
        for (std::size_t i = 0; i < field->size(); ++i) {
            const std::string path = element("tracks", i);
            Track track;
            SCHUIMM_JSON_TRY(readTrack((*field)[i], path, clip, track, keyframes));
            const auto [existing, added] = seen.emplace(std::make_pair(track.node, track.property), i);
            if (!added) {
                return fail(path, concat("node '", track.node, "' already has a track for ",
                                         nodePropertyName(track.property), " (", element("tracks", existing->second), ")"));
            }
            clip.tracks.push_back(std::move(track));
        }
        clip.spriteSheets = sprites_.spriteSheets();
        clip.images = sprites_.images();
        return clip;
    }

private:
    Status readTrack(const Json& value, const std::string& path, KeyframeClip& clip, Track& track,
                     std::size_t& keyframeCount)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"node", "property", "keyframes"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "node", field));
        SCHUIMM_JSON_TRY(readIdentifier(*field, member(path, "node"), track.node));
        SCHUIMM_JSON_TRY(required(value, path, "property", field));
        std::string name;
        SCHUIMM_JSON_TRY(readString(*field, member(path, "property"), name));
        const auto property = parseNodeProperty(name);
        if (!property) {
            return fail(member(path, "property"),
                        concat("unknown property '", name, "' (expected sprite, position, rotation, scale, opacity, "
                                                          "tint, visible, flip_x, flip_y or draw_order)"));
        }
        track.property = *property;
        SCHUIMM_JSON_TRY(required(value, path, "keyframes", field));
        const std::string keysPath = member(path, "keyframes");
        SCHUIMM_JSON_TRY(readArray(*field, keysPath));
        if (field->empty()) return fail(keysPath, "a track needs at least one keyframe");
        keyframeCount += field->size();
        if (keyframeCount > maxClipKeyframes) {
            return fail(keysPath, concat("a clip has at most ", maxClipKeyframes, " keyframes in all its tracks"));
        }
        for (std::size_t k = 0; k < field->size(); ++k) {
            const std::string keyPath = element(keysPath, k);
            Keyframe key;
            SCHUIMM_JSON_TRY(readKeyframe((*field)[k], keyPath, clip, track.property, key));
            if (!track.keyframes.empty() && key.frame <= track.keyframes.back().frame) {
                return fail(member(keyPath, "frame"),
                            concat("keyframes must be in increasing frame order: frame ", key.frame,
                                   " follows frame ", track.keyframes.back().frame));
            }
            track.keyframes.push_back(key);
        }
        return {};
    }

    Status readKeyframe(const Json& value, const std::string& path, KeyframeClip& clip, NodeProperty property,
                        Keyframe& key)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"frame", "value", "interpolation"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "frame", field));
        int frame = 0;
        SCHUIMM_JSON_TRY(readInteger(*field, member(path, "frame"), 0, static_cast<int>(clip.length), frame));
        key.frame = static_cast<std::uint32_t>(frame);
        const std::string valuePath = member(path, "value");
        if (!value.contains("value")) return fail(valuePath, "missing required property");
        const Json& keyValue = value.at("value");
        if (property == NodeProperty::Sprite) {
            key.value.integer = -1;
            if (!keyValue.is_null()) {
                auto sprite = sprites_.readSprite(keyValue, valuePath, "a sprite", {});
                if (!sprite) return std::unexpected(sprite.error());
                key.value.integer = spriteIndex(clip, std::move(*sprite));
            }
        } else {
            SCHUIMM_JSON_TRY(readNodeValue(*this, property, keyValue, valuePath, key.value));
        }
        key.interpolation = isDiscrete(property) ? Interpolation::Step : Interpolation::Linear;
        if (const Json* interpolation = optional(value, "interpolation")) {
            const std::string interpolationPath = member(path, "interpolation");
            std::string name;
            SCHUIMM_JSON_TRY(readString(*interpolation, interpolationPath, name));
            const auto parsed = parseInterpolation(name);
            if (!parsed) {
                return fail(interpolationPath, concat("unknown interpolation '", name,
                                                      "' (expected step, linear, ease_in, ease_out or ease_in_out)"));
            }
            if (isDiscrete(property) && *parsed != Interpolation::Step) {
                return fail(interpolationPath, concat(nodePropertyName(property), " only changes in steps: '", name,
                                                      "' is not possible (write \"step\" or leave it out)"));
            }
            key.interpolation = *parsed;
        }
        return {};
    }

    // The index of `sprite` in clip.sprites, added if new.
    std::int32_t spriteIndex(KeyframeClip& clip, SpriteDefinition sprite)
    {
        auto key = std::make_tuple(std::string(sprite.image.view()), sprite.source.x, sprite.source.y,
                                   sprite.source.width, sprite.source.height, sprite.pivot.x, sprite.pivot.y);
        const auto [found, added] = spriteIndices_.emplace(std::move(key), static_cast<std::int32_t>(clip.sprites.size()));
        if (added) clip.sprites.push_back(std::move(sprite));
        return found->second;
    }

    SpriteReferenceDecoder sprites_;
    std::map<std::tuple<std::string, int, int, int, int, float, float>, std::int32_t> spriteIndices_;
};

} // namespace

Result<KeyframeClip> decodeKeyframeClip(std::span<const std::byte> data, std::string_view sourceName,
                                        const ImageSizeFunction& imageSize, const SpriteSheetFunction& spriteSheet)
{
    if (!hasResourceSuffix(sourceName, ".clip.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .clip.json filename");
    Decoder decoder(sourceName, imageSize, spriteSheet);
    return json::decodeDocument<KeyframeClip>(decoder, data,
                                              [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Result<KeyframeClip> loadKeyframeClip(const AssetLocator& locator, const AssetPath& asset,
                                      ResourceCache<ImageInfo>& images, const SpriteSheetFunction& spriteSheet)
{
    auto bytes = locator.readBytes(asset, maxClipFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    const ImageSizeFunction imageSize = [&images](const AssetPath& image) -> Result<Extent2D> {
        auto info = images.load(ResourceId<ImageInfo>(image));
        if (!info) return std::unexpected(info.error());
        return (*info)->size;
    };
    return decodeKeyframeClip(*bytes, asset.view(), imageSize, spriteSheet);
}

} // namespace schuimm::animation

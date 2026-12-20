#include "Animation/AnimationResourceLoader.h"

#include "Resource/ResourceName.h"
#include "Animation/ClipEventDecoder.h"
#include "Animation/SpriteReferenceDecoder.h"

#include "Core/Common/StringBuilder.h"
#include "Resource/Json/JsonDecoder.h"

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace schuimm::animation {

namespace {

using json::element;
using json::Json;
using json::member;

constexpr std::uint64_t maxAnimationFileBytes = 16u << 20;

class Decoder : public json::Decoder {
public:
    Decoder(std::string_view source, const ImageSizeFunction& imageSize, const SpriteSheetFunction& spriteSheet)
        : json::Decoder(source)
        , sprites_(*this, imageSize, spriteSheet)
    {
    }

    Result<AnimationResource> decodeRoot(const Json& root)
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "animation resource", 1, animationResourceVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "spritesheets", "clips"}));
        AnimationResource resource;
        if (const Json* sheets = optional(root, "spritesheets")) {
            SCHUIMM_JSON_TRY(sprites_.readSpriteSheets(*sheets, "spritesheets"));
            resource.spriteSheets = sprites_.spriteSheets();
        }
        const Json* clips = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "clips", clips));
        SCHUIMM_JSON_TRY(readJsonObject(*clips, "clips"));
        SCHUIMM_JSON_TRY(readCount(*clips, "clips", maxAnimationClips, "clips"));
        if (clips->empty()) return fail("clips", "an animation resource needs at least one clip");

        // nlohmann objects iterate in key order: the clips come out sorted by name.
        for (const auto& item : clips->items()) {
            const std::string path = member("clips", item.key());
            if (!json::isValidIdentifier(item.key())) {
                return fail(path, concat("invalid clip name '", item.key(),
                                         "' (letters, digits and '_' only, not starting with a digit)"));
            }
            AnimationClip clip;
            clip.name = item.key();
            SCHUIMM_JSON_TRY(readClip(item.value(), path, clip));
            resource.clips.push_back(std::move(clip));
        }
        resource.images = sprites_.images();
        if (resource.spriteSheets.size() > maxReferencedPaths || resource.images.size() > maxReferencedPaths) {
            return fail("clips", concat("the clips use more than ", maxReferencedPaths, " spritesheets or images"));
        }
        return resource;
    }

private:
    Status readClip(const Json& value, const std::string& path, AnimationClip& clip)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"fps", "loop", "frames", "events"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "fps", field));
        int fps = 0;
        SCHUIMM_JSON_TRY(readInteger(*field, member(path, "fps"), minClipFps, maxClipFps, fps));
        clip.fps = static_cast<std::uint32_t>(fps);
        SCHUIMM_JSON_TRY(required(value, path, "loop", field));
        SCHUIMM_JSON_TRY(readBool(*field, member(path, "loop"), clip.loop));
        SCHUIMM_JSON_TRY(required(value, path, "frames", field));
        const std::string framesPath = member(path, "frames");
        SCHUIMM_JSON_TRY(readArray(*field, framesPath));
        if (field->empty()) return fail(framesPath, "a clip needs at least one frame");
        if (field->size() > maxFramesPerClip) {
            return fail(framesPath, concat("a clip has at most ", maxFramesPerClip, " frames, found ", field->size()));
        }
        for (std::size_t i = 0; i < field->size(); ++i) {
            const std::string framePath = element(framesPath, i);
            auto frame = readFrame((*field)[i], framePath);
            if (!frame) return std::unexpected(frame.error());
            // Both at most maxClipLength (2^20): the sum cannot overflow.
            const std::uint32_t end = clip.length + frame->hold;
            if (end > maxClipLength) {
                return fail(framePath, concat("the clip is longer than ", maxClipLength, " timeline frames"));
            }
            clip.frameStarts.push_back(clip.length);
            clip.length = end;
            clip.frames.push_back(std::move(*frame));
        }
        if (const Json* events = optional(value, "events")) {
            SCHUIMM_JSON_TRY(readClipEvents(*this, *events, member(path, "events"), clip.length, clip.loop, clip.events));
        }
        return {};
    }

    Result<AnimationFrame> readFrame(const Json& value, const std::string& path)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"sheet", "sprite", "image", "source", "pivot", "hold"}));
        auto sprite = sprites_.readSprite(value, path, "a frame", {"hold"});
        if (!sprite) return std::unexpected(sprite.error());
        AnimationFrame frame{std::move(*sprite), 1};
        if (const Json* hold = optional(value, "hold")) {
            int frames = 0;
            SCHUIMM_JSON_TRY(readInteger(*hold, member(path, "hold"), 1, static_cast<int>(maxClipLength), frames));
            frame.hold = static_cast<std::uint32_t>(frames);
        }
        return frame;
    }

    SpriteReferenceDecoder sprites_;
};

} // namespace

Result<AnimationResource> decodeAnimationResource(std::span<const std::byte> data, std::string_view sourceName,
                                                  const ImageSizeFunction& imageSize,
                                                  const SpriteSheetFunction& spriteSheet)
{
    if (!hasResourceSuffix(sourceName, ".anim.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .anim.json filename");
    Decoder decoder(sourceName, imageSize, spriteSheet);
    return json::decodeDocument<AnimationResource>(decoder, data,
                                                   [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Result<AnimationResource> loadAnimationResource(const AssetLocator& locator, const AssetPath& asset,
                                                ResourceCache<ImageInfo>& images,
                                                const SpriteSheetFunction& spriteSheet)
{
    auto bytes = locator.readBytes(asset, maxAnimationFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    const ImageSizeFunction imageSize = [&images](const AssetPath& image) -> Result<Extent2D> {
        auto info = images.load(ResourceId<ImageInfo>(image));
        if (!info) return std::unexpected(info.error());
        return (*info)->size;
    };
    return decodeAnimationResource(*bytes, asset.view(), imageSize, spriteSheet);
}

} // namespace schuimm::animation

#pragma once

// Internal to Schuimm::Animation (included only from its .cpp files, like JsonDecoder.h): reads
// the sprite references every animation format shares, so they mean the same everywhere.
//
//   * "spritesheets": { "<alias>": "<path>.sprites.json", ... } declares local aliases.
//   * A sprite is either a spritesheet sprite, { "sheet": "<alias>", "sprite": "<name>" }, or an
//     image, { "image": "<path>.png", "source": [x, y, width, height], "pivot": [x, y] } with
//     optional source (default: the whole image) and pivot (default [0, 0]).
//
// Image sizes are asked once per distinct image and spritesheets once per alias; their errors
// are returned with the property path.

#include "Animation/AnimationResourceLoader.h"
#include "Animation/Sprite.h"
#include "Animation/SpriteSheet.h"
#include "Resource/Json/JsonDecoder.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace schuimm::animation {

class SpriteReferenceDecoder {
public:
    SpriteReferenceDecoder(const json::Decoder& decoder, const ImageSizeFunction& imageSize,
                           const SpriteSheetFunction& spriteSheet)
        : decoder_(decoder)
        , imageSize_(imageSize)
        , spriteSheet_(spriteSheet)
    {
    }

    // The "spritesheets" object at `path`: loads each sheet and records its alias.
    [[nodiscard]] Status readSpriteSheets(const json::Json& value, const std::string& path);

    // The artwork `value` names: { sheet, sprite } or { image, source, pivot }. `otherKeys` are the
    // object's keys besides these (any other key is an unknown property); `what` names the object
    // in messages ("a frame").
    [[nodiscard]] Result<SpriteDefinition> readSprite(const json::Json& value, const std::string& path,
                                                      std::string_view what,
                                                      std::initializer_list<std::string_view> otherKeys);

    // The sheets and directly named images used so far, sorted, without repeats.
    [[nodiscard]] std::vector<AssetPath> spriteSheets() const;
    [[nodiscard]] std::vector<AssetPath> images() const;

private:
    Result<SpriteDefinition> readSheetSprite(const json::Json& value, const std::string& path);
    Result<SpriteDefinition> readImageSprite(const json::Json& value, const std::string& path);
    Status readSource(const json::Json& value, const std::string& path, Extent2D image, RectI& out) const;
    Result<Extent2D> sizeOf(const AssetPath& image, const std::string& path);

    struct LoadedSheet {
        AssetPath path;
        std::shared_ptr<const SpriteSheet> sheet;
    };

    const json::Decoder& decoder_;
    const ImageSizeFunction& imageSize_;
    const SpriteSheetFunction& spriteSheet_;
    std::map<AssetPath, Extent2D> sizes_;
    std::map<std::string, LoadedSheet, std::less<>> sheets_; // By alias.
};

} // namespace schuimm::animation

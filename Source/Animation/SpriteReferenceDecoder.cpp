#include "Animation/SpriteReferenceDecoder.h"

#include "Resource/ResourceName.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace schuimm::animation {

using json::element;
using json::Json;
using json::member;

Status SpriteReferenceDecoder::readSpriteSheets(const Json& value, const std::string& path)
{
    SCHUIMM_JSON_TRY(decoder_.readJsonObject(value, path));
    for (const auto& item : value.items()) {
        const std::string aliasPath = member(path, item.key());
        if (!json::isValidIdentifier(item.key())) {
            return decoder_.fail(aliasPath, concat("invalid spritesheet alias '", item.key(),
                                                   "' (letters, digits and '_' only, not starting with a digit)"));
        }
        std::optional<AssetPath> sheetPath;
        SCHUIMM_JSON_TRY(decoder_.readAssetPath(item.value(), aliasPath, sheetPath));
        if (!hasResourceSuffix(sheetPath->view(), ".sprites.json"))
            return decoder_.fail(aliasPath, "expected a file ending in .sprites.json");
        auto sheet = spriteSheet_(*sheetPath);
        if (!sheet) {
            return makeError(sheet.error().code, concat(decoder_.source(), ": ", aliasPath, ": ", sheet.error().message));
        }
        sheets_.emplace(item.key(), LoadedSheet{std::move(*sheetPath), std::move(*sheet)});
    }
    return {};
}

Result<SpriteDefinition> SpriteReferenceDecoder::readSprite(const Json& value, const std::string& path,
                                                            std::string_view what,
                                                            std::initializer_list<std::string_view> otherKeys)
{
    SCHUIMM_JSON_TRY(decoder_.readJsonObject(value, path));
    const bool named = value.contains("sheet") || value.contains("sprite");
    const bool direct = value.contains("image") || value.contains("source") || value.contains("pivot");
    if (named && direct) {
        return decoder_.fail(path, concat(what, " uses either a spritesheet sprite (sheet, sprite) or an image (image, "
                                          "source, pivot), not both"));
    }
    if (!named && !direct) return decoder_.fail(path, concat(what, " needs either sheet and sprite, or image"));
    for (const auto& item : value.items()) {
        const std::string_view key = item.key();
        const bool own = named ? (key == "sheet" || key == "sprite")
                               : (key == "image" || key == "source" || key == "pivot");
        if (!own && std::find(otherKeys.begin(), otherKeys.end(), key) == otherKeys.end()) {
            return decoder_.fail(member(path, key), "unknown property");
        }
    }
    return named ? readSheetSprite(value, path) : readImageSprite(value, path);
}

Result<SpriteDefinition> SpriteReferenceDecoder::readSheetSprite(const Json& value, const std::string& path)
{
    const Json* field = nullptr;
    SCHUIMM_JSON_TRY(decoder_.required(value, path, "sheet", field));
    const std::string sheetPath = member(path, "sheet");
    std::string alias;
    SCHUIMM_JSON_TRY(decoder_.readString(*field, sheetPath, alias));
    const auto sheet = sheets_.find(alias);
    if (sheet == sheets_.end()) return decoder_.fail(sheetPath, concat("unknown spritesheet '", alias, "'"));
    SCHUIMM_JSON_TRY(decoder_.required(value, path, "sprite", field));
    const std::string spritePath = member(path, "sprite");
    std::string name;
    SCHUIMM_JSON_TRY(decoder_.readString(*field, spritePath, name));
    const NamedSprite* sprite = sheet->second.sheet->find(name);
    if (!sprite) {
        return decoder_.fail(spritePath, concat("spritesheet '", alias, "' (", sheet->second.path.view(),
                                                ") has no sprite '", name, "'"));
    }
    return sprite->sprite;
}

Result<SpriteDefinition> SpriteReferenceDecoder::readImageSprite(const Json& value, const std::string& path)
{
    const Json* field = nullptr;
    SCHUIMM_JSON_TRY(decoder_.required(value, path, "image", field));
    const std::string imagePath = member(path, "image");
    std::optional<AssetPath> image;
    SCHUIMM_JSON_TRY(decoder_.readAssetPath(*field, imagePath, image));
    auto size = sizeOf(*image, imagePath);
    if (!size) return std::unexpected(size.error());
    SpriteDefinition sprite{std::move(*image), RectI{0, 0, size->width, size->height}, {}};
    if (const Json* source = json::Decoder::optional(value, "source")) {
        SCHUIMM_JSON_TRY(readSource(*source, member(path, "source"), *size, sprite.source));
    }
    if (const Json* pivot = json::Decoder::optional(value, "pivot")) {
        SCHUIMM_JSON_TRY(decoder_.readPoint(*pivot, member(path, "pivot"), sprite.pivot));
    }
    return sprite;
}

// [x, y, width, height], integers, inside an image of `image` size.
Status SpriteReferenceDecoder::readSource(const Json& value, const std::string& path, Extent2D image, RectI& out) const
{
    if (!value.is_array() || value.size() != 4) {
        return decoder_.fail(path, concat("expected a rectangle [x, y, width, height], found ", json::describeValue(value)));
    }
    SCHUIMM_JSON_TRY(decoder_.readInteger(value[0], element(path, 0), 0, Image::maxDimension, out.x));
    SCHUIMM_JSON_TRY(decoder_.readInteger(value[1], element(path, 1), 0, Image::maxDimension, out.y));
    SCHUIMM_JSON_TRY(decoder_.readInteger(value[2], element(path, 2), 1, Image::maxDimension, out.width));
    SCHUIMM_JSON_TRY(decoder_.readInteger(value[3], element(path, 3), 1, Image::maxDimension, out.height));
    // All four are at most 16384: the sums cannot overflow.
    if (out.x + out.width > image.width || out.y + out.height > image.height) {
        return decoder_.fail(path, concat("rectangle [", out.x, ", ", out.y, ", ", out.width, ", ", out.height,
                                          "] is not inside the ", image.width, "x", image.height, " image"));
    }
    return {};
}

Result<Extent2D> SpriteReferenceDecoder::sizeOf(const AssetPath& image, const std::string& path)
{
    if (const auto known = sizes_.find(image); known != sizes_.end()) return known->second;
    auto size = imageSize_(image);
    if (!size) return makeError(size.error().code, concat(decoder_.source(), ": ", path, ": ", size.error().message));
    if (size->isEmpty()) return decoder_.fail(path, concat("image '", image.view(), "' is empty"));
    sizes_.emplace(image, *size);
    return *size;
}

std::vector<AssetPath> SpriteReferenceDecoder::spriteSheets() const
{
    std::vector<AssetPath> paths;
    for (const auto& [alias, sheet] : sheets_) paths.push_back(sheet.path);
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    return paths;
}

std::vector<AssetPath> SpriteReferenceDecoder::images() const
{
    std::vector<AssetPath> paths;
    for (const auto& [image, size] : sizes_) paths.push_back(image); // A map: already sorted.
    return paths;
}

} // namespace schuimm::animation

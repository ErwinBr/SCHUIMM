#include "Animation/SpriteSheetLoader.h"

#include "Resource/ResourceName.h"
#include "Core/Common/StringBuilder.h"
#include "Core/Image/Image.h"
#include "Resource/Json/JsonDecoder.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace schuimm::animation {

namespace {

using json::element;
using json::Json;
using json::member;

constexpr std::uint64_t maxSpriteSheetFileBytes = 16u << 20;

std::string describeRect(const RectI& r)
{
    return concat("[", r.x, ", ", r.y, ", ", r.width, ", ", r.height, "]");
}

bool inside(const RectI& r, Extent2D page) noexcept
{
    // Widened: a grid cell's position can exceed int range in principle.
    return static_cast<std::int64_t>(r.x) + r.width <= page.width &&
           static_cast<std::int64_t>(r.y) + r.height <= page.height;
}

class Decoder : public json::Decoder {
public:
    Decoder(std::string_view source, const ImageSizeFunction& imageSize)
        : json::Decoder(source)
        , imageSize_(imageSize)
    {
    }

    Result<SpriteSheet> decodeRoot(const Json& root)
    {
        int version = 0;
        SCHUIMM_JSON_TRY(readVersion(root, "spritesheet", 1, spriteSheetVersion, version));
        SCHUIMM_JSON_TRY(onlyKnown(root, "", {"version", "pages", "grids", "sprites"}));
        const Json* pages = nullptr;
        SCHUIMM_JSON_TRY(required(root, "", "pages", pages));
        SCHUIMM_JSON_TRY(readPages(*pages));
        if (const Json* grids = optional(root, "grids")) SCHUIMM_JSON_TRY(readGrids(*grids));
        if (const Json* sprites = optional(root, "sprites")) SCHUIMM_JSON_TRY(readSprites(*sprites));
        if (sheet_.sprites.empty()) return fail("", "a spritesheet needs at least one sprite (in grids or sprites)");
        std::sort(sheet_.sprites.begin(), sheet_.sprites.end(),
                  [](const NamedSprite& a, const NamedSprite& b) { return a.name < b.name; });
        return std::move(sheet_);
    }

private:
    Status readPages(const Json& value)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, "pages"));
        if (value.empty()) return fail("pages", "a spritesheet needs at least one page");
        if (value.size() > maxSpriteSheetPages) {
            return fail("pages", concat("a spritesheet has at most ", maxSpriteSheetPages, " pages, found ", value.size()));
        }
        // nlohmann objects iterate in key order: the pages come out sorted by name.
        for (const auto& item : value.items()) {
            const std::string path = member("pages", item.key());
            if (!json::isValidIdentifier(item.key())) {
                return fail(path, concat("invalid page name '", item.key(),
                                         "' (letters, digits and '_' only, not starting with a digit)"));
            }
            std::optional<AssetPath> image;
            SCHUIMM_JSON_TRY(readAssetPath(item.value(), path, image));
            auto size = sizeOf(*image, path);
            if (!size) return std::unexpected(size.error());
            sheet_.pages.push_back(SpriteSheetPage{item.key(), std::move(*image), *size});
        }
        return {};
    }

    Status readGrids(const Json& value)
    {
        SCHUIMM_JSON_TRY(readArray(value, "grids"));
        if (value.size() > maxSpriteSheetGrids) {
            return fail("grids", concat("a spritesheet has at most ", maxSpriteSheetGrids, " grids, found ", value.size()));
        }
        for (std::size_t i = 0; i < value.size(); ++i) SCHUIMM_JSON_TRY(readGrid(value[i], element("grids", i)));
        return {};
    }

    Status readGrid(const Json& value, const std::string& path)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        SCHUIMM_JSON_TRY(onlyKnown(value, path, {"page", "origin", "cell_size", "columns", "rows", "spacing", "pivot",
                                                "pivots", "names"}));
        const Json* field = nullptr;
        SCHUIMM_JSON_TRY(required(value, path, "page", field));
        std::size_t page = 0;
        SCHUIMM_JSON_TRY(readPageReference(*field, member(path, "page"), page));
        const Extent2D pageSize = sheet_.pages[page].size;

        int originX = 0, originY = 0, cellWidth = 0, cellHeight = 0, spacingX = 0, spacingY = 0;
        SCHUIMM_JSON_TRY(required(value, path, "origin", field));
        SCHUIMM_JSON_TRY(readIntegerPair(*field, member(path, "origin"), 0, originX, originY));
        SCHUIMM_JSON_TRY(required(value, path, "cell_size", field));
        SCHUIMM_JSON_TRY(readIntegerPair(*field, member(path, "cell_size"), 1, cellWidth, cellHeight));
        if (const Json* spacing = optional(value, "spacing")) {
            SCHUIMM_JSON_TRY(readIntegerPair(*spacing, member(path, "spacing"), 0, spacingX, spacingY));
        }
        int columns = 0, rows = 0;
        constexpr int maxCells = static_cast<int>(maxSpritesPerSheet);
        SCHUIMM_JSON_TRY(required(value, path, "columns", field));
        SCHUIMM_JSON_TRY(readInteger(*field, member(path, "columns"), 1, maxCells, columns));
        SCHUIMM_JSON_TRY(required(value, path, "rows", field));
        SCHUIMM_JSON_TRY(readInteger(*field, member(path, "rows"), 1, maxCells, rows));
        // Both at most 2^14: the product fits easily.
        const std::int64_t cells = static_cast<std::int64_t>(columns) * rows;
        if (cells > maxCells) {
            return fail(path, concat("a grid has at most ", maxSpritesPerSheet, " cells, found ", columns, " x ", rows));
        }
        Vec2 pivot{};
        if (const Json* p = optional(value, "pivot")) SCHUIMM_JSON_TRY(readPoint(*p, member(path, "pivot"), pivot));

        // The last column and row decide whether the grid fits: every value is at most 2^14, so
        // the extent stays far inside int64 (and inside int once it is known to fit the page).
        const std::int64_t right = originX + (columns - 1) * (static_cast<std::int64_t>(cellWidth) + spacingX) + cellWidth;
        const std::int64_t bottom = originY + (rows - 1) * (static_cast<std::int64_t>(cellHeight) + spacingY) + cellHeight;
        if (right > pageSize.width || bottom > pageSize.height) {
            return fail(path, concat("the grid's cells reach [", right, ", ", bottom, "], outside page '",
                                     sheet_.pages[page].name, "' (", pageSize.width, "x", pageSize.height, ")"));
        }

        SCHUIMM_JSON_TRY(required(value, path, "names", field));
        const std::string namesPath = member(path, "names");
        SCHUIMM_JSON_TRY(readArray(*field, namesPath));
        if (static_cast<std::int64_t>(field->size()) != cells) {
            return fail(namesPath, concat("expected ", cells, " names (", columns, " columns x ", rows,
                                          " rows; null for an unused cell), found ", field->size()));
        }
        std::map<std::string, Vec2, std::less<>> pivots;
        if (const Json* own = optional(value, "pivots")) {
            SCHUIMM_JSON_TRY(readCellPivots(*own, member(path, "pivots"), *field, pivots));
        }
        for (int row = 0; row < rows; ++row) {
            for (int column = 0; column < columns; ++column) {
                const std::size_t index = static_cast<std::size_t>(row) * static_cast<std::size_t>(columns) +
                                          static_cast<std::size_t>(column);
                const Json& name = (*field)[index];
                if (name.is_null()) continue;
                const std::string namePath = element(namesPath, index);
                const RectI source{originX + column * (cellWidth + spacingX), originY + row * (cellHeight + spacingY),
                                   cellWidth, cellHeight};
                // addSprite reports a name that is not a string.
                const auto own = name.is_string() ? pivots.find(name.get_ref<const std::string&>()) : pivots.end();
                SCHUIMM_JSON_TRY(addSprite(name, namePath, page, source, own == pivots.end() ? pivot : own->second));
            }
        }
        return {};
    }

    // The pivots of individual cells, by sprite name. Every key names a cell of this grid: a name
    // of another grid, of a manual sprite or of nothing is an error.
    Status readCellPivots(const Json& value, const std::string& path, const Json& names,
                          std::map<std::string, Vec2, std::less<>>& out) const
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, path));
        std::set<std::string_view> cells;
        for (const Json& name : names) {
            if (name.is_string()) cells.insert(name.get_ref<const std::string&>());
        }
        for (const auto& item : value.items()) {
            const std::string pivotPath = member(path, item.key());
            if (!json::isValidIdentifier(item.key())) {
                return fail(pivotPath, concat("invalid sprite name '", item.key(),
                                              "' (letters, digits and '_' only, not starting with a digit)"));
            }
            if (!cells.contains(item.key())) {
                return fail(pivotPath, concat("no cell of this grid is named '", item.key(), "'"));
            }
            Vec2 pivot{};
            SCHUIMM_JSON_TRY(readPoint(item.value(), pivotPath, pivot));
            out.emplace(item.key(), pivot);
        }
        return {};
    }

    Status readSprites(const Json& value)
    {
        SCHUIMM_JSON_TRY(readJsonObject(value, "sprites"));
        for (const auto& item : value.items()) {
            const std::string path = member("sprites", item.key());
            const Json& sprite = item.value();
            SCHUIMM_JSON_TRY(readJsonObject(sprite, path));
            SCHUIMM_JSON_TRY(onlyKnown(sprite, path, {"page", "source", "pivot"}));
            const Json* field = nullptr;
            SCHUIMM_JSON_TRY(required(sprite, path, "page", field));
            std::size_t page = 0;
            SCHUIMM_JSON_TRY(readPageReference(*field, member(path, "page"), page));
            SCHUIMM_JSON_TRY(required(sprite, path, "source", field));
            const std::string sourcePath = member(path, "source");
            RectI source;
            SCHUIMM_JSON_TRY(readSource(*field, sourcePath, source));
            const SpriteSheetPage& target = sheet_.pages[page];
            if (!inside(source, target.size)) {
                return fail(sourcePath, concat("rectangle ", describeRect(source), " is not inside page '", target.name,
                                               "' (", target.size.width, "x", target.size.height, ")"));
            }
            Vec2 pivot{};
            if (const Json* p = optional(sprite, "pivot")) SCHUIMM_JSON_TRY(readPoint(*p, member(path, "pivot"), pivot));
            SCHUIMM_JSON_TRY(addSprite(Json(item.key()), path, page, source, pivot));
        }
        return {};
    }

    // `name` is the sprite's name as JSON (a grid entry, or a sprites key); `path` locates it.
    Status addSprite(const Json& name, const std::string& path, std::size_t page, const RectI& source, Vec2 pivot)
    {
        std::string text;
        SCHUIMM_JSON_TRY(readString(name, path, text));
        if (!json::isValidIdentifier(text)) {
            return fail(path, concat("invalid sprite name '", text,
                                     "' (letters, digits and '_' only, not starting with a digit)"));
        }
        const auto [existing, inserted] = names_.try_emplace(text, path);
        if (!inserted) {
            return fail(path, concat("duplicate sprite '", text, "' (first defined by ", existing->second, ")"));
        }
        if (sheet_.sprites.size() >= maxSpritesPerSheet) {
            return fail(path, concat("a spritesheet has at most ", maxSpritesPerSheet, " sprites"));
        }
        sheet_.sprites.push_back(NamedSprite{std::move(text), page, SpriteDefinition{sheet_.pages[page].image, source, pivot}});
        return {};
    }

    Status readPageReference(const Json& value, const std::string& path, std::size_t& out) const
    {
        std::string name;
        SCHUIMM_JSON_TRY(readString(value, path, name));
        const auto page = sheet_.findPage(name);
        if (!page) return fail(path, concat("unknown page '", name, "'"));
        out = *page;
        return {};
    }

    // [a, b], integers from `minimum` to Image::maxDimension.
    Status readIntegerPair(const Json& value, const std::string& path, int minimum, int& a, int& b) const
    {
        if (!value.is_array() || value.size() != 2) {
            return fail(path, concat("expected a pair [x, y], found ", json::describeValue(value)));
        }
        SCHUIMM_JSON_TRY(readInteger(value[0], element(path, 0), minimum, Image::maxDimension, a));
        SCHUIMM_JSON_TRY(readInteger(value[1], element(path, 1), minimum, Image::maxDimension, b));
        return {};
    }

    // [x, y, width, height], integers within Image::maxDimension.
    Status readSource(const Json& value, const std::string& path, RectI& out) const
    {
        if (!value.is_array() || value.size() != 4) {
            return fail(path, concat("expected a rectangle [x, y, width, height], found ", json::describeValue(value)));
        }
        SCHUIMM_JSON_TRY(readInteger(value[0], element(path, 0), 0, Image::maxDimension, out.x));
        SCHUIMM_JSON_TRY(readInteger(value[1], element(path, 1), 0, Image::maxDimension, out.y));
        SCHUIMM_JSON_TRY(readInteger(value[2], element(path, 2), 1, Image::maxDimension, out.width));
        SCHUIMM_JSON_TRY(readInteger(value[3], element(path, 3), 1, Image::maxDimension, out.height));
        return {};
    }

    Result<Extent2D> sizeOf(const AssetPath& image, const std::string& path)
    {
        if (const auto known = sizes_.find(image); known != sizes_.end()) return known->second;
        auto size = imageSize_(image);
        if (!size) return makeError(size.error().code, concat(source(), ": ", path, ": ", size.error().message));
        if (size->isEmpty()) return fail(path, concat("image '", image.view(), "' is empty"));
        sizes_.emplace(image, *size);
        return *size;
    }

    const ImageSizeFunction& imageSize_;
    std::map<AssetPath, Extent2D> sizes_;
    std::map<std::string, std::string, std::less<>> names_; // Sprite name -> where it was defined.
    SpriteSheet sheet_;
};

} // namespace

Result<SpriteSheet> decodeSpriteSheet(std::span<const std::byte> data, std::string_view sourceName,
                                      const ImageSizeFunction& imageSize)
{
    if (!hasResourceSuffix(sourceName, ".sprites.json"))
        return makeError(ErrorCode::InvalidData, std::string(sourceName) + ": expected a .sprites.json filename");
    Decoder decoder(sourceName, imageSize);
    return json::decodeDocument<SpriteSheet>(decoder, data, [&decoder](const Json& root) { return decoder.decodeRoot(root); });
}

Result<SpriteSheet> loadSpriteSheet(const AssetLocator& locator, const AssetPath& asset, ResourceCache<ImageInfo>& images)
{
    auto bytes = locator.readBytes(asset, maxSpriteSheetFileBytes);
    if (!bytes) return std::unexpected(bytes.error());
    const ImageSizeFunction imageSize = [&images](const AssetPath& image) -> Result<Extent2D> {
        auto info = images.load(ResourceId<ImageInfo>(image));
        if (!info) return std::unexpected(info.error());
        return (*info)->size;
    };
    return decodeSpriteSheet(*bytes, asset.view(), imageSize);
}

} // namespace schuimm::animation

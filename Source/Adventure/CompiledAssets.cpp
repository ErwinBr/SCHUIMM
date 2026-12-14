#include "Adventure/CompiledAssets.h"

#include "Animation/KeyframeClipBinary.h"
#include "Animation/KeyframeClipLoader.h"
#include "Core/Common/BinaryIO.h"
#include "Core/Common/Sha256.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <algorithm>
#include <optional>
#include <utility>

namespace schuimm::adventure {

namespace {

constexpr char recordMagic[4] = {'S', 'C', 'K', 'R'};
constexpr std::uint16_t recordVersion = 1;
constexpr std::uint64_t maxClipSourceBytes = 16u << 20;
constexpr std::uint64_t maxRecordBytes = 16u << 20;
constexpr std::size_t maxRecordPathBytes = 4096;
// The options that change a converted clip. None yet: -O0/-O1 change the bytecode only.
constexpr std::string_view clipOptions = "";

struct SheetDependency {
    AssetPath path;
    Sha256Digest digest{};
};

struct ImageDependency {
    AssetPath path;
    Extent2D size{};
};

struct Record {
    Sha256Digest key{};
    Sha256Digest output{};
    std::vector<SheetDependency> sheets;
    std::vector<ImageDependency> images;
};

void writeDigest(ByteWriter& out, const Sha256Digest& digest)
{
    for (const std::uint8_t byte : digest) out.u8(byte);
}

bool readDigest(ByteReader& in, Sha256Digest& digest)
{
    for (std::uint8_t& byte : digest) {
        if (!in.u8(byte)) return false;
    }
    return true;
}

Sha256Digest reuseKey(const AssetPath& clip, std::span<const std::byte> source)
{
    ByteWriter key;
    key.string("schuimm compiled keyframe clip");
    key.u32(clipCompilerVersion);
    key.u16(animation::compiledClipFormatMajor);
    key.u16(animation::compiledClipFormatMinor);
    key.string(clipOptions);
    key.string(clip.view());
    writeDigest(key, Sha256::of(source));
    return Sha256::of(std::span<const std::byte>(key.data()));
}

// What a baked sprite of the sheet comes from: every page (name, image, size) and every sprite
// (name, page, image, rectangle, pivot), in the sheet's sorted order. Formatting does not count.
Sha256Digest sheetDigest(const animation::SpriteSheet& sheet)
{
    ByteWriter out;
    out.u32(static_cast<std::uint32_t>(sheet.pages.size()));
    for (const animation::SpriteSheetPage& page : sheet.pages) {
        out.string(page.name);
        out.string(page.image.view());
        out.i32(page.size.width);
        out.i32(page.size.height);
    }
    out.u32(static_cast<std::uint32_t>(sheet.sprites.size()));
    for (const animation::NamedSprite& named : sheet.sprites) {
        out.string(named.name);
        out.u64(static_cast<std::uint64_t>(named.page));
        out.string(named.sprite.image.view());
        out.i32(named.sprite.source.x);
        out.i32(named.sprite.source.y);
        out.i32(named.sprite.source.width);
        out.i32(named.sprite.source.height);
        out.f32(named.sprite.pivot.x);
        out.f32(named.sprite.pivot.y);
    }
    return Sha256::of(std::span<const std::byte>(out.data()));
}

std::vector<std::byte> encodeRecord(const Record& record)
{
    ByteWriter out;
    for (const char c : recordMagic) out.u8(static_cast<std::uint8_t>(c));
    out.u16(recordVersion);
    writeDigest(out, record.key);
    writeDigest(out, record.output);
    out.u32(static_cast<std::uint32_t>(record.sheets.size()));
    for (const SheetDependency& sheet : record.sheets) {
        out.string(sheet.path.view());
        writeDigest(out, sheet.digest);
    }
    out.u32(static_cast<std::uint32_t>(record.images.size()));
    for (const ImageDependency& image : record.images) {
        out.string(image.path.view());
        out.i32(image.size.width);
        out.i32(image.size.height);
    }
    return out.take();
}

// Nothing for a damaged or foreign record: the clip is then simply converted again.
std::optional<Record> decodeRecord(std::span<const std::byte> data)
{
    ByteReader in(data);
    for (const char c : recordMagic) {
        std::uint8_t byte = 0;
        if (!in.u8(byte) || byte != static_cast<std::uint8_t>(c)) return std::nullopt;
    }
    std::uint16_t version = 0;
    Record record;
    if (!in.u16(version) || version != recordVersion || !readDigest(in, record.key) || !readDigest(in, record.output)) {
        return std::nullopt;
    }
    std::uint32_t count = 0;
    if (!in.u32(count) || !in.plausibleCount(count, 36)) return std::nullopt;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string text;
        Sha256Digest digest{};
        if (!in.string(text, maxRecordPathBytes) || !readDigest(in, digest)) return std::nullopt;
        auto path = AssetPath::parse(text);
        if (!path) return std::nullopt;
        record.sheets.push_back({std::move(*path), digest});
    }
    if (!in.u32(count) || !in.plausibleCount(count, 12)) return std::nullopt;
    for (std::uint32_t i = 0; i < count; ++i) {
        std::string text;
        Extent2D size{};
        if (!in.string(text, maxRecordPathBytes) || !in.i32(size.width) || !in.i32(size.height)) return std::nullopt;
        auto path = AssetPath::parse(text);
        if (!path) return std::nullopt;
        record.images.push_back({std::move(*path), size});
    }
    if (!in.atEnd()) return std::nullopt;
    return record;
}

Status writeAtomically(const std::string& file, std::span<const std::byte> data)
{
    if (auto status = fs::createDirectories(path::parent(file)); !status) return status;
    auto written = fs::writeFileAtomically(file, data);
    if (!written) return std::unexpected(written.error());
    return {};
}

} // namespace

CompiledAssetCache::CompiledAssetCache(std::string directory)
    : directory_(std::move(directory))
    , output_(path::join(directory_, "Output"))
    , records_(path::join(directory_, "Records"))
{
}

Result<CompiledAssetCache> CompiledAssetCache::open(std::string_view directory)
{
    if (!path::isAbsolute(directory)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("the compiled asset directory '", directory, "' is not an absolute path"));
    }
    CompiledAssetCache cache(path::normalise(directory));
    for (const std::string* folder : {&cache.output_, &cache.records_}) {
        if (auto status = fs::createDirectories(*folder); !status) {
            return makeError(status.error().code, concat("compiled assets: ", status.error().message));
        }
    }
    return cache;
}

room::KeyframeClipSource CompiledAssetCache::clipSource(const AssetLocator& sources)
{
    return [this, &sources](const AssetPath& clip, room::ActorLibrary& library) { return load(sources, clip, library); };
}

Result<animation::KeyframeClip> CompiledAssetCache::load(const AssetLocator& sources, const AssetPath& clip,
                                                         room::ActorLibrary& library)
{
    auto outputPath = animation::compiledClipPath(clip);
    if (!outputPath) return std::unexpected(outputPath.error());
    const std::string outputFile = path::join(output_, outputPath->view());
    const std::string recordFile = path::join(records_, concat(clip.view(), ".record"));

    auto source = sources.readBytes(clip, maxClipSourceBytes);
    if (!source) return std::unexpected(source.error());
    const Sha256Digest key = reuseKey(clip, *source);

    // Reuse: the same key, the same dependencies and an intact output.
    const auto reuse = [&]() -> std::optional<animation::KeyframeClip> {
        auto recordBytes = fs::readFile(recordFile, maxRecordBytes);
        if (!recordBytes) return std::nullopt;
        const auto record = decodeRecord(*recordBytes);
        if (!record || record->key != key) return std::nullopt;
        for (const SheetDependency& dependency : record->sheets) {
            auto sheet = library.loadSpriteSheet(dependency.path);
            if (!sheet || sheetDigest(**sheet) != dependency.digest) return std::nullopt;
        }
        for (const ImageDependency& dependency : record->images) {
            auto size = library.imageSize(dependency.path);
            if (!size || size->width != dependency.size.width || size->height != dependency.size.height) return std::nullopt;
        }
        auto output = fs::readFile(outputFile, animation::maxCompiledClipBytes);
        if (!output || Sha256::of(std::span<const std::byte>(*output)) != record->output) return std::nullopt;
        auto decoded = animation::decodeKeyframeClipBinary(*output, clip.view());
        if (!decoded) return std::nullopt;
        return std::move(*decoded);
    };
    if (auto reused = reuse()) {
        ++report_.reused;
        return std::move(*reused);
    }

    // Convert: the JSON loader validates and reports source fields.
    const animation::ImageSizeFunction imageSize = [&library](const AssetPath& image) { return library.imageSize(image); };
    const animation::SpriteSheetFunction spriteSheet = [&library](const AssetPath& sheet) {
        return library.loadSpriteSheet(sheet);
    };
    auto clipData = animation::decodeKeyframeClip(*source, clip.view(), imageSize, spriteSheet);
    if (!clipData) return std::unexpected(clipData.error());
    const std::vector<std::byte> encoded = animation::encodeKeyframeClip(*clipData);
    if (auto check = animation::decodeKeyframeClipBinary(encoded, clip.view()); !check || *check != *clipData) {
        return makeError(ErrorCode::InvalidState,
                         concat(clip.view(), ": the compiled clip does not decode to the same clip",
                                check ? "" : concat(" (", check.error().message, ")")));
    }

    Record record;
    record.key = key;
    record.output = Sha256::of(std::span<const std::byte>(encoded));
    for (const AssetPath& sheetPath : clipData->spriteSheets) {
        auto sheet = library.loadSpriteSheet(sheetPath);
        if (!sheet) return std::unexpected(sheet.error());
        record.sheets.push_back({sheetPath, sheetDigest(**sheet)});
    }
    for (const AssetPath& image : clipData->images) {
        auto size = library.imageSize(image);
        if (!size) return std::unexpected(size.error());
        record.images.push_back({image, *size});
    }
    if (auto status = writeAtomically(outputFile, encoded); !status) {
        return makeError(status.error().code, concat(clip.view(), ": writing the compiled clip: ", status.error().message));
    }
    if (auto status = writeAtomically(recordFile, encodeRecord(record)); !status) {
        return makeError(status.error().code, concat(clip.view(), ": writing its cache record: ", status.error().message));
    }
    ++report_.converted;
    report_.convertedClips.push_back(clip);
    return std::move(*clipData);
}

} // namespace schuimm::adventure

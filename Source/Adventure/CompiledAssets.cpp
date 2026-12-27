#include "Adventure/CompiledAssets.h"

#include "Adventure/GameOutput.h"
#include "Resource/GameArchive.h"

#include "Adventure/GameRecords.h"
#include "Adventure/RuntimeManifest.h"
#include "Animation/AnimationRecords.h"
#include "Animation/AnimationResourceLoader.h"
#include "Animation/KeyframeClipBinary.h"
#include "Animation/KeyframeClipLoader.h"
#include "Animation/RigLoader.h"
#include "Animation/SpriteSheetLoader.h"
#include "Room/ActorRecords.h"
#include "Room/RoomResourceLoader.h"
#include "Room/SceneRecords.h"
#include "Core/Common/BinaryIO.h"
#include "Core/Common/Sha256.h"
#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"

#include <algorithm>
#include <concepts>
#include <optional>
#include <utility>

namespace schuimm::adventure {

struct CompiledAssetCache::Kind {
    std::string_view label; // In the reuse key: "schuimm compiled keyframe clip", ...
    std::uint32_t compilerVersion;
    std::uint16_t formatMajor;
    std::uint16_t formatMinor;
    std::uint64_t maxOutputBytes;
    std::string_view what; // In messages: "compiled clip", ...
};

struct CompiledAssetCache::Record {
    struct Sheet {
        AssetPath path;
        Sha256Digest digest{};
    };
    struct Image {
        AssetPath path;
        Extent2D size{};
    };
    Sha256Digest key{};
    Sha256Digest output{};
    std::vector<Sheet> sheets; // Rigs, animation resources and keyframe clips.
    std::vector<Image> images; // Spritesheets (their pages), rigs, animation resources and keyframe clips.
};

namespace {

using Kind = CompiledAssetCache::Kind;
using Record = CompiledAssetCache::Record;

constexpr Kind sheetKind{"schuimm compiled spritesheet", spriteSheetCompilerVersion,
                         animation::compiledSpriteSheetFormatMajor, animation::compiledSpriteSheetFormatMinor,
                         animation::maxCompiledAnimationBytes, "compiled spritesheet"};
constexpr Kind animationKind{"schuimm compiled animation resource", animationCompilerVersion,
                             animation::compiledAnimationFormatMajor, animation::compiledAnimationFormatMinor,
                             animation::maxCompiledAnimationBytes, "compiled animation resource"};
constexpr Kind rigKind{"schuimm compiled rig", rigCompilerVersion, animation::compiledRigFormatMajor,
                       animation::compiledRigFormatMinor, animation::maxCompiledAnimationBytes, "compiled rig"};
constexpr Kind clipKind{"schuimm compiled keyframe clip", clipCompilerVersion, animation::compiledClipFormatMajor,
                        animation::compiledClipFormatMinor, animation::maxCompiledClipBytes, "compiled clip"};
constexpr Kind roomKind{"schuimm compiled room", roomCompilerVersion, room::compiledRoomFormatMajor,
                        room::compiledRoomFormatMinor, room::maxCompiledSceneBytes, "compiled room"};
constexpr Kind interfaceKind{"schuimm compiled interface", interfaceCompilerVersion, room::compiledInterfaceFormatMajor,
                             room::compiledInterfaceFormatMinor, room::maxCompiledSceneBytes, "compiled interface"};

constexpr Kind actorKind{"schuimm compiled actor", actorCompilerVersion, room::compiledActorFormatMajor,
                         room::compiledActorFormatMinor, room::maxCompiledActorBytes, "compiled actor"};
constexpr Kind itemKind{"schuimm compiled item", itemCompilerVersion, compiledItemFormatMajor, compiledItemFormatMinor,
                        maxCompiledGameBytes, "compiled item"};
constexpr Kind gameKind{"schuimm compiled game", gameCompilerVersion, compiledGameFormatMajor, compiledGameFormatMinor,
                        maxCompiledGameBytes, "compiled game"};

constexpr char recordMagic[4] = {'S', 'C', 'A', 'R'};
constexpr std::uint16_t recordVersion = 1;
constexpr std::uint64_t maxSourceBytes = 16u << 20;
constexpr std::uint64_t maxRecordBytes = 16u << 20;
constexpr std::size_t maxRecordPathBytes = 4096;
// The options that change a converted resource. None yet: -O0/-O1 change the bytecode only.
constexpr std::string_view resourceOptions = "";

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

Sha256Digest reuseKey(const Kind& kind, const AssetPath& source, std::span<const std::byte> bytes)
{
    ByteWriter key;
    key.string(kind.label);
    key.u32(kind.compilerVersion);
    key.u16(kind.formatMajor);
    key.u16(kind.formatMinor);
    key.string(resourceOptions);
    key.string(source.view());
    writeDigest(key, Sha256::of(bytes));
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

std::vector<std::byte> encodeRecord(const CompiledAssetCache::Record& record)
{
    ByteWriter out;
    for (const char c : recordMagic) out.u8(static_cast<std::uint8_t>(c));
    out.u16(recordVersion);
    writeDigest(out, record.key);
    writeDigest(out, record.output);
    out.u32(static_cast<std::uint32_t>(record.sheets.size()));
    for (const auto& sheet : record.sheets) {
        out.string(sheet.path.view());
        writeDigest(out, sheet.digest);
    }
    out.u32(static_cast<std::uint32_t>(record.images.size()));
    for (const auto& image : record.images) {
        out.string(image.path.view());
        out.i32(image.size.width);
        out.i32(image.size.height);
    }
    return out.take();
}

// Nothing for a damaged or foreign record: the clip is then simply converted again.
std::optional<CompiledAssetCache::Record> decodeRecord(std::span<const std::byte> data)
{
    ByteReader in(data);
    for (const char c : recordMagic) {
        std::uint8_t byte = 0;
        if (!in.u8(byte) || byte != static_cast<std::uint8_t>(c)) return std::nullopt;
    }
    std::uint16_t version = 0;
    CompiledAssetCache::Record record;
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

// The dependencies of a resource with resolved sprites: each spritesheet by its resolved digest,
// each image by its header size.
Status addSpriteDependencies(room::ActorLibrary& library, std::span<const AssetPath> sheets,
                             std::span<const AssetPath> images, Record& record)
{
    for (const AssetPath& sheetPath : sheets) {
        auto sheet = library.loadSpriteSheet(sheetPath);
        if (!sheet) return std::unexpected(sheet.error());
        record.sheets.push_back({sheetPath, sheetDigest(**sheet)});
    }
    for (const AssetPath& image : images) {
        auto size = library.imageSize(image);
        if (!size) return std::unexpected(size.error());
        record.images.push_back({image, *size});
    }
    return {};
}

bool spriteDependenciesCurrent(room::ActorLibrary& library, const Record& record)
{
    for (const auto& dependency : record.sheets) {
        auto sheet = library.loadSpriteSheet(dependency.path);
        if (!sheet || sheetDigest(**sheet) != dependency.digest) return false;
    }
    for (const auto& dependency : record.images) {
        auto size = library.imageSize(dependency.path);
        if (!size || size->width != dependency.size.width || size->height != dependency.size.height) return false;
    }
    return true;
}

// The distinct page images of a sheet, sorted.
std::vector<AssetPath> pageImages(const animation::SpriteSheet& sheet)
{
    std::vector<AssetPath> images;
    for (const auto& page : sheet.pages) images.push_back(page.image);
    std::sort(images.begin(), images.end());
    images.erase(std::unique(images.begin(), images.end()), images.end());
    return images;
}

bool exists(const std::string& file)
{
    return fs::linkInfo(file).has_value();
}

// A directory itself, not a link to one (nor, on Windows, a junction: linkInfo reports every
// reparse point as a link).
bool isRealDirectory(const std::string& path)
{
    const auto info = fs::linkInfo(path);
    return info && info->type == fs::FileType::Directory;
}

// Every file below `directory`, by its path relative to `prefix` ('/'-separated), in sorted order.
Status listFiles(const std::string& directory, const std::string& prefix, std::vector<std::string>& files)
{
    auto entries = fs::listDirectory(directory);
    if (!entries) return std::unexpected(entries.error());
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string relative = prefix.empty() ? entry.name : concat(prefix, "/", entry.name);
        const auto info = fs::linkInfo(path::join(directory, entry.name));
        if (info && info->type == fs::FileType::Directory) {
            if (auto status = listFiles(path::join(directory, entry.name), relative, files); !status) return status;
        } else {
            files.push_back(relative);
        }
    }
    return {};
}

// Removes `directory` and everything below it. A link (or junction), at the top or below, is
// removed as the link, never what it points to; a file is removed as the file.
Status removeTree(const std::string& directory)
{
    if (!isRealDirectory(directory)) return fs::remove(directory);
    auto entries = fs::listDirectory(directory);
    if (!entries) return std::unexpected(entries.error());
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string file = path::join(directory, entry.name);
        // listDirectory follows links; a linked directory is removed as the link.
        const auto info = fs::linkInfo(file);
        if (info && info->type == fs::FileType::Directory) {
            if (auto status = removeTree(file); !status) return status;
        } else if (auto status = fs::remove(file); !status) {
            return status;
        }
    }
    return fs::remove(directory);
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
    , objects_(path::join(directory_, "Objects"))
    , records_(path::join(directory_, "Records"))
    , output_(path::join(directory_, "Output"))
{
}

Result<CompiledAssetCache> CompiledAssetCache::open(std::string_view directory)
{
    if (!path::isAbsolute(directory)) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("the compiled asset directory '", directory, "' is not an absolute path"));
    }
    CompiledAssetCache cache(path::normalise(directory));
    const auto failed = [](const Error& error) { return makeError(error.code, concat("compiled assets: ", error.message)); };
    for (const std::string* folder : {&cache.objects_, &cache.records_}) {
        if (auto status = fs::createDirectories(*folder); !status) return failed(status.error());
    }
    // An interrupted publish: between the two renames the old output is DIR/Output.old.
    const std::string next = concat(cache.output_, ".next");
    const std::string old = concat(cache.output_, ".old");
    if (!exists(cache.output_) && isRealDirectory(old)) {
        if (auto status = fs::rename(old, cache.output_); !status) return failed(status.error());
    }
    for (const std::string* leftover : {&next, &old}) {
        if (!exists(*leftover)) continue;
        if (auto status = removeTree(*leftover); !status) return failed(status.error());
    }
    return cache;
}

Status CompiledAssetCache::prepare(const AssetLocator& sources, const AssetPath& game, const GameManifest& manifest,
                                   std::span<const std::byte> program)
{
    const auto failed = [](const Error& error) { return makeError(error.code, concat("compiled assets: ", error.message)); };
    abandon();
    report_.published = false;
    report_.leftover = false;
    report_.archivePublished = false;
    report_.archiveBytes = 0;
    report_.archiveFingerprint = 0;
    report_.changedFiles.clear();
    report_.removedFiles.clear();
    report_.outputFiles = 0;
    if (exists(output_) && !isRealDirectory(output_)) {
        return makeError(ErrorCode::InvalidState, concat("compiled assets: ", output_,
                                                         " is a link (or not a directory); remove it and build again"));
    }
    // The plan first: every file and where it goes, checked as a whole.
    std::map<AssetPath, AssetPath> objects; // Source -> compiled path, this build.
    for (const auto& [compiled, source] : outputs_) objects.emplace(source, compiled);
    auto plan = planGameOutput(manifest, game, objects);
    if (!plan) return std::unexpected(plan.error());
    std::map<AssetPath, const ManifestEntry*> entries;
    for (const ManifestEntry& entry : manifest.entries) entries.emplace(entry.path, &entry);

    // Each file's bytes (read now; a game's media fit in memory for the build), by output path.
    std::map<std::string, std::vector<std::byte>> files;
    for (const GameOutputFile& file : *plan) {
        std::vector<std::byte> bytes;
        switch (file.source) {
        case GameOutputSource::Object: {
            auto read = fs::readFile(path::join(objects_, file.path), maxManifestFileBytes);
            if (!read) return failed(read.error());
            bytes = std::move(*read);
            break;
        }
        case GameOutputSource::RuntimeManifest: bytes = encodeRuntimeManifest(manifest); break;
        case GameOutputSource::Program:
        case GameOutputSource::Media: {
            if (file.source == GameOutputSource::Program) {
                bytes.assign(program.begin(), program.end());
            } else {
                auto read = sources.readBytes(file.input, maxManifestFileBytes);
                if (!read) return std::unexpected(read.error());
                bytes = std::move(*read);
            }
            if (Sha256::of(std::span<const std::byte>(bytes)) != entries.at(file.input)->digest) {
                return makeError(ErrorCode::InvalidData,
                                 concat(file.input.view(), ": changed while the game was being built; build again"));
            }
            break;
        }
        }
        files.emplace(file.path, std::move(bytes));
    }

    // Against the previous output: what is new or changed, and what is gone.
    std::vector<std::string> previous;
    if (exists(output_)) {
        if (auto status = listFiles(output_, {}, previous); !status) return failed(status.error());
    }
    for (const auto& [file, bytes] : files) {
        auto existing = fs::readFile(path::join(output_, file), maxManifestFileBytes);
        if (!existing || *existing != bytes) report_.changedFiles.push_back(file);
    }
    for (const std::string& file : previous) {
        if (!files.contains(file)) report_.removedFiles.push_back(file);
    }
    report_.outputFiles = files.size();

    // The same files as one archive, written by commit() when it differs from the file there.
    if (!archive_.empty()) {
        std::vector<GameArchiveInput> inputs;
        inputs.reserve(files.size());
        for (const auto& [file, bytes] : files) {
            auto asset = AssetPath::parse(file);
            if (!asset) return std::unexpected(asset.error());
            inputs.push_back({std::move(*asset), bytes});
        }
        auto encoded = encodeGameArchive(inputs);
        if (!encoded) return failed(encoded.error());
        report_.archiveBytes = encoded->size();
        report_.archiveFingerprint = fnv1a64({reinterpret_cast<const char*>(encoded->data()), encoded->size()});
        auto existing = fs::readFile(archive_, encoded->size() + 1);
        if (!existing || *existing != *encoded) pendingArchive_ = std::move(*encoded);
    }
    if (exists(output_) && report_.changedFiles.empty() && report_.removedFiles.empty()) return {};

    // The complete new output beside the old one.
    const std::string next = concat(output_, ".next");
    for (const std::string& leftover : {next, concat(output_, ".old")}) {
        if (!exists(leftover)) continue;
        if (auto status = removeTree(leftover); !status) return failed(status.error());
    }
    for (const auto& [file, bytes] : files) {
        if (auto status = writeAtomically(path::join(next, file), bytes); !status) {
            (void)removeTree(next);
            return failed(status.error());
        }
    }
    pending_ = true;
    return {};
}

Status CompiledAssetCache::publishArchive(std::string_view file)
{
    if (!path::isAbsolute(file)) {
        return makeError(ErrorCode::InvalidArgument, concat("the game archive '", file, "' is not an absolute path"));
    }
    archive_ = path::normalise(file);
    return {};
}

Status CompiledAssetCache::commit()
{
    if (auto status = commitOutput(); !status) {
        pendingArchive_.reset();
        return status;
    }
    if (pendingArchive_) {
        std::vector<std::byte> bytes = std::move(*pendingArchive_);
        pendingArchive_.reset();
        if (auto status = writeAtomically(archive_, bytes); !status) {
            return makeError(status.error().code, concat("compiled assets: game archive: ", status.error().message));
        }
        report_.archivePublished = true;
    }
    return {};
}

Status CompiledAssetCache::commitOutput()
{
    if (!pending_) return {};
    pending_ = false;
    const auto failed = [](const Error& error) { return makeError(error.code, concat("compiled assets: ", error.message)); };
    const std::string next = concat(output_, ".next");
    const std::string old = concat(output_, ".old");
    if (!isRealDirectory(next)) {
        return makeError(ErrorCode::InvalidState, concat("compiled assets: the prepared output ", next, " is gone"));
    }
    const bool hadOutput = exists(output_);
    if (hadOutput) {
        if (!isRealDirectory(output_)) {
            (void)removeTree(next);
            return makeError(ErrorCode::InvalidState, concat("compiled assets: ", output_,
                                                             " is a link (or not a directory); remove it and build again"));
        }
        if (auto status = fs::rename(output_, old); !status) {
            (void)removeTree(next);
            return failed(status.error());
        }
    }
    if (auto status = fs::rename(next, output_); !status) {
        if (hadOutput) (void)fs::rename(old, output_);
        (void)removeTree(next);
        return failed(status.error());
    }
    report_.published = true;
    // The new output is in place: the old one's removal is cleanup, finished by open() if needed.
    if (hadOutput && !removeTree(old)) report_.leftover = true;
    return {};
}

void CompiledAssetCache::abandon() noexcept
{
    pendingArchive_.reset();
    const std::string next = concat(output_, ".next");
    if (exists(next)) (void)removeTree(next);
    pending_ = false;
}

void CompiledAssetCache::count(const AssetPath& source, bool converted)
{
    if (!counted_.insert(source).second) return;
    if (onResource) onResource(source, converted);
    if (converted) {
        ++report_.converted;
        report_.convertedAssets.push_back(source);
    } else {
        ++report_.reused;
    }
}

// decode(bytes) -> Result<T>: the output; convert(bytes) -> Result<T>: the JSON loader;
// encode(T) -> bytes; dependencies(T, Record&) -> Status: what the conversion read;
// current(const Record&) -> bool: whether those dependencies are unchanged; validate(T) -> Status:
// the build's checks against other files, on reused and converted resources alike (before
// anything is written).
template <class T, class Decode, class Convert, class Encode, class Dependencies, class Current, class Validate>
Result<T> CompiledAssetCache::compile(const Kind& kind, const AssetLocator& sources, const AssetPath& source,
                                      const Result<AssetPath>& output, Decode decode, Convert convert, Encode encode,
                                      Dependencies dependencies, Current current, Validate validate)
{
    if (!output) return std::unexpected(output.error());
    if (const auto [claimed, inserted] = outputs_.try_emplace(*output, source); !inserted && claimed->second != source) {
        return makeError(ErrorCode::InvalidData, concat(source.view(), ": its ", kind.what, " '", output->view(),
                                                        "' is also the compiled file of '", claimed->second.view(),
                                                        "'; rename one of them"));
    }
    const std::string outputFile = path::join(objects_, output->view());
    const std::string recordFile = path::join(records_, concat(source.view(), ".record"));

    auto bytes = sources.readBytes(source, maxSourceBytes);
    if (!bytes) {
        failure_ = bytes.error();
        failure_->location.asset = source.string();
        return std::unexpected(*failure_);
    }
    if (onSource) onSource(source, fnv1a64({reinterpret_cast<const char*>(bytes->data()), bytes->size()}));
    const Sha256Digest key = reuseKey(kind, source, *bytes);

    // Reuse: the same key, the same dependencies and an intact output.
    const auto reuse = [&]() -> std::optional<T> {
        auto recordBytes = fs::readFile(recordFile, maxRecordBytes);
        if (!recordBytes) return std::nullopt;
        const auto record = decodeRecord(*recordBytes);
        if (!record || record->key != key || !current(*record)) return std::nullopt;
        auto stored = fs::readFile(outputFile, kind.maxOutputBytes);
        if (!stored || Sha256::of(std::span<const std::byte>(*stored)) != record->output) return std::nullopt;
        auto decoded = decode(std::span<const std::byte>(*stored), source.view());
        if (!decoded) return std::nullopt;
        return std::move(*decoded);
    };
    if (auto reused = reuse()) {
        if (auto status = validate(*reused); !status) return std::unexpected(status.error());
        count(source, false);
        return std::move(*reused);
    }

    // Convert: the JSON loader validates and reports source fields.
    auto value = convert(std::span<const std::byte>(*bytes));
    if (!value) {
        if (!failure_) {
            failure_ = value.error();
            auto& at = failure_->location;
            at.asset = source.string();
            at.revision = fnv1a64({reinterpret_cast<const char*>(bytes->data()), bytes->size()});
        }
        return std::unexpected(*failure_);
    }
    if (auto status = validate(*value); !status) return std::unexpected(status.error());
    const std::vector<std::byte> encoded = encode(*value);
    // Resources with resolved references (actors) compare by what is stored: their encoding.
    const auto same = [&](const T& decoded) {
        if constexpr (std::equality_comparable<T>) return decoded == *value;
        else return encode(decoded) == encoded;
    };
    if (auto check = decode(std::span<const std::byte>(encoded), source.view()); !check || !same(*check)) {
        return makeError(ErrorCode::InvalidState,
                         concat(source.view(), ": the ", kind.what, " does not decode to the same resource",
                                check ? "" : concat(" (", check.error().message, ")")));
    }
    Record record;
    record.key = key;
    record.output = Sha256::of(std::span<const std::byte>(encoded));
    if (auto status = dependencies(*value, record); !status) return std::unexpected(status.error());
    if (auto status = writeAtomically(outputFile, encoded); !status) {
        return makeError(status.error().code, concat(source.view(), ": writing the ", kind.what, ": ", status.error().message));
    }
    if (auto status = writeAtomically(recordFile, encodeRecord(record)); !status) {
        return makeError(status.error().code, concat(source.view(), ": writing its cache record: ", status.error().message));
    }
    count(source, true);
    return value;
}

GameResourceSources CompiledAssetCache::sources(const AssetLocator& sources)
{
    const auto noDependencies = [](const auto&, Record&) -> Status { return {}; };
    const auto unchanged = [](const Record&) { return true; };
    const auto valid = [](const auto&) -> Status { return {}; };

    GameResourceSources out;
    const auto current = [](room::ActorLibrary& library) {
        return [&library](const Record& record) { return spriteDependenciesCurrent(library, record); };
    };
    const auto library = [](room::ActorLibrary& actors) {
        return std::pair<animation::ImageSizeFunction, animation::SpriteSheetFunction>{
            [&actors](const AssetPath& image) { return actors.imageSize(image); },
            [&actors](const AssetPath& sheet) { return actors.loadSpriteSheet(sheet); }};
    };
    out.spriteSheets = [this, &sources, valid, current](const AssetPath& sheet, room::ActorLibrary& actors) {
        const animation::ImageSizeFunction imageSize = [&actors](const AssetPath& image) { return actors.imageSize(image); };
        return compile<animation::SpriteSheet>(
            sheetKind, sources, sheet, animation::compiledSpriteSheetPath(sheet), animation::decodeSpriteSheetRecord,
            [&](std::span<const std::byte> bytes) { return animation::decodeSpriteSheet(bytes, sheet.view(), imageSize); },
            animation::encodeSpriteSheetRecord,
            [&actors](const animation::SpriteSheet& value, Record& record) {
                const std::vector<AssetPath> images = pageImages(value);
                return addSpriteDependencies(actors, {}, images, record);
            },
            current(actors), valid);
    };
    out.animations = [this, &sources, valid, current, library](const AssetPath& resource, room::ActorLibrary& actors) {
        const auto [imageSize, spriteSheet] = library(actors);
        return compile<animation::AnimationResource>(
            animationKind, sources, resource, animation::compiledAnimationPath(resource), animation::decodeAnimationRecord,
            [&](std::span<const std::byte> bytes) {
                return animation::decodeAnimationResource(bytes, resource.view(), imageSize, spriteSheet);
            },
            animation::encodeAnimationRecord,
            [&actors](const animation::AnimationResource& value, Record& record) {
                return addSpriteDependencies(actors, value.spriteSheets, value.images, record);
            },
            current(actors), valid);
    };
    out.rigs = [this, &sources, valid, current, library](const AssetPath& rig, room::ActorLibrary& actors) {
        const auto [imageSize, spriteSheet] = library(actors);
        return compile<animation::Rig>(
            rigKind, sources, rig, animation::compiledRigPath(rig), animation::decodeRigRecord,
            [&](std::span<const std::byte> bytes) { return animation::decodeRig(bytes, rig.view(), imageSize, spriteSheet); },
            animation::encodeRigRecord,
            [&actors](const animation::Rig& value, Record& record) {
                return addSpriteDependencies(actors, value.spriteSheets, value.images, record);
            },
            current(actors), valid);
    };
    out.clips = [this, &sources, valid, current, library](const AssetPath& clip, room::ActorLibrary& actors) {
        const auto [imageSize, spriteSheet] = library(actors);
        return compile<animation::KeyframeClip>(
            clipKind, sources, clip, animation::compiledClipPath(clip), animation::decodeKeyframeClipBinary,
            [&](std::span<const std::byte> bytes) {
                return animation::decodeKeyframeClip(bytes, clip.view(), imageSize, spriteSheet);
            },
            animation::encodeKeyframeClip,
            [&actors](const animation::KeyframeClip& value, Record& record) {
                return addSpriteDependencies(actors, value.spriteSheets, value.images, record);
            },
            current(actors), valid);
    };
    out.rooms = [this, &sources, noDependencies, unchanged](const AssetPath& room) {
        return compile<room::RoomResource>(
            roomKind, sources, room, room::compiledRoomPath(room), room::decodeRoomRecord,
            [&room](std::span<const std::byte> bytes) { return room::decodeRoomResource(bytes, room.view()); },
            room::encodeRoomRecord, noDependencies, unchanged,
            [&](const room::RoomResource& value) { return room::verifyRoomAssets(value, sources, room.view()); });
    };
    out.interfaces = [this, &sources, noDependencies, unchanged, valid](const AssetPath& scene) {
        return compile<room::InterfaceResource>(
            interfaceKind, sources, scene, room::compiledInterfacePath(scene), room::decodeInterfaceRecord,
            [&scene](std::span<const std::byte> bytes) { return room::decodeInterfaceResource(bytes, scene.view()); },
            room::encodeInterfaceRecord, noDependencies, unchanged, valid);
    };
    // Actors store their references by name and path; decoding resolves them through the library
    // (so through these sources), which also binds every clip to the rig on each build.
    out.actors = [this, &sources, noDependencies, unchanged, valid](const AssetPath& actor, room::ActorLibrary& actors) {
        const room::AnimationResolver animations = [&actors](const AssetPath& resource) { return actors.loadAnimation(resource); };
        const room::RigResolvers rigs{[&actors](const AssetPath& rig) { return actors.loadRig(rig); },
                                      [&actors](const AssetPath& clip) { return actors.loadKeyframeClip(clip); }};
        return compile<room::ActorResource>(
            actorKind, sources, actor, room::compiledActorPath(actor),
            [&](std::span<const std::byte> bytes, std::string_view name) { return room::decodeActorRecord(bytes, name, animations, rigs); },
            [&](std::span<const std::byte> bytes) { return room::decodeActorResource(bytes, actor.view(), animations, rigs); },
            room::encodeActorRecord, noDependencies, unchanged, valid);
    };
    out.items = [this, &sources, noDependencies, unchanged, valid](const AssetPath& item) {
        return compile<ItemDefinition>(
            itemKind, sources, item, compiledItemPath(item), decodeItemRecord,
            [&item](std::span<const std::byte> bytes) { return decodeItemDefinition(bytes, item.view()); }, encodeItemRecord,
            noDependencies, unchanged, valid);
    };
    out.game = [this, &sources, noDependencies, unchanged, valid](const AssetPath& game) {
        return compile<GameResource>(
            gameKind, sources, game, compiledGamePath(game), decodeGameRecord,
            [&game](std::span<const std::byte> bytes) { return decodeGameResource(bytes, game.view()); }, encodeGameRecord,
            noDependencies, unchanged, valid);
    };
    return out;
}

} // namespace schuimm::adventure

#include "Adventure/SaveRepository.h"

#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/Path.h"

#include <algorithm>
#include <cctype>

namespace schuimm::adventure {

namespace {

Status checkId(std::string_view id)
{
    if (isValidSaveId(id)) return {};
    return makeError(ErrorCode::InvalidArgument,
                     concat("'", id, "' is not a save identifier (1 to 64 of a-z, 0-9, '_' and '-', not a reserved device name)"));
}

// The file of a save, which must be a regular file of its own: never followed through a link.
Result<std::uint64_t> regularFileSize(const std::string& path, std::string_view id)
{
    auto info = fs::linkInfo(path);
    if (!info) {
        if (info.error().code == ErrorCode::NotFound) return makeError(ErrorCode::NotFound, concat("there is no save '", id, "'"));
        return std::unexpected(info.error());
    }
    if (info->type != fs::FileType::Regular) {
        return makeError(ErrorCode::InvalidArgument, concat("the save file '", path, "' is not a regular file"));
    }
    return info->size;
}

Result<std::vector<std::byte>> readSection(const std::string& path, const SaveSection& section)
{
    return fs::readFileRange(path, section.offset, section.length);
}

struct Opened {
    SaveHeader header;
    SaveMetadata metadata;
};

// The header and metadata of a file, with its id checked against `id`.
Result<Opened> open(const std::string& path, std::string_view id)
{
    auto size = regularFileSize(path, id);
    if (!size) return std::unexpected(size.error());
    auto headerBytes = fs::readFileRange(path, 0, saveHeaderSize);
    if (!headerBytes) return std::unexpected(headerBytes.error());
    auto header = readSaveHeader(*headerBytes, *size);
    if (!header) return std::unexpected(header.error());
    auto section = readSection(path, header->metadata);
    if (!section) return std::unexpected(section.error());
    auto metadata = readSaveMetadata(*header, *section);
    if (!metadata) return std::unexpected(metadata.error());
    if (metadata->id != id) {
        return makeError(ErrorCode::InvalidData, concat("save file damaged: '", path, "' holds the save '", metadata->id, "'"));
    }
    return Opened{*header, std::move(*metadata)};
}

std::unexpected<Error> about(std::string_view id, const Error& error)
{
    return std::unexpected(Error{error.code, concat("save '", id, "': ", error.message)});
}

} // namespace

Result<std::string> SaveRepository::defaultDirectory(std::string_view gameId)
{
    std::string lower(gameId);
    std::ranges::transform(lower, lower.begin(), [](char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); });
    if (!isValidSaveId(lower)) {
        return makeError(ErrorCode::InvalidArgument, concat("the game id '", gameId, "' cannot name a save directory"));
    }
    auto base = fs::userDataDirectory();
    if (!base) return std::unexpected(base.error());
    return path::join(*base, concat(gameId, "/Saves"));
}

SaveRepository::SaveRepository(std::string directory, Hooks hooks) : directory_(path::normalise(directory)), hooks_(std::move(hooks))
{
    if (!hooks_.now) hooks_.now = steadyNow;
}

SaveRepository::Timed::Timed(const SaveRepository& repository) : repository_(repository)
{
    if (repository_.depth_++ == 0) start_ = repository_.hooks_.now();
    if (repository_.hooks_.duringOperation) repository_.hooks_.duringOperation();
}

SaveRepository::Timed::~Timed()
{
    if (--repository_.depth_ != 0 || !repository_.observer_) return;
    const std::chrono::nanoseconds spent = repository_.hooks_.now() - start_;
    repository_.observer_(std::max(spent, std::chrono::nanoseconds{0}));
}

std::string SaveRepository::pathOf(std::string_view id) const { return path::join(directory_, concat(id, saveFileExtension)); }

Result<SaveRepository::Written> SaveRepository::write(const SaveMetadata& metadata, std::span<const std::byte> thumbnailPng,
                                                      const SessionSnapshot& snapshot)
{
    const Timed timed(*this);
    if (auto status = checkId(metadata.id); !status) return std::unexpected(status.error());
    const std::string path = pathOf(metadata.id);
    // Never replace a link (whose target may lie elsewhere) or anything that is not a save file.
    if (auto info = fs::linkInfo(path); info && info->type != fs::FileType::Regular) {
        return makeError(ErrorCode::InvalidArgument, concat("cannot save over '", path, "': it is not a regular file"));
    }
    auto bytes = writeSaveContainer(metadata, thumbnailPng, snapshot);
    if (!bytes) return about(metadata.id, bytes.error());
    if (auto status = fs::createDirectories(directory_); !status) return about(metadata.id, status.error());

    fs::AtomicWriteOptions options;
    options.temporaryPrefix = concat(".", metadata.id, saveFileExtension, ".tmp-");
    options.beforeStep = hooks_.beforeWriteStep;
    // The closed file must read back byte for byte before it replaces the old one.
    options.verify = [&](std::string_view temporary) -> Status {
        auto onDisk = fs::readFile(temporary, bytes->size());
        if (!onDisk) return std::unexpected(onDisk.error());
        if (*onDisk != *bytes) return makeError(ErrorCode::IoFailure, "the written save file reads back differently");
        return {};
    };
    auto outcome = fs::writeFileAtomically(path, *bytes, options);
    if (!outcome) return about(metadata.id, outcome.error());
    return Written{std::move(outcome->durabilityWarning)};
}

Result<SaveMetadata> SaveRepository::readMetadata(std::string_view id) const
{
    const Timed timed(*this);
    if (auto status = checkId(id); !status) return std::unexpected(status.error());
    auto opened = open(pathOf(id), id);
    if (!opened) return about(id, opened.error());
    return std::move(opened->metadata);
}

Result<std::optional<Image>> SaveRepository::readThumbnail(std::string_view id) const
{
    const Timed timed(*this);
    if (auto status = checkId(id); !status) return std::unexpected(status.error());
    const std::string path = pathOf(id);
    auto opened = open(path, id);
    if (!opened) return about(id, opened.error());
    if (!opened->header.hasThumbnail) return std::optional<Image>{};
    auto section = readSection(path, opened->header.thumbnail);
    if (!section) return about(id, section.error());
    auto image = readSaveThumbnail(opened->header, *section);
    if (!image) return about(id, image.error());
    return std::optional<Image>(std::move(*image));
}

Result<SessionSnapshot> SaveRepository::readSnapshot(std::string_view id) const { return readSnapshotChecked(id, nullptr); }

Result<SessionSnapshot> SaveRepository::readSnapshot(std::string_view id, const SnapshotCompatibility& expected) const
{
    return readSnapshotChecked(id, &expected);
}

Result<SessionSnapshot> SaveRepository::readSnapshotChecked(std::string_view id, const SnapshotCompatibility* expected) const
{
    const Timed timed(*this);
    if (auto status = checkId(id); !status) return std::unexpected(status.error());
    const std::string path = pathOf(id);
    auto opened = open(path, id);
    if (!opened) return about(id, opened.error());
    if (expected != nullptr) {
        // Before anything large is read: the header's versions, then the game the save is for.
        if (auto versions = checkSaveVersions(opened->header); !versions) return about(id, versions.error());
        if (auto status = checkCompatibility(*expected, opened->metadata.compatibility); !status) return about(id, status.error());
    }
    auto section = readSection(path, opened->header.snapshot);
    if (!section) return about(id, section.error());
    auto snapshot = readSaveSnapshot(opened->header, *section, opened->metadata);
    if (!snapshot) return about(id, snapshot.error());
    return snapshot;
}

Result<SaveCatalogue> SaveRepository::list() const
{
    const Timed timed(*this);
    SaveCatalogue catalogue;
    auto entries = fs::listDirectory(directory_);
    if (!entries) {
        // No directory yet: no saves. Something else in its place is an error.
        if (entries.error().code == ErrorCode::NotFound && !fs::linkInfo(directory_)) return catalogue;
        if (entries.error().code == ErrorCode::NotFound) {
            return makeError(ErrorCode::InvalidState, concat("'", directory_, "' is not a directory"));
        }
        return std::unexpected(entries.error());
    }
    for (const fs::DirectoryEntry& entry : *entries) {
        const std::string_view name = entry.name;
        if (!name.ends_with(saveFileExtension)) continue;
        const std::string_view id = name.substr(0, name.size() - saveFileExtension.size());
        if (!isValidSaveId(id)) continue; // Not a save's name (temporary files start with '.').
        auto metadata = readMetadata(id);
        if (!metadata) {
            catalogue.skipped.push_back(metadata.error());
            continue;
        }
        catalogue.saves.push_back(std::move(*metadata));
    }
    std::ranges::sort(catalogue.saves, [](const SaveMetadata& a, const SaveMetadata& b) {
        if (a.timestampNanoseconds != b.timestampNanoseconds) return a.timestampNanoseconds > b.timestampNanoseconds;
        return a.id < b.id;
    });
    return catalogue;
}

bool SaveRepository::exists(std::string_view id) const
{
    const Timed timed(*this);
    if (!isValidSaveId(id)) return false;
    auto info = fs::linkInfo(pathOf(id));
    return info && info->type == fs::FileType::Regular;
}

Result<bool> SaveRepository::remove(std::string_view id)
{
    const Timed timed(*this);
    if (auto status = checkId(id); !status) return std::unexpected(status.error());
    const std::string path = pathOf(id);
    auto info = fs::linkInfo(path);
    if (!info) {
        if (info.error().code == ErrorCode::NotFound) return false;
        return about(id, info.error());
    }
    if (info->type != fs::FileType::Regular) {
        return makeError(ErrorCode::InvalidArgument, concat("cannot delete '", path, "': it is not a regular file"));
    }
    if (auto status = fs::remove(path); !status) {
        if (status.error().code == ErrorCode::NotFound) return false; // Deleted meanwhile.
        return about(id, status.error());
    }
    return true;
}

} // namespace schuimm::adventure

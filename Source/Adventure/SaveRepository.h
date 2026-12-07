#pragma once

// The save directory (Documentation/Architecture/SaveFiles.md, "Save repository"): one save
// container per file, named <id>.sav, replaced atomically. No live game: GameSession decides when
// to save and what a loaded snapshot means.

#include "Adventure/SaveContainer.h"
#include "Platform/FileSystem/FileSystem.h"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::adventure {

inline constexpr std::string_view saveFileExtension = ".sav";

// What a directory listing found: the readable saves, newest first (ties by id), and the files
// that look like saves but were skipped, with the reason.
struct SaveCatalogue {
    std::vector<SaveMetadata> saves;
    std::vector<Error> skipped;
};

class SaveRepository {
public:
    struct Hooks {
        // Test seam: called before each step of a write; an error fails the write there.
        std::function<Status(fs::AtomicWriteStep)> beforeWriteStep;
    };

    struct Written {
        std::optional<Error> durabilityWarning; // The save is written; see fs::AtomicWriteOutcome.
    };

    // <user data directory>/<game id>/Saves. InvalidArgument when the game id cannot name a
    // directory on every platform (the save identifier rules, case aside).
    [[nodiscard]] static Result<std::string> defaultDirectory(std::string_view gameId);

    // `directory` is absolute; it is created by the first write.
    explicit SaveRepository(std::string directory, Hooks hooks = {});

    [[nodiscard]] const std::string& directory() const noexcept { return directory_; }
    // The file of a valid save id.
    [[nodiscard]] std::string pathOf(std::string_view id) const;

    // Writes (or replaces) the save metadata.id. The previous file stays intact unless the new
    // one was written, flushed and verified completely.
    [[nodiscard]] Result<Written> write(const SaveMetadata& metadata, std::span<const std::byte> thumbnailPng,
                                        const SessionSnapshot& snapshot);

    // Each reads only the header and its own section(s). NotFound: no such save. InvalidArgument:
    // an invalid id, or <id>.sav is a link, directory or device. InvalidData / Incompatible: as
    // the container's readers, and when the file holds another id than its name.
    [[nodiscard]] Result<SaveMetadata> readMetadata(std::string_view id) const;
    // readThumbnail: nullopt when the save has none.
    [[nodiscard]] Result<std::optional<Image>> readThumbnail(std::string_view id) const;
    [[nodiscard]] Result<SessionSnapshot> readSnapshot(std::string_view id) const;

    // The directory's saves. A missing directory is an empty catalogue.
    [[nodiscard]] Result<SaveCatalogue> list() const;

    // Whether <id>.sav is a regular file (its contents are not read).
    [[nodiscard]] bool exists(std::string_view id) const;

    // Deletes <id>.sav without reading it: true when deleted, false when there was none.
    // Links, directories and devices are refused, never followed.
    [[nodiscard]] Result<bool> remove(std::string_view id);

private:
    std::string directory_;
    Hooks hooks_;
};

} // namespace schuimm::adventure

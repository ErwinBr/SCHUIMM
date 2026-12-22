#pragma once

// File system operations behind one interface for all platforms.
//
//   * Paths are UTF-8 strings. Results use the generic form from Path.h ('/' separators).
//   * The native implementation is chosen at configure time: POSIX on macOS and Linux
//     (Posix/PosixFileSystem.cpp), Win32 wide-character APIs on Windows
//     (Windows/Win32FileSystem.cpp, UTF-8 <-> UTF-16 conversion, long-path prefix).
//   * Every fallible operation returns Result/Status. Error codes are the same on every
//     platform: NotFound, PermissionDenied, AlreadyExists, InvalidArgument (e.g. invalid UTF-8),
//     IoFailure (anything else). Messages name the operation, the path and the OS reason.
//   * Relative paths are passed to the operating system unchanged and therefore resolve against
//     the process's current directory. Engine code passes absolute paths (see
//     Resource/AssetLocator.h); path::makeAbsolute() builds them without consulting the
//     current directory.
//   * No state is kept; all functions may be called from any thread.

#include "Core/Common/Error.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace schuimm::fs {

enum class FileType {
    Regular,
    Directory,
    Link,  // Only from linkInfo(): a symbolic link, or on Windows any reparse point (junctions too).
    Other, // Device, socket, pipe, ...
};

struct FileInfo {
    FileType type = FileType::Other;
    std::uint64_t size = 0; // Bytes; 0 for directories.
};

struct DirectoryEntry {
    std::string name; // File name only, UTF-8.
    FileType type = FileType::Other;
};

// Information about the entry at `path` (symbolic links are followed).
[[nodiscard]] Result<FileInfo> fileInfo(std::string_view path);

// Information about the entry at `path` itself: a link is reported as Link, not followed.
[[nodiscard]] Result<FileInfo> linkInfo(std::string_view path);

// The entries of a directory, without "." and "..", sorted by name (byte-wise).
[[nodiscard]] Result<std::vector<DirectoryEntry>> listDirectory(std::string_view path);

inline constexpr std::uint64_t defaultMaxReadBytes = 1ull << 30; // 1 GiB

// Reads a whole regular file. Fails with InvalidArgument if it is larger than `maxBytes`.
[[nodiscard]] Result<std::vector<std::byte>> readFile(std::string_view path,
                                                      std::uint64_t maxBytes = defaultMaxReadBytes);

// Reads at most `length` bytes starting at `offset` (fewer at the end of the file).
[[nodiscard]] Result<std::vector<std::byte>> readFileRange(std::string_view path, std::uint64_t offset, std::uint64_t length);

// Creates or truncates a file and writes `data` to it.
[[nodiscard]] Status writeFile(std::string_view path, std::span<const std::byte> data);

// The steps of writeFileAtomically, in order. Until Rename the old file at the path is untouched.
enum class AtomicWriteStep { Create, Write, Flush, Close, Verify, Rename, SyncDirectory };

struct AtomicWriteOptions {
    // The temporary file's name is `temporaryPrefix` + random characters, in the target's directory.
    std::string temporaryPrefix = ".tmp-";
    // Checks the closed temporary file before it replaces the target (optional).
    std::function<Status(std::string_view temporaryPath)> verify;
    // Test seam: called before each step; an error fails the write at that step.
    std::function<Status(AtomicWriteStep)> beforeStep;
    // Publish only if the destination is still absent at commit time.
    bool createOnly = false;
};

struct AtomicWriteOutcome {
    // A failure after the file was put in place (the directory sync): the new file is the file at
    // the path, but the replacement may not survive a power loss.
    std::optional<Error> durabilityWarning;
    bool atomic = true; // False for exclusive copy publication.
};

// createOnly on volumes without exclusive rename or hard links uses an
// exclusive verified copy. Readers can observe partial creation. On failure
// inspect the incomplete destination before retrying. Ordinary replacement
// retains the atomic contract below.
// Replaces the file at `path` with `data` so that the path holds either the old or the complete
// new contents, never a mixture: a new temporary file in the same directory is written, flushed
// to the device (F_FULLFSYNC on macOS, fsync elsewhere, FlushFileBuffers on Windows), closed,
// verified and renamed over the target; on POSIX the directory is then synced. On any failure
// before the rename the temporary file is removed and the target is unchanged.
[[nodiscard]] Result<AtomicWriteOutcome> writeFileAtomically(std::string_view path, std::span<const std::byte> data,
                                                             const AtomicWriteOptions& options = {});

// Creates one directory. Unless exclusive, accepts an existing directory; AlreadyExists if a
// non-directory is in the way; NotFound if the parent does not exist.
[[nodiscard]] Status createDirectory(std::string_view path, bool exclusive = false);

// Creates a directory and all missing parents.
[[nodiscard]] Status createDirectories(std::string_view path);

// Removes a file or an empty directory.
[[nodiscard]] Status remove(std::string_view path);

// Renames (moves) a file or directory within one volume. Nothing may be at `to` yet
// (AlreadyExists), NotFound if the source is missing. Native exclusive rename is atomic.
// Without exclusive rename this can copy, verify and retire the original.
// An interrupted operation may leave both paths. Inspect before recovery.
[[nodiscard]] Status rename(std::string_view from, std::string_view to);

// Absolute path of the running executable (on macOS the binary inside the .app bundle).
[[nodiscard]] Result<std::string> executablePath();

// Directory containing the running executable.
[[nodiscard]] Result<std::string> executableDirectory();

// The current user's directory for application data, which need not exist yet:
//   Windows: the Local AppData known folder; macOS: ~/Library/Application Support;
//   Linux: $XDG_DATA_HOME when it is an absolute path, else ~/.local/share.
[[nodiscard]] Result<std::string> userDataDirectory();

} // namespace schuimm::fs

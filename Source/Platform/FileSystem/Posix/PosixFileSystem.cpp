// POSIX implementation of FileSystem.h (macOS and Linux). Paths are passed to the kernel as
// UTF-8 bytes, which both systems treat as the native encoding.

#include "Core/Common/StringBuilder.h"
#include "Platform/FileSystem/Transfer.h"
#include "Platform/FileSystem/FileStamp.h"
#include "Platform/FileSystem/Path.h"

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <random>

#include <dirent.h>
#include <pwd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#include <sysdir.h>
#endif

namespace schuimm::fs {

namespace {

Error systemError(int error, std::string_view operation, std::string_view path)
{
    ErrorCode code = ErrorCode::IoFailure;
    switch (error) {
    case ENOENT:
    case ENOTDIR: code = ErrorCode::NotFound; break;
    case EACCES:
    case EPERM: code = ErrorCode::PermissionDenied; break;
    case EEXIST: code = ErrorCode::AlreadyExists; break;
    default: break;
    }
    return Error{code, concat(operation, " '", path, "': ", std::strerror(error))};
}

FileType typeOf(mode_t mode)
{
    if (S_ISREG(mode)) {
        return FileType::Regular;
    }
    if (S_ISDIR(mode)) {
        return FileType::Directory;
    }
    return FileType::Other;
}

// Closes a file descriptor on scope exit.
class FileDescriptor {
public:
    explicit FileDescriptor(int fd) noexcept : fd_(fd) {}
    ~FileDescriptor()
    {
        if (fd_ >= 0) {
            ::close(fd_);
        }
    }
    FileDescriptor(const FileDescriptor&) = delete;
    FileDescriptor& operator=(const FileDescriptor&) = delete;
    [[nodiscard]] int get() const noexcept { return fd_; }

private:
    int fd_;
};

// Writes all of `data`; retries interrupted and partial writes.
Status writeAll(int fd, std::span<const std::byte> data, std::string_view path)
{
    std::size_t offset = 0;
    while (offset < data.size()) {
        const ssize_t count = ::write(fd, data.data() + offset, data.size() - offset);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(systemError(errno, "cannot write", path));
        }
        offset += static_cast<std::size_t>(count);
    }
    return {};
}

// Flushes a file's data to the device. On macOS fsync only reaches the drive's cache;
// F_FULLFSYNC asks the drive to flush it (file systems that refuse it fall back to fsync).
int syncToDevice(int fd)
{
#if defined(__APPLE__)
    if (::fcntl(fd, F_FULLFSYNC) == 0) {
        return 0;
    }
#endif
    while (::fsync(fd) != 0) {
        if (errno != EINTR) {
            return -1;
        }
    }
    return 0;
}

std::string randomName(std::size_t length)
{
    static constexpr char alphabet[] = "abcdefghijklmnopqrstuvwxyz0123456789";
    std::random_device device;
    std::string name(length, 'x');
    for (char& c : name) {
        c = alphabet[device() % (sizeof(alphabet) - 1)];
    }
    return name;
}

// The home directory: $HOME when it is absolute, else the password database.
Result<std::string> homeDirectory()
{
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] == '/') {
        return std::string(home);
    }
    const passwd* entry = ::getpwuid(::getuid());
    if (entry != nullptr && entry->pw_dir != nullptr && entry->pw_dir[0] == '/') {
        return std::string(entry->pw_dir);
    }
    return makeError(ErrorCode::NotFound, "cannot find the home directory");
}

} // namespace

Result<FileStamp> fileStamp(std::string_view path)
{
    struct stat info {};
    if (::lstat(std::string(path).c_str(), &info) != 0)
        return std::unexpected(systemError(errno, "cannot identify", path));
#ifdef __APPLE__
    const auto time = info.st_mtimespec;
#else
    const auto time = info.st_mtim;
#endif
    return FileStamp{static_cast<std::uint64_t>(info.st_dev), info.st_ino,
                     std::uint64_t(time.tv_sec) * 1000000000 + time.tv_nsec, info.st_nlink};
}

Result<FileInfo> linkInfo(std::string_view path)
{
    const std::string native(path);
    struct stat status {};
    if (::lstat(native.c_str(), &status) != 0) {
        return std::unexpected(systemError(errno, "cannot inspect", path));
    }
    FileInfo info;
    info.type = S_ISLNK(status.st_mode) ? FileType::Link : typeOf(status.st_mode);
    info.size = info.type == FileType::Regular ? static_cast<std::uint64_t>(status.st_size) : 0;
    return info;
}

Result<std::vector<std::byte>> readFileRange(std::string_view path, std::uint64_t offset, std::uint64_t length)
{
    const std::string native(path);
    const FileDescriptor file(::open(native.c_str(), O_RDONLY | O_CLOEXEC));
    if (file.get() < 0) {
        return std::unexpected(systemError(errno, "cannot open file", path));
    }
    struct stat status {};
    if (::fstat(file.get(), &status) != 0) {
        return std::unexpected(systemError(errno, "cannot inspect", path));
    }
    if (!S_ISREG(status.st_mode)) {
        return makeError(ErrorCode::InvalidArgument, concat("cannot read '", path, "': not a regular file"));
    }
    const auto size = static_cast<std::uint64_t>(status.st_size);
    if (offset >= size || offset > static_cast<std::uint64_t>(std::numeric_limits<off_t>::max())) {
        return std::vector<std::byte>();
    }
    std::vector<std::byte> data(static_cast<std::size_t>(std::min(length, size - offset)));
    std::size_t done = 0;
    while (done < data.size()) {
        const ssize_t count = ::pread(file.get(), data.data() + done, data.size() - done, static_cast<off_t>(offset + done));
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(systemError(errno, "cannot read", path));
        }
        if (count == 0) {
            break; // The file shrank while being read.
        }
        done += static_cast<std::size_t>(count);
    }
    data.resize(done);
    return data;
}

Result<AtomicWriteOutcome> writeFileAtomically(std::string_view path, std::span<const std::byte> data,
                                               const AtomicWriteOptions& options)
{
    const auto step = [&](AtomicWriteStep s) -> Status { return options.beforeStep ? options.beforeStep(s) : Status{}; };
    const std::string target = path::normalise(path);
    const std::string directory = path::parent(target);

    // Create: a new file of our own (O_EXCL, never through a link), retried on a name clash.
    std::string temporary;
    int fd = -1;
    if (auto status = step(AtomicWriteStep::Create); !status) {
        return std::unexpected(status.error());
    }
    for (int attempt = 0; fd < 0; ++attempt) {
        temporary = path::join(directory, options.temporaryPrefix + randomName(12));
        fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644);
        if (fd < 0 && (errno != EEXIST || attempt == 16)) {
            return std::unexpected(systemError(errno, "cannot create file", temporary));
        }
    }
    bool open = true;
    const auto abandon = [&](Error error) -> Result<AtomicWriteOutcome> {
        if (open) {
            ::close(fd);
        }
        ::unlink(temporary.c_str());
        return std::unexpected(std::move(error));
    };

    if (auto status = step(AtomicWriteStep::Write); !status) {
        return abandon(status.error());
    }
    if (auto status = writeAll(fd, data, temporary); !status) {
        return abandon(status.error());
    }
    if (auto status = step(AtomicWriteStep::Flush); !status) {
        return abandon(status.error());
    }
    if (syncToDevice(fd) != 0) {
        return abandon(systemError(errno, "cannot flush", temporary));
    }
    if (auto status = step(AtomicWriteStep::Close); !status) {
        return abandon(status.error());
    }
    open = false;
    if (::close(fd) != 0) {
        return abandon(systemError(errno, "cannot close", temporary));
    }
    if (auto status = step(AtomicWriteStep::Verify); !status) {
        return abandon(status.error());
    }
    if (options.verify) {
        if (auto status = options.verify(temporary); !status) {
            return abandon(status.error());
        }
    }
    if (auto status = step(AtomicWriteStep::Rename); !status) {
        return abandon(status.error());
    }
    if (options.createOnly) {
        // link publishes the complete inode without replacing a concurrent creator.
        if (::link(temporary.c_str(), target.c_str()) != 0) {
            return abandon(systemError(errno, "cannot create", target));
        }
        ::unlink(temporary.c_str());
    } else if (::rename(temporary.c_str(), target.c_str()) != 0) {
        return abandon(systemError(errno, "cannot replace", target));
    }

    // Committed: the path now names the new file. Syncing the directory makes the rename itself
    // durable; a failure here cannot be undone and is only reported.
    AtomicWriteOutcome outcome;
    Status synced = step(AtomicWriteStep::SyncDirectory);
    if (synced) {
        const FileDescriptor dir(::open(directory.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (dir.get() < 0 || syncToDevice(dir.get()) != 0) {
            synced = std::unexpected(systemError(errno, "cannot sync directory", directory));
        }
    }
    if (!synced) {
        outcome.durabilityWarning = synced.error();
    }
    return outcome;
}

Result<std::string> userDataDirectory()
{
#if defined(__APPLE__)
    // sysdir (macOS 10.12+) gives "~/Library/Application Support" for the user domain.
    char found[PATH_MAX] = {};
    sysdir_search_path_enumeration_state state =
        sysdir_start_search_path_enumeration(SYSDIR_DIRECTORY_APPLICATION_SUPPORT, SYSDIR_DOMAIN_MASK_USER);
    state = sysdir_get_next_search_path_enumeration(state, found);
    std::string_view result = state != 0 ? std::string_view(found) : std::string_view("~/Library/Application Support");
    if (result.starts_with("~/")) {
        auto home = homeDirectory();
        if (!home) {
            return std::unexpected(home.error());
        }
        return path::normalise(path::join(*home, result.substr(2)));
    }
    return path::normalise(result);
#else
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg != nullptr && xdg[0] == '/') {
        return path::normalise(xdg);
    }
    auto home = homeDirectory();
    if (!home) {
        return std::unexpected(home.error());
    }
    return path::normalise(path::join(*home, ".local/share"));
#endif
}

Result<FileInfo> fileInfo(std::string_view path)
{
    const std::string native(path);
    struct stat status {};
    if (::stat(native.c_str(), &status) != 0) {
        return std::unexpected(systemError(errno, "cannot inspect", path));
    }
    FileInfo info;
    info.type = typeOf(status.st_mode);
    info.size = info.type == FileType::Regular ? static_cast<std::uint64_t>(status.st_size) : 0;
    return info;
}

Result<std::vector<DirectoryEntry>> listDirectory(std::string_view path)
{
    const std::string native(path);
    DIR* directory = ::opendir(native.c_str());
    if (directory == nullptr) {
        return std::unexpected(systemError(errno, "cannot open directory", path));
    }
    std::vector<DirectoryEntry> entries;
    for (;;) {
        errno = 0;
        const dirent* entry = ::readdir(directory);
        if (entry == nullptr) {
            break;
        }
        const std::string_view name(entry->d_name);
        if (name == "." || name == "..") {
            continue;
        }
        DirectoryEntry result{std::string(name), FileType::Other};
        // d_type is not reliable on every file system; fall back to stat() when unknown.
        if (entry->d_type == DT_REG) {
            result.type = FileType::Regular;
        } else if (entry->d_type == DT_DIR) {
            result.type = FileType::Directory;
        } else {
            struct stat status {};
            const std::string full = native + "/" + result.name;
            if (::stat(full.c_str(), &status) == 0) {
                result.type = typeOf(status.st_mode);
            }
        }
        entries.push_back(std::move(result));
    }
    const int readError = errno;
    ::closedir(directory);
    if (readError != 0) {
        return std::unexpected(systemError(readError, "cannot read directory", path));
    }
    std::sort(entries.begin(), entries.end(),
              [](const DirectoryEntry& a, const DirectoryEntry& b) { return a.name < b.name; });
    return entries;
}

Result<std::vector<std::byte>> readFile(std::string_view path, std::uint64_t maxBytes)
{
    const std::string native(path);
    const FileDescriptor file(::open(native.c_str(), O_RDONLY | O_CLOEXEC));
    if (file.get() < 0) {
        return std::unexpected(systemError(errno, "cannot open file", path));
    }
    struct stat status {};
    if (::fstat(file.get(), &status) != 0) {
        return std::unexpected(systemError(errno, "cannot inspect", path));
    }
    if (!S_ISREG(status.st_mode)) {
        return makeError(S_ISDIR(status.st_mode) ? ErrorCode::InvalidArgument : ErrorCode::IoFailure,
                         concat("cannot read '", path, "': not a regular file"));
    }
    const auto size = static_cast<std::uint64_t>(status.st_size);
    if (size > maxBytes) {
        return makeError(ErrorCode::InvalidArgument,
                         concat("cannot read '", path, "': ", size, " bytes exceeds the limit of ", maxBytes));
    }
    std::vector<std::byte> data(static_cast<std::size_t>(size));
    std::size_t offset = 0;
    while (offset < data.size()) {
        const ssize_t count = ::read(file.get(), data.data() + offset, data.size() - offset);
        if (count < 0) {
            if (errno == EINTR) {
                continue;
            }
            return std::unexpected(systemError(errno, "cannot read", path));
        }
        if (count == 0) {
            data.resize(offset); // The file shrank while being read.
            break;
        }
        offset += static_cast<std::size_t>(count);
    }
    return data;
}

Status writeFile(std::string_view path, std::span<const std::byte> data)
{
    const std::string native(path);
    const FileDescriptor file(::open(native.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
    if (file.get() < 0) {
        return std::unexpected(systemError(errno, "cannot create file", path));
    }
    return writeAll(file.get(), data, path);
}

Status copyNew(std::string_view source, std::string_view target, std::uint64_t size,
               const std::function<bool()>& cancelled)
{
    const FileDescriptor file(::open(std::string(target).c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644));
    if (file.get() < 0) return std::unexpected(systemError(errno, "cannot create file", target));
    for (std::uint64_t offset = 0; offset < size;) {
        if (cancelled()) return makeError(ErrorCode::InvalidState, "Export cancelled.");
        auto bytes = readFileRange(source, offset, 4 * 1024 * 1024);
        if (!bytes) return std::unexpected(bytes.error());
        if (bytes->empty() || bytes->size() > size - offset) return makeError(ErrorCode::IoFailure, "Source size changed.");
        if (auto result = writeAll(file.get(), *bytes, target); !result) return result;
        offset += bytes->size();
    }
    return {};
}

Status executable(std::string_view file)
{
    const FileDescriptor fd(::open(std::string(file).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (fd.get() < 0 || fchmod(fd.get(), 0755) || access(std::string(file).c_str(), X_OK))
        return std::unexpected(systemError(errno, "cannot set executable mode", file));
    return {};
}

Status createDirectory(std::string_view path, bool exclusive)
{
    const std::string native(path);
    if (::mkdir(native.c_str(), 0755) == 0) {
        return {};
    }
    const int error = errno;
    if (error == EEXIST) {
        struct stat status {};
        if (!exclusive && ::stat(native.c_str(), &status) == 0 && S_ISDIR(status.st_mode)) {
            return {};
        }
        return makeError(ErrorCode::AlreadyExists,
                         concat("cannot create directory '", path, "': the path already exists"));
    }
    return std::unexpected(systemError(error, "cannot create directory", path));
}

Status remove(std::string_view path)
{
    const std::string native(path);
    struct stat status {};
    if (::lstat(native.c_str(), &status) != 0) {
        return std::unexpected(systemError(errno, "cannot remove", path));
    }
    const int result = S_ISDIR(status.st_mode) ? ::rmdir(native.c_str()) : ::unlink(native.c_str());
    if (result != 0) {
        return std::unexpected(systemError(errno, "cannot remove", path));
    }
    return {};
}

Status rename(std::string_view from, std::string_view to)
{
    const std::string source(from);
    const std::string target(to);
    struct stat status {};
    if (::lstat(target.c_str(), &status) == 0) {
        return makeError(ErrorCode::AlreadyExists, concat("cannot rename '", from, "' to '", to, "': the target exists"));
    }
#if defined(__APPLE__)
    if (::renamex_np(source.c_str(), target.c_str(), RENAME_EXCL) != 0) {
#elif defined(__linux__)
    if (::renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, target.c_str(), RENAME_NOREPLACE) != 0) {
#else
    if (::rename(source.c_str(), target.c_str()) != 0) {
#endif
        return std::unexpected(systemError(errno, "cannot rename", from));
    }
    return {};
}

Result<std::string> executablePath()
{
#if defined(__APPLE__)
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string raw(size, '\0');
    if (_NSGetExecutablePath(raw.data(), &size) != 0) {
        return makeError(ErrorCode::PlatformFailure, "_NSGetExecutablePath failed");
    }
    raw.resize(std::strlen(raw.c_str()));
    // The dyld path may contain symbolic links or "..": resolve to the canonical file.
    char resolved[PATH_MAX] = {};
    if (::realpath(raw.c_str(), resolved) == nullptr) {
        return std::unexpected(systemError(errno, "cannot resolve executable path", raw));
    }
    return path::normalise(resolved);
#else
    std::string buffer(256, '\0');
    for (;;) {
        const ssize_t length = ::readlink("/proc/self/exe", buffer.data(), buffer.size());
        if (length < 0) {
            return std::unexpected(systemError(errno, "cannot read", "/proc/self/exe"));
        }
        if (static_cast<std::size_t>(length) < buffer.size()) {
            buffer.resize(static_cast<std::size_t>(length));
            return path::normalise(buffer);
        }
        buffer.resize(buffer.size() * 2);
    }
#endif
}

} // namespace schuimm::fs

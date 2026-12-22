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
#include <sys/mount.h>
#include <sys/xattr.h>
#include <CoreFoundation/CFString.h>
#else
#include <sys/vfs.h>
#endif

namespace schuimm::fs {

namespace {

thread_local bool forceCopy = false;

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

static Status exclusiveMove(std::string_view from, std::string_view to, bool& atomic);

void simulateUnsupportedRename(bool enabled) { forceCopy = enabled; }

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
    AtomicWriteOutcome outcome;
    if (options.createOnly) {
        if (auto result = exclusiveMove(temporary,target,outcome.atomic); !result) {
            if (outcome.atomic || result.error().code == ErrorCode::AlreadyExists) return abandon(result.error());
            return makeError(result.error().code,result.error().message + ". Inspect " + target +
                             " and verified temporary file " + temporary);
        }
    } else if (::rename(temporary.c_str(), target.c_str()) != 0) {
        return abandon(systemError(errno, "cannot replace", target));
    }

    // Committed: the path now names the new file. Syncing the directory makes the rename itself
    // durable; a failure here cannot be undone and is only reported.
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

#ifdef __APPLE__
namespace {
// The macOS exFAT driver decomposes UTF-8 names in readdir even when
// the stored name (and project descriptor) uses composed characters.
std::string composedName(const std::string& name)
{
    auto text = CFStringCreateWithCString(nullptr,name.c_str(),kCFStringEncodingUTF8);
    if (!text) return name;
    auto normal = CFStringCreateMutableCopy(nullptr,0,text);
    CFRelease(text);
    if (!normal) return name;
    CFStringNormalize(normal,kCFStringNormalizationFormC);
    char bytes[NAME_MAX*4+1];
    const bool ok = CFStringGetCString(normal,bytes,sizeof(bytes),kCFStringEncodingUTF8);
    CFRelease(normal);
    return ok ? std::string(bytes) : name;
}

// On removable media the kernel can materialise a sibling even for a
// newly created file. Only coalesce the provenance-only AppleDouble form.
// macOS creates/removes this stream with its owner. Copying it as a second
// ordinary file would collide with the destination's own stream.
bool provenanceStream(const std::string& directory, const std::string& name)
{
    if (!name.starts_with("._") || name.size() == 2) return false;
    const auto owner = path::join(directory,name.substr(2));
    const auto file = path::join(directory,name);
    struct stat st {};
    struct statfs volume {};
    if (::lstat(file.c_str(),&st) || !S_ISREG(st.st_mode) || st.st_nlink!=1 || st.st_size!=4096 ||
        ::statfs(directory.c_str(),&volume) || std::string_view(volume.f_fstypename)!="exfat") return false;
    char provenance[11];
    if (::getxattr(owner.c_str(),"com.apple.provenance",provenance,sizeof(provenance),0,XATTR_NOFOLLOW)!=11)
        return false;
    const FileDescriptor fd(::open(file.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC));
    char bytes[4096];
    if (fd.get()<0 || ::read(fd.get(),bytes,sizeof(bytes))!=4096) return false;
    constexpr char header[] = "\0\5\26\7\0\2\0\0Mac OS X        \0\2\0\0\0\11\0\0\0\62\0\0\16\260\0\0\0\2\0\0\16\342\0\0\1\36";
    constexpr char attrs[] = "ATTR\0\0\0\0\0\0\16\342\0\0\0\230\0\0\0\13";
    constexpr char key[] = "\0\1\0\0\0\230\0\0\0\13\0\0\25com.apple.provenance";
    constexpr char emptyFork[] = "\0\0\1\0\0\0\1\0\0\0\0\0\0\0\0\36This resource fork intentionally left blank   ";
    constexpr char footer[] = "\0\0\1\0\0\0\1\0\0\0\0\0\0\0\0\36\0\0\0\0\0\0\0\0\0\34\0\36\377\377";
    char expected[4096]{};
    std::memcpy(expected,header,sizeof(header)-1);
    std::memcpy(expected+84,attrs,sizeof(attrs)-1);
    std::memcpy(expected+118,key,sizeof(key));
    std::memcpy(expected+152,provenance,11);
    std::memcpy(expected+3810,emptyFork,sizeof(emptyFork)-1);
    std::memcpy(expected+4066,footer,sizeof(footer)-1);
    return std::memcmp(bytes,expected,sizeof(bytes))==0;
}
} // namespace
#endif

Result<std::vector<DirectoryEntry>> listDirectory(std::string_view path)
{
    const std::string native(path);
    DIR* directory = ::opendir(native.c_str());
    if (directory == nullptr) {
        return std::unexpected(systemError(errno, "cannot open directory", path));
    }
#ifdef __APPLE__
    struct statfs volume {};
    const bool compose = ::fstatfs(::dirfd(directory),&volume)==0 && std::string_view(volume.f_fstypename)=="exfat";
#endif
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
#ifdef __APPLE__
        if (provenanceStream(native,std::string(name))) continue;
#endif
        DirectoryEntry result{std::string(name), FileType::Other};
#ifdef __APPLE__
        if (compose) result.name = composedName(result.name);
#endif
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

Result<bool> executable(std::string_view file)
{
    const FileDescriptor fd(::open(std::string(file).c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (fd.get() < 0) return std::unexpected(systemError(errno,"cannot open",file));
    struct statfs volume {};
    if (::fstatfs(fd.get(), &volume) == 0) {
#ifdef __APPLE__
        const std::string_view type(volume.f_fstypename);
        if (type == "exfat" || type == "msdos") return false;
#else
        if (volume.f_type == 0x2011bab0 || volume.f_type == 0x4d44) return false; // exFAT, FAT
#endif
    }
    if (::fchmod(fd.get(),0755)) {
        if (errno == ENOTSUP || errno == EOPNOTSUPP) return false;
        return std::unexpected(systemError(errno,"cannot set executable mode",file));
    }
    struct stat info {};
    if (::fstat(fd.get(),&info)) return std::unexpected(systemError(errno,"cannot inspect mode",file));
    return (info.st_mode & 0111) == 0111 && ::access(std::string(file).c_str(),X_OK) == 0;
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

namespace {
// No exclusive rename support. Build a disjoint copy first. A failed operation
// deliberately leaves evidence for recovery, never recursively removes a target.
struct MoveEntry {
    std::string from, to;
    FileStamp original, copy;
    bool directory;
};

Status copyTree(const std::string& from, const std::string& to, std::vector<MoveEntry>& entries, int depth)
{
    if (depth > 64) return makeError(ErrorCode::InvalidArgument,"Move too deep.");
    auto info = linkInfo(from);
    auto stamp = fileStamp(from);
    if (!info || !stamp) return makeError(ErrorCode::IoFailure,"Cannot inspect " + from);
    const bool directory = info->type == FileType::Directory;
    if (directory) {
        auto children = listDirectory(from);
        if (!children) return std::unexpected(children.error());
        if (auto s = createDirectory(to,true); !s) return s;
        for (const auto& child : *children) {
            if (auto s = copyTree(path::join(from,child.name),path::join(to,child.name),entries,depth+1); !s) return s;
        }
    } else {
        if (info->type != FileType::Regular || stamp->links != 1)
            return makeError(ErrorCode::InvalidArgument,"Unsafe move source " + from);
        auto result = copyNew(from,to,info->size,[]{ return false; });
        if (!result) return result;
        const FileDescriptor file(::open(to.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
        if (file.get()<0 || syncToDevice(file.get())) return std::unexpected(systemError(errno,"cannot sync copy",to));
        if (::access(from.c_str(),X_OK)==0) {
            if (auto mode=executable(to); !mode) return std::unexpected(mode.error());
        }
    }
    auto copy = fileStamp(to);
    if (!copy) return std::unexpected(copy.error());
    entries.push_back({from,to,*stamp,*copy,directory});
    return {};
}

Status copyMove(const std::string& source,const std::string& target)
{
    if (path::normalise(target).starts_with(path::normalise(source)+"/"))
        return makeError(ErrorCode::InvalidArgument,"Cannot move into the source tree.");
    std::vector<MoveEntry> entries;
    if (auto s = copyTree(source,target,entries,0); !s) return s;
    for (const auto& entry : entries) {
        if (fileStamp(entry.from) != entry.original || fileStamp(entry.to) != entry.copy)
            return makeError(ErrorCode::IoFailure,"Move changed during copy: " + entry.from);
        if (entry.directory) {
            auto a = listDirectory(entry.from), b = listDirectory(entry.to);
            if (!a || !b || a->size()!=b->size()) return makeError(ErrorCode::IoFailure,"Copy membership changed.");
            for (std::size_t i=0; i<a->size(); ++i)
                if ((*a)[i].name!=(*b)[i].name) return makeError(ErrorCode::IoFailure,"Unexpected copy entry.");
            continue;
        }
        auto src = linkInfo(entry.from), dst = linkInfo(entry.to);
        if (!src || !dst || src->size != dst->size) return makeError(ErrorCode::IoFailure,"Copy size changed.");
        for (std::uint64_t offset=0; offset<src->size;) {
            auto a = readFileRange(entry.from,offset,1<<20), b = readFileRange(entry.to,offset,1<<20);
            if (!a || !b || a->empty() || *a != *b) return makeError(ErrorCode::IoFailure,"Copy differs: " + entry.to);
            offset += a->size();
        }
    }
    // Postorder. Never enumerate again to delete new or unrelated files.
    for (const auto& entry : entries) {
        auto current = fileStamp(entry.from);
        if (!current || (entry.directory ? !current->sameFile(entry.original) : *current != entry.original) ||
            fileStamp(entry.to) != entry.copy || (entry.directory ? ::rmdir(entry.from.c_str()) : ::unlink(entry.from.c_str())))
            return makeError(ErrorCode::IoFailure,"Verified copy at " + target + ". Check remaining source " + source);
    }
    return {};
}
} // namespace

static Status exclusiveMove(std::string_view from, std::string_view to, bool& atomic)
{
    const std::string source(from), target(to);
    int error = ENOTSUP;
    if (!forceCopy) {
#if defined(__APPLE__)
        if (::renamex_np(source.c_str(),target.c_str(),RENAME_EXCL)==0) return {};
        error = errno;
#elif defined(__linux__)
        if (::renameat2(AT_FDCWD,source.c_str(),AT_FDCWD,target.c_str(),RENAME_NOREPLACE)==0) return {};
        error = errno;
#endif
    }
    if (error != ENOTSUP && error != EOPNOTSUPP && error != ENOSYS)
        return std::unexpected(systemError(error,"cannot rename",from));
    // Preserve atomic file publication on volumes supporting hard links.
    struct stat st {};
    if (::lstat(source.c_str(),&st)) return std::unexpected(systemError(errno,"cannot inspect",from));
    if (!forceCopy && S_ISREG(st.st_mode) && st.st_nlink == 1) {
        if (::link(source.c_str(),target.c_str())==0) return remove(from);
        const int reason = errno;
        if (reason != ENOTSUP && reason != EOPNOTSUPP && reason != ENOSYS)
            return std::unexpected(systemError(reason,"cannot link",to));
    }
    atomic = false;
    return copyMove(source,target);
}

Status rename(std::string_view from, std::string_view to)
{
    bool atomic = true;
    return exclusiveMove(from,to,atomic);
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

#include "Editor/Process.h"
#include "Platform/FileSystem/Path.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace schuimm::editor {
namespace {
#ifdef _WIN32
using Handle = HANDLE;
constexpr Handle none = nullptr;
void dispose(Handle h) { CloseHandle(h); }
std::wstring wide(const std::string& value)
{
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.c_str(), -1, nullptr, 0);
    if (!size) return {};
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.c_str(), -1, result.data(), size);
    result.pop_back();
    return result;
}

// Inverse of the Windows CRT argument parser, including trailing backslashes.
std::wstring quoteArgument(const std::string& value)
{
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (auto c : wide(value)) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        result += c;
    }
    result.append(2 * slashes, L'\\');
    return result + L'"';
}
#else
using Handle = int;
constexpr Handle none = -1;
void dispose(Handle h) { ::close(h); }
#endif

struct End {
    Handle h = none;
    End() = default;
    End(const End&) = delete;
    ~End() { reset(); }
    void reset() { if (h != none) dispose(h); h = none; }
};

bool channel(End& readEnd, End& writeEnd, bool input = false)
{
#ifdef _WIN32
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    return CreatePipe(&readEnd.h, &writeEnd.h, &security, 0) &&
           SetHandleInformation(input ? writeEnd.h : readEnd.h, HANDLE_FLAG_INHERIT, 0);
#else
    int fds[2];
    if (pipe(fds)) return false;
    readEnd.h = fds[0];
    writeEnd.h = fds[1];
    // Even a GUI process started with closed standard descriptors needs
    // distinct pipe ends above stderr before redirecting the child.
    for (auto* end : {&readEnd, &writeEnd}) {
        if (end->h <= 2) {
            const int replacement = fcntl(end->h, F_DUPFD, 3);
            if (replacement < 0) return false;
            end->reset();
            end->h = replacement;
        }
        if (fcntl(end->h, F_SETFD, FD_CLOEXEC)) return false;
    }
    return input || fcntl(readEnd.h, F_SETFL, O_NONBLOCK) == 0;
#endif
}

bool drain(Handle h, std::string& output)
{
    char bytes[8192];
    for (int i = 0; i < 16; ++i) {
#ifdef _WIN32
        DWORD available = 0, count = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &available, nullptr) || !available ||
            !ReadFile(h, bytes, (std::min)(available, DWORD{8192}), &count, nullptr) || !count) return true;
#else
        auto count = read(h, bytes, sizeof(bytes));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return true;
#endif
        output.append(bytes, static_cast<std::size_t>(count));
    }
    return false;
}
}

struct Process::Native {
    End input, output, errors;
#ifdef _WIN32
    End process;
#else
    pid_t pid = -1;
#endif
    std::mutex mutex;
    std::optional<int> statusCode;
    std::string out, err;
    bool finished = false, quit = false;
    std::thread reader;

    // Retain startup output (including the player handshake) and a recent tail.
    // The omission marker deliberately invalidates a truncated compiler stream.
    static void bound(std::string& stream)
    {
        if (stream.size() > 2 * 1024 * 1024) {
            stream.replace(128 * 1024, stream.size() - 1024 * 1024,
                           "\n[child output omitted while editor was busy]\n");
        }
    }

    bool pump()
    {
        std::lock_guard lock(mutex);
        if (quit) return true;
        if (!statusCode) {
#ifdef _WIN32
            if (WaitForSingleObject(process.h, 0) == WAIT_OBJECT_0) {
                DWORD code = 1;
                GetExitCodeProcess(process.h, &code);
                statusCode = static_cast<int>(code);
            }
#else
            int status = 0;
            const auto result = waitpid(pid, &status, WNOHANG);
            if (result > 0) statusCode = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
            else if (result < 0 && errno != EINTR) statusCode = -1;
#endif
        }
        const bool drainedOut = drain(output.h, out);
        const bool drainedErr = drain(errors.h, err);
        bound(out);
        bound(err);
        finished = statusCode && drainedOut && drainedErr;
        return finished;
    }

    bool stop()
    {
        std::lock_guard lock(mutex);
        if (statusCode) return true;
#ifdef _WIN32
        return TerminateProcess(process.h, 1) || WaitForSingleObject(process.h, 0) == WAIT_OBJECT_0;
#else
        return kill(pid, SIGKILL) == 0 || errno == ESRCH;
#endif
    }

    ~Native()
    {
        if (!reader.joinable()) return;
        {
            std::lock_guard lock(mutex);
            quit = true;
        }
        reader.join();
    }
};

Process::Process() = default;
Process::~Process()
{
    if (!child_) return;
    closeInput();
    if (!terminate()) return;
    std::lock_guard lock(child_->mutex);
    if (child_->statusCode) return;
#ifdef _WIN32
    WaitForSingleObject(child_->process.h, 3000);
#else
    while (waitpid(child_->pid, nullptr, 0) < 0 && errno == EINTR) {}
#endif
}

Status Process::start(const std::string& executable, const std::vector<std::string>& arguments, const std::string& directory,
                      const Lease* lease)
{
    if (lease && lease->handle_ == -1) return makeError(ErrorCode::InvalidState, "No build lease.");
    if (child_ || !path::isAbsolute(executable) || !path::isAbsolute(directory))
        return makeError(ErrorCode::InvalidArgument, "Process busy or paths not absolute.");
    if (executable.contains('\0') || directory.contains('\0') ||
        std::ranges::any_of(arguments, [](const auto& value) { return value.contains('\0'); }))
        return makeError(ErrorCode::InvalidArgument, "Process arguments contain NUL.");
#ifndef _WIN32
    if (access(executable.c_str(), X_OK) || access(directory.c_str(), X_OK))
        return makeError(ErrorCode::PlatformFailure, "Cannot execute " + executable + ". Check installation permissions.");
#endif
    auto child = std::make_unique<Native>();
    End input, output, errors;
    if (!channel(input, child->input, true) || !channel(child->output, output) || !channel(child->errors, errors))
        return makeError(ErrorCode::IoFailure, "Cannot create process pipes.");
#ifdef _WIN32
    auto command = quoteArgument(executable);
    for (const auto& arg : arguments) command += L" " + quoteArgument(arg);
    End inherited;
    if (lease && !DuplicateHandle(GetCurrentProcess(), reinterpret_cast<HANDLE>(lease->handle_),
                                  GetCurrentProcess(), &inherited.h, 0, TRUE, DUPLICATE_SAME_ACCESS))
        return makeError(ErrorCode::PlatformFailure, "Cannot share build lease.");
    // Restrict inheritance to this child's streams and optional output lease.
    HANDLE handles[]{input.h, output.h, errors.h, inherited.h};
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<std::byte> storage(size);
    STARTUPINFOEXW extended{};
    extended.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(extended.lpAttributeList, 1, 0, &size))
        return makeError(ErrorCode::PlatformFailure, "Cannot initialise child handle list.");
    struct Attributes {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~Attributes() { DeleteProcThreadAttributeList(list); }
    } attributes{extended.lpAttributeList};
    if (!UpdateProcThreadAttribute(attributes.list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles,
                                   (lease ? 4u : 3u) * sizeof(HANDLE), nullptr, nullptr))
        return makeError(ErrorCode::PlatformFailure, "Cannot set child handle list.");
    auto& startup = extended.StartupInfo;
    startup.cb = sizeof(extended);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input.h;
    startup.hStdOutput = output.h;
    startup.hStdError = errors.h;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(wide(executable).c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
                        nullptr, wide(directory).c_str(), &startup, &process))
        return makeError(ErrorCode::PlatformFailure, "Cannot start " + executable + " (Windows " + std::to_string(GetLastError()) + ")");
    CloseHandle(process.hThread);
    child->process.h = process.hProcess;
#else
    std::vector<char*> args{const_cast<char*>(executable.c_str())};
    for (const auto& argument : arguments) args.push_back(const_cast<char*>(argument.c_str()));
    args.push_back(nullptr);
    auto** argv = args.data();
    const auto* cwd = directory.c_str();
    const int lock = lease ? static_cast<int>(lease->handle_) : -1;
    const auto pid = fork();
    if (pid < 0) return makeError(ErrorCode::PlatformFailure, "Cannot start " + executable);
    if (!pid) {
        // F_DUPFD creates a non-CLOEXEC reference above stderr, even if the
        // original lease occupied a closed standard descriptor.
        if ((lock < 0 || fcntl(lock, F_DUPFD, 3) >= 0) && dup2(input.h, 0) >= 0 && dup2(output.h, 1) >= 0 && dup2(errors.h, 2) >= 0 && chdir(cwd) == 0)
            execv(argv[0], argv);
        constexpr char message[] = "Cannot execute bundled tool. Check permissions and installation.\n";
        const auto ignored = write(2, message, sizeof(message) - 1);
        (void)ignored;
        _exit(127);
    }
    child->pid = pid;
#endif
    child_ = std::move(child);
    try {
        child_->reader = std::thread([native = child_.get()] {
            while (!native->pump()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        });
    } catch (const std::system_error&) {
        child_->stop();
#ifndef _WIN32
        while (waitpid(child_->pid, nullptr, 0) < 0 && errno == EINTR) {}
#endif
        child_.reset();
        return makeError(ErrorCode::PlatformFailure, "Cannot start process monitor.");
    }
    return {};
}

void Process::closeInput() { if (child_) child_->input.reset(); }

#ifdef __APPLE__
int Process::runningPid() const
{
    if (!child_) return -1;
    std::lock_guard lock(child_->mutex);
    return child_->statusCode ? -1 : child_->pid;
}
#endif

bool Process::terminate()
{
    return !child_ || child_->stop();
}

std::optional<int> Process::poll(std::string& output, std::string& errors)
{
    if (!child_) return {};
    std::optional<int> result;
    {
        std::lock_guard lock(child_->mutex);
        output += child_->out;
        errors += child_->err;
        child_->out.clear();
        child_->err.clear();
        if (child_->finished) result = child_->statusCode;
    }
    if (result) child_.reset();
    return result;
}

Lease::~Lease() { release(); }

bool Lease::acquire(const std::string& file)
{
    if (handle_ != -1) return false;
#ifdef _WIN32
    auto h = CreateFileW(wide(file).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    handle_ = reinterpret_cast<std::intptr_t>(h);
#else
    const int fd = open(file.c_str(), O_WRONLY | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (flock(fd, LOCK_EX | LOCK_NB)) { close(fd); return false; }
    handle_ = fd;
#endif
    return true;
}

void Lease::release()
{
    if (handle_ == -1) return;
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(handle_));
#else
    close(static_cast<int>(handle_));
#endif
    handle_ = -1;
}
} // namespace schuimm::editor

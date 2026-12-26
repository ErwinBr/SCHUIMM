#pragma once
#include "Core/Common/Error.h"
#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

namespace schuimm::editor {
class Lease;
// A private monitor drains both streams and reaps the child even when the GUI
// cannot pump timers. poll() transfers buffered output before reporting exit.
class Process {
public:
    Process();
    ~Process();
    Status start(const std::string& executable, const std::vector<std::string>& arguments, const std::string& directory,
                 const Lease* lease = nullptr);
    std::optional<int> poll(std::string& output, std::string& errors);
#ifdef __APPLE__
    int runningPid() const;
#endif
    void closeInput();
    bool terminate();
private:
    struct Native;
    std::unique_ptr<Native> child_;
};

// Each tool inherits the same kernel lease. Only the last close releases it.
class Lease {
public:
    Lease() = default;
    Lease(const Lease&) = delete;
    ~Lease();
    bool acquire(const std::string& path);
    void release();
private:
    friend class Process;
    std::intptr_t handle_ = -1;
};
} // namespace schuimm::editor

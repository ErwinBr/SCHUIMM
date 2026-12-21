#pragma once
#include "Core/Common/Error.h"
#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

namespace schuimm::editor {
// Single owner. poll() drains both pipes in bounded slices before reporting exit.
class Process {
public:
    Process();
    ~Process();
    Status start(const std::string& executable, const std::vector<std::string>& arguments, const std::string& directory);
    std::optional<int> poll(std::string& output, std::string& errors);
    void closeInput();
    bool terminate();
private:
    struct Native;
    std::unique_ptr<Native> child_;
};

// The kernel releases this lease even after a crash.
class Lease {
public:
    Lease() = default;
    Lease(const Lease&) = delete;
    ~Lease();
    bool acquire(const std::string& path);
    void release();
private:
    std::intptr_t handle_ = -1;
};
} // namespace schuimm::editor

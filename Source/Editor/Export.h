#pragma once
#include "Editor/Project.h"
#include "Editor/Process.h"
#include <atomic>
#include <future>
#include <map>
#include <mutex>
#include <set>

namespace schuimm::editor {
inline constexpr const char* releaseTargets[]{"Windows-x64","macOS-x64","macOS-arm64","Linux-x64"};
struct ExportPlan {
    std::string destination;
    std::vector<std::string> targets;
    std::set<std::string> replace;
};

Status checkRuntime(const std::string& packages, const std::string& target);
Result<std::string> releaseStem(const std::string& game);

// No references to session state cross the worker boundary. The owner refreshes
// inputs between preparation and publication, retaining the build lease throughout.
class ExportJob {
public:
    ExportJob(ExportPlan plan, Project project, std::string packages, std::string local);
    ~ExportJob();
    void preflight(const std::string& game);
    void prepare(std::string archive, std::uint64_t size, std::uint64_t fingerprint,
                 std::map<std::string,std::uint64_t> inputs);
    void commit();
    void cancel() { cancelled_ = true; }
    bool cancelled() const { return cancelled_; }
    std::optional<Status> poll();
    std::string output();
    std::string unpublished() const;
    const std::string& destination() const { return plan_.destination; }
private:
    struct Target {
        std::string name, folder, staging, backup, previous, prepared;
    };
    ExportPlan plan_;
    Project project_;
    std::string packages_, local_, game_, log_;
    std::vector<Target> targets_;
    std::size_t published_ = 0;
    Lease lock_;
    std::mutex mutex_;
    std::atomic<bool> cancelled_{false};
    std::future<Status> task_;
    void log(std::string text);
    Status inspect();
    Status publishAll();
};
} // namespace schuimm::editor

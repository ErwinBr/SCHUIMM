#pragma once
#include "Editor/Resources.h"
#include "Editor/Export.h"
#include <chrono>

namespace schuimm::editor {

struct HostTools {
    std::string compiler, player;
    unsigned smokeFrames = 0;
    static HostTools beside(const std::string& executableDirectory);
};

enum class Operation { Build, Rebuild, Run };
enum class State { Idle, Checking, Exporting, Publishing, Saving, Preparing, Building, Verifying, Cancelling, Succeeded, Failed, Cancelled,
                   Launching, Playing, Stopping, Stopped };

struct Events {
    void consume(std::string_view chunk);
    bool successful(int exit) const;
    std::vector<Problem> reports;
    std::string log, error, compatibility;
    std::uint64_t bytes = 0, fingerprint = 0, converted = 0, reused = 0;
    bool published = false;
private:
    void line(std::string_view text);
    std::string pending;
    std::size_t retained = 0;
    bool started = false, completed = false, success = false, statistics = false, failed = false;
};

// One controller per attached project. No worker callbacks or GUI ownership.
class Build {
public:
    Build(Session& session, HostTools tools, const std::string& localData);
    Status start(Operation operation);
    Status exportGame(ExportPlan plan);
    const std::string& lastExport() const { return lastExport_; }
    Status clean();
    Status prepareData();
    void cancel();
    void tick();
    void observeInputs();
    bool active() const;
    bool locked() const;
    bool stale() const { return stale_; }
    State state() const { return state_; }
#ifdef __APPLE__
    int playerPid() const { return state_ == State::Playing ? process_.runningPid() : -1; }
#endif
    std::uint64_t id() const { return id_; }
    const std::string& archive() const { return archive_; }
    const std::string& data() const { return data_; }
    std::string takeOutput();
    const Events& events() const { return events_; }
private:
    using Clock = std::chrono::steady_clock;
    Session& session_;
    HostTools tools_;
    std::string local_, key_, root_, archive_, data_;
    State state_ = State::Idle;
    Operation operation_ = Operation::Build;
    std::uint64_t id_ = 0;
    bool stale_ = false, ready_ = false;
    std::size_t delivered_ = 0;
    fs::FileStamp archiveStamp_;
    std::uint64_t verified_ = 0, hash_ = 0;
    bool timedOut_ = false;
    Clock::time_point started_, deadline_;
    std::string output_, out_, err_;
    Events events_;
    std::map<std::string, std::pair<fs::FileStamp, std::uint64_t>> inputs_;
    Lease lease_;
    Process process_;
    std::string lastExport_;
    std::unique_ptr<ExportJob> export_;
    Status startBuild(Operation operation);
    Status prepare(bool clean, bool rebuild);
    Status begin();
    Status launch();
    Status verify();
    void checkArchive();
    void finish(State state, std::string message);
    void report();
    void write(std::string_view message);
    void lines(std::string& pending, const std::string& chunk, bool runtime, bool end);
};
} // namespace schuimm::editor

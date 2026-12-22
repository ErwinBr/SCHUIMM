#include "Editor/Build.h"
#include "Editor/Inventory.h"
#include "Editor/Storage.h"
#include "Core/Text/Utf8.h"
#include "Resource/GameArchive.h"
#include <algorithm>

namespace schuimm::editor {
namespace {
auto invalid(std::string message) { return makeError(ErrorCode::InvalidState, std::move(message)); }

bool regular(const std::string& file)
{
    auto info = fs::linkInfo(file);
    return info && info->type == fs::FileType::Regular;
}

Status directory(const std::string& name)
{
    if (auto s = fs::createDirectory(name); !s) return s;
    auto info = fs::linkInfo(name);
    if (!info || info->type != fs::FileType::Directory) return invalid("Unsafe directory " + name);
    return {};
}

// Never follow a link, junction or multi-link cache file. Check the entire
// tree before cleaning, and check again while removing individual entries.
Status generated(const std::string& file, bool remove, int depth = 0)
{
    auto info = fs::linkInfo(file);
    if (!info) {
        if (info.error().code == ErrorCode::NotFound) return {};
        return std::unexpected(info.error());
    }
    if (info->type == fs::FileType::Directory && depth < 128) {
        auto children = fs::listDirectory(file);
        if (!children) return std::unexpected(children.error());
        for (const auto& child : *children) {
            if (auto s = generated(path::join(file, child.name), remove, depth + 1); !s) return s;
        }
    } else if (info->type == fs::FileType::Regular) {
        auto stamp = fs::fileStamp(file);
        if (!stamp || stamp->links > 1) return invalid("Unsafe cache file " + file);
    } else return invalid("Unexpected link or special file in build output: " + file);
    return remove ? fs::remove(file) : Status{};
}
}

HostTools HostTools::beside(const std::string& directory)
{
    auto base = path::join(directory, "Tools");
#ifdef _WIN32
    return {path::join(base, "schuimmc.exe"), path::join(base, "DevelopmentPlayer.exe")};
#else
    return {path::join(base, "schuimmc"), path::join(base, "DevelopmentPlayer")};
#endif
}

Build::Build(Session& session, HostTools tools, const std::string& localData)
    : session_(session), tools_(std::move(tools)), local_(localData),
      key_(std::to_string(fnv1a64(session.project().descriptor))),
      root_(path::join(path::join(local_, "Builds"), key_)), archive_(path::join(root_, "Game.schuimm")),
      data_(path::join(path::join(local_, "Playtesting"), key_))
{
}

bool Build::locked() const
{
    return state_ == State::Checking || state_ == State::Exporting || state_ == State::Publishing ||
           state_ == State::Saving || state_ == State::Preparing || state_ == State::Building ||
           state_ == State::Verifying || state_ == State::Cancelling;
}

bool Build::active() const
{
    return locked() || state_ == State::Launching || state_ == State::Playing || state_ == State::Stopping;
}

Status Build::prepareData()
{
    if (!path::isAbsolute(local_)) return invalid("No local application data directory.");
    for (const auto& dir : {local_, path::join(local_, "Playtesting"), data_})
        if (auto status = directory(dir); !status) return status;
    const auto owner = path::join(data_, "Project");
    if (regular(owner)) {
        auto contents = readText(owner);
        if (contents && *contents == session_.project().descriptor) return {};
        return invalid("Playtesting data belongs to a different project.");
    }
    return publish(owner, session_.project().descriptor, true);
}

Status Build::prepare(bool cleaning, bool rebuild)
{
    if (!path::isAbsolute(local_)) return invalid("No local application data directory.");
    const auto base = path::join(local_, "Builds");
    for (const auto& dir : {local_, base})
        if (auto s = directory(dir); !s) return s;
    if (!lease_.acquire(path::join(base, key_ + ".lock"))) return invalid("Build output in use or inaccessible.");
    const auto marker = path::join(root_, "Project");
    const auto& descriptor = session_.project().descriptor;
    if (auto created = fs::createDirectory(root_, true); created) {
        if (auto s = publish(marker, descriptor, true); !s) return s;
    } else {
        const auto info = fs::linkInfo(root_);
        if (!info || info->type != fs::FileType::Directory || !regular(marker)) return invalid("Unowned build output " + root_);
        auto owner = readText(marker);
        if (!owner || *owner != descriptor) return invalid("Build output belongs to another project.");
    }
    const auto cache = path::join(root_, "CompiledAssets");
    if (auto s = directory(cache); !s) return s;
    auto list = fs::listDirectory(cache);
    if (!list) return std::unexpected(list.error());
    for (const auto& entry : *list) {
        const auto& name = entry.name;
        if (name != "Objects" && name != "Records" && name != "Output" && name != "Output.next" && name != "Output.old")
            return invalid("Unrecognised cache entry " + name);
    }
    if (auto s = generated(cache, false); !s) return s;
    if (auto info = fs::linkInfo(archive_); info && info->type != fs::FileType::Regular)
        return invalid("Unexpected archive path " + archive_);
    const auto inventory = path::join(root_, "Inputs.json");
    if (auto info = fs::linkInfo(inventory); info && info->type != fs::FileType::Regular)
        return invalid("Unexpected input manifest path " + inventory);
    if (cleaning && regular(inventory)) {
        if (auto s = fs::remove(inventory); !s) return s;
    }
    if (cleaning || rebuild) {
        if (auto s = generated(cache, true); !s) return s;
        if (cleaning && regular(archive_)) return fs::remove(archive_);
    }
    return {};
}

Status Build::clean()
{
    if (active()) return invalid("Stop the build or game first.");
    auto result = prepare(true, false);
    lease_.release();
    if (result) {
        state_ = State::Idle;
        stale_ = true;
        write("Cleaned " + root_ + "\n");
    }
    return result;
}

Status Build::start(Operation operation)
{
    if (active()) return invalid("Stop the current operation first.");
    return startBuild(operation);
}

Status Build::exportGame(ExportPlan plan)
{
    if (active()) return invalid("Stop the current operation first.");
    const auto installation = path::parent(path::parent(tools_.compiler));
    export_ = std::make_unique<ExportJob>(std::move(plan),session_.project(),path::join(installation,"Runtimes"),local_);
    return startBuild(Operation::Build);
}

Status Build::startBuild(Operation operation)
{
    ++id_;
    operation_ = operation;
    stale_ = ready_ = timedOut_ = false;
    events_ = {};
    out_.clear();
    err_.clear();
    delivered_ = 0;
    inputs_.clear();
    started_ = Clock::now();
    state_ = State::Saving;
    report();
    write("\nBuild " + std::to_string(id_) + "  " + session_.project().game + "\n");
    if (export_) {
        state_ = State::Checking;
        write("Checking export settings, packages and destinations\n");
        export_->preflight(session_.source(session_.project().game));
        return {};
    }
    auto status = begin();
    if (!status) finish(State::Failed, "Build failed. " + status.error().message);
    return status;
}

Status Build::begin()
{
    write("Saving documents\n");
    if (auto status = session_.refresh(); !status) return status;
    for (const auto& [name, doc] : session_.documents())
        if (doc->missing || doc->conflict) return invalid("Resolve or close " + name + " before building.");
    if (auto status = session_.saveAll(); !status) return status;
    state_ = State::Preparing;
    if (!regular(tools_.compiler)) return invalid("Missing bundled compiler: " + tools_.compiler);
    if (auto status = prepare(false, operation_ == Operation::Rebuild); !status) return status;
    if (auto status = session_.refresh(); !status) return status;
    for (const auto& [name, doc] : session_.documents())
        if (doc->missing || doc->conflict || doc->modified()) return invalid("Input changed while saving: " + name);
    auto manifest = json::Json::object();
    for (const auto& [name, entry] : session_.index()) {
        inputs_[name] = {entry.stamp, entry.fingerprint};
        if (entry.kind != Kind::Folder && entry.issue.empty()) manifest[name] = entry.fingerprint;
    }
    const auto inventory = path::join(root_, "Inputs.json");
    if (auto saved = publish(inventory, manifest.dump(), false); !saved) return saved;
    const auto& project = session_.project();
    auto status = process_.start(tools_.compiler, {"--events", "--game", project.game, "--assets", project.assetRoot(),
        "--compiled-assets", path::join(root_, "CompiledAssets"), "--archive", archive_, "--inputs", inventory}, root_, &lease_);
    if (status) state_ = State::Building;
    return status;
}

void Build::observeInputs()
{
    if (stale_ || inputs_.empty()) return;
    bool changed = session_.index().size() != inputs_.size();
    for (const auto& [name, doc] : session_.documents()) {
        (void)name;
        if (doc->modified() || doc->conflict || doc->missing) changed = true;
    }
    for (const auto& [name, entry] : session_.index()) {
        auto it = inputs_.find(name);
        if (it == inputs_.end() || it->second.first != entry.stamp || it->second.second != entry.fingerprint) {
            changed = true;
            break;
        }
    }
    if (changed) {
        stale_ = true;
        write("Inputs changed. Build results are out of date. Build again before playing.\n");
    }
}

Status Build::verify()
{
    auto stamp = fs::fileStamp(archive_);
    if (!stamp || stamp->links > 1) return invalid("Missing or linked game archive.");
    archiveStamp_ = *stamp;
    auto info = fs::linkInfo(archive_);
    if (!info || info->type != fs::FileType::Regular || info->size != events_.bytes)
        return invalid("Published game archive missing or incomplete.");
    auto index = openGameArchive(archive_);
    if (!index) return std::unexpected(index.error());
    verified_ = 0;
    hash_ = 14695981039346656037ull;
    state_ = State::Verifying;
    write("Verifying archive\n");
    return {};
}

// Bound work between event loop turns even for games with large audio tracks.
void Build::checkArchive()
{
    auto bytes = fs::readFileRange(archive_, verified_, 4 * 1024 * 1024);
    if (!bytes || bytes->empty() || bytes->size() > events_.bytes - verified_)
        return finish(State::Failed, "Archive truncated or changed during verification.");
    for (auto byte : *bytes) hash_ = (hash_ ^ std::to_integer<unsigned>(byte)) * 1099511628211ull;
    verified_ += bytes->size();
    if (verified_ < events_.bytes) return;
    if (auto status = session_.refresh(); !status) return finish(State::Failed, status.error().message);
    observeInputs();
    if (stale_) return finish(State::Failed, "Inputs changed during compilation.");
    auto stamp = fs::fileStamp(archive_);
    if (!stamp || *stamp != archiveStamp_ || hash_ != events_.fingerprint)
        return finish(State::Failed, "Game archive differs from compiler output.");
    write("Build succeeded. " + archive_ + "\n");
    if (export_) {
        if (events_.compatibility != SCHUIMM_COMPAT) return finish(State::Failed,"Mismatched host compiler.");
        state_ = State::Exporting;
        std::map<std::string,std::uint64_t> inputs;
        for (const auto& [name,entry] : inputs_) inputs.emplace(name,entry.second);
        export_->prepare(archive_,events_.bytes,events_.fingerprint,std::move(inputs));
        return;
    }
    if (operation_ != Operation::Run) return finish(State::Succeeded, "Ready");
    if (auto status = launch(); !status) finish(State::Failed, "Launch failed. " + status.error().message);
}

Status Build::launch()
{
    state_ = State::Launching;
    if (!regular(tools_.player)) return invalid("Missing development player: " + tools_.player);
    if (auto s = prepareData(); !s) return s;
    write("\nPlaytest  " + archive_ + "\n");
    deadline_ = Clock::now() + std::chrono::seconds(60);
    std::vector<std::string> arguments{"--development-v1", data_, session_.project().game,
                                       "--game", archive_, "--save-dir", path::join(data_, "Saves")};
    if (tools_.smokeFrames) arguments.insert(arguments.end(), {"--frames", std::to_string(tools_.smokeFrames)});
    return process_.start(tools_.player, arguments, data_, &lease_);
}

void Build::write(std::string_view message)
{
    output_.append(message);
    if (output_.size() > 262144) {
        auto cut = output_.size() - 262144;
        while ((static_cast<unsigned char>(output_[cut]) & 0xc0) == 0x80) ++cut;
        output_.erase(0, cut);
    }
}

std::string Build::takeOutput() { return std::exchange(output_, {}); }

void Build::lines(std::string& pending, const std::string& chunk, bool runtime, bool end)
{
    pending += chunk;
    std::size_t start = 0;
    while (start < pending.size()) {
        auto stop = pending.find('\n', start);
        if (stop == pending.npos && !end && pending.size() - start <= 65536) break;
        if (stop == pending.npos) stop = pending.size();
        auto line = std::string_view(pending).substr(start, stop - start);
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (runtime && line == "SCHUIMM-PLAYER-READY 1" && state_ == State::Launching) {
            ready_ = true;
            state_ = State::Playing;
            write("Game running\n");
        } else {
            if (runtime) write("[Player] ");
            else write("[stderr] ");
            write(utf8::isValid(line) && !line.contains('\0') ? line : "[invalid or oversized output]");
            write("\n");
        }
        start = stop + 1;
    }
    pending.erase(0, start);
}

void Build::report()
{
    delivered_ = events_.reports.size();
    session_.setCompilerProblems(id_, events_.reports);
}

void Build::finish(State state, std::string message)
{
    if (state == State::Failed) {
        events_.reports.push_back({{}, message, {}});
        report();
    }
    state_ = state;
    write(message + "\n");
    if (export_ && state != State::Succeeded) write(export_->unpublished());
    export_.reset();
    lease_.release();
}

void Build::cancel()
{
    if (state_ == State::Checking || state_ == State::Exporting || state_ == State::Publishing) {
        export_->cancel();
        return;
    }
    if (state_ == State::Verifying) return finish(State::Cancelled, "Build cancelled");
    if (state_ == State::Building) {
        state_ = State::Cancelling;
        deadline_ = Clock::now();
        write("Cancelling build\n");
    } else if (state_ == State::Launching || state_ == State::Playing) {
        process_.closeInput();
        state_ = State::Stopping;
        deadline_ = Clock::now() + std::chrono::seconds(3);
        write("Requesting game shutdown\n");
    }
}

void Build::tick()
{
    if (!active()) return;
    if (state_ == State::Checking || state_ == State::Exporting || state_ == State::Publishing) {
        write(export_->output());
        auto result = export_->poll();
        if (!result) return;
        write(export_->output());
        if (export_->cancelled() && (!*result || state_ != State::Publishing))
            return finish(State::Cancelled,"Export cancelled. See Output for published targets and staging paths.");
        if (!*result) return finish(State::Failed,"Export failed. "+result->error().message);
        if (state_ == State::Checking) {
            if (auto s=begin(); !s) finish(State::Failed,"Build failed. "+s.error().message);
        } else if (state_ == State::Exporting) {
            if (auto s=session_.refresh(); !s) return finish(State::Failed,s.error().message);
            observeInputs();
            if (stale_) return finish(State::Failed,"Project changed during export. Export again.");
            state_ = State::Publishing;
            export_->commit();
        } else {
            lastExport_ = export_->destination();
            finish(State::Succeeded,"Export complete. "+lastExport_);
        }
        return;
    }
    if (state_ == State::Verifying) return checkArchive();
    if (state_ == State::Launching && Clock::now() >= deadline_) {
        timedOut_ = true;
        write("Player startup timed out\n");
        cancel();
    }
    if ((state_ == State::Stopping || state_ == State::Cancelling) && Clock::now() >= deadline_) {
        if (!process_.terminate()) write("Unable to terminate child. Retrying.\n");
        deadline_ = Clock::now() + std::chrono::seconds(1);
    }
    std::string output, errors;
    auto exit = process_.poll(output, errors);
    lines(err_, errors, false, exit.has_value());
    if (!locked()) {
        lines(out_, output, true, exit.has_value());
        if (!exit) return;
        const auto code = " (exit " + std::to_string(*exit) + ")";
        if (timedOut_) finish(State::Failed, "Player startup timed out" + code);
        else if (state_ == State::Stopping) finish(State::Stopped, "Game stopped" + code);
        else if (!ready_) finish(State::Failed, "Player did not initialise. Check player version and runtime output" + code);
        else if (*exit != 0) finish(State::Failed, "Game terminated unexpectedly" + code);
        else finish(State::Stopped, "Game closed" + code);
        return;
    }
    events_.consume(output);
    write(events_.log);
    events_.log.clear();
    if (delivered_ != events_.reports.size()) report();
    if (!exit) {
        if (!events_.error.empty() && state_ == State::Building) (void)process_.terminate();
        return;
    }
    const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started_);
    write("Compiler exit " + std::to_string(*exit) + ", " + std::to_string(duration.count()) + " ms\n");
    if (state_ == State::Cancelling) return finish(State::Cancelled, "Build cancelled");
    if (!events_.successful(*exit)) {
        // A guarded read may already have rejected a changed source.
        if (!session_.refresh()) stale_ = true;
        observeInputs();
        const auto reason = !events_.error.empty() ? events_.error :
            events_.reports.empty() ? "Compiler failed or did not complete protocol v1. Check the bundled compiler." :
                                      "See Problems and Output.";
        return finish(State::Failed, "Build failed. " + reason);
    }
    if (auto status = verify(); !status) finish(State::Failed, "Build failed. " + status.error().message);
}
} // namespace schuimm::editor

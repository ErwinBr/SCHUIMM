#include "ResourceDesk.h"
#include <algorithm>
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include <wx/progdlg.h>

namespace kit {
using namespace schuimm::editor;

bool ResourceDesk::available(int id) const
{
    if (!build_ || busy_) return false;
    switch (id) {
        case CancelBuild: return build_->locked() && build_->state() != State::Cancelling;
        case OpenExport: return !build_->lastExport().empty();
        case StopGame: return build_->state() == State::Launching || build_->state() == State::Playing;
        case OpenData: case ClearOutput: case FollowOutput: return true;
        default: return !build_->active();
    }
}

void ResourceDesk::flushOutput()
{
    auto chunk = build_->takeOutput();
    if (chunk.empty()) return;
    long first = 0, last = 0;
    output_->GetSelection(&first, &last);
    const auto oldEnd = output_->GetLastPosition();
    const bool follow = follow_ && first == last && last == oldEnd;
    output_->Freeze();
    output_->AppendText(text(chunk));
    const auto trim = output_->GetLastPosition() - 262144L;
    if (trim > 0) output_->Remove(0, trim);
    if (follow) {
        output_->SetInsertionPointEnd();
        output_->ShowPosition(output_->GetLastPosition());
    } else {
        const auto removed = std::max(0L, trim);
        output_->SetSelection(std::max(0L, first - removed), std::max(0L, last - removed));
        output_->ShowPosition(std::max(0L, first - removed));
    }
    output_->Thaw();
}

void ResourceDesk::buildCommand(int id)
{
    switch (id) {
        case OpenExport: wxLaunchDefaultApplication(text(build_->lastExport())); return;
        case ReleaseSettings: case ExportGame:
            busy_ = true;
            exportDialog(id == ReleaseSettings);
            busy_ = false;
            break;
        case ClearOutput: output_->ChangeValue(""); return;
        case FollowOutput:
            follow_ = !follow_;
            if (follow_) output_->SetInsertionPointEnd();
            return;
        case OpenData:
            if (report(build_->prepareData()) && !wxLaunchDefaultApplication(text(build_->data())))
                wxMessageBox(text(build_->data()), "Playtesting Data", wxOK, this);
            return;
        case CancelBuild: case StopGame: build_->cancel(); break;
        case Clean:
            if (wxMessageBox("Remove this project's compiled assets and archive? Playtesting saves will be kept.",
                             "Clean Build Output", wxYES_NO | wxNO_DEFAULT, this) == wxYES)
                report(build_->clean());
            break;
        default:
            session_->endTyping();
            (void)build_->start(id == RunGame ? Operation::Run : id == Rebuild ? Operation::Rebuild : Operation::Build);
            break;
    }
    flushOutput();
    update();
}

bool ResourceDesk::stopBeforeClosing()
{
    if (!build_->active()) return true;
    busy_ = true;
    const auto question = build_->locked() ? "Cancel the current build and close the project?" :
                                            "Stop the game and close the project?";
    if (wxMessageBox(question, "Close Project", wxYES_NO | wxNO_DEFAULT, this) != wxYES) {
        busy_ = false;
        return false;
    }
    build_->cancel();
    wxProgressDialog progress("Close Project", "Waiting for the development process to stop…", 100, this,
                              wxPD_APP_MODAL | wxPD_CAN_ABORT);
    while (build_->active() && progress.Pulse()) {
        build_->tick();
        wxMilliSleep(15);
    }
    busy_ = false;
    flushOutput();
    update();
    return !build_->active();
}
} // namespace kit

bool kit::ResourceDesk::buildSmoke(int& stage, bool actor, bool compileOnly, bool& done)
{
    using namespace schuimm;
    const auto& game = session_->project().game;
    const std::string file = "Scripts/Game.sch";
    auto navigate = [&](const std::string& path) {
        const auto issues = displayed_;
        for (const auto& issue : issues)
            if (issue.origin == Origin::Compiler && issue.path == path && jumpTo(issue))
                return !active()->editor()->GetSelectedText().empty();
        return false;
    };
    if (stage == 0) {
        if (!available(BuildGame)) return false;
        if (actor) { stage = 4; return command(RunGame); }
        if (!show(game) || !show(file) || !command(BuildGame) || !available(CancelBuild) ||
            available(RunGame) || !active()->editor()->GetReadOnly()) return false;
        stage = 1;
        return command(CancelBuild);
    }
    const auto state = build_->state();
    if (build_->active() && (state != State::Playing || stage == 6)) return true;
    if (stage == 1) {
        if (state != State::Cancelled || !session_->edit(game, session_->source(game) + "\n") ||
            !session_->edit(file, "func start_game():\n\tbad_call()\n")) return false;
        stage = 2;
        return command(RunGame) && !active()->doc->modified() && !session_->documents().at(game)->modified();
    }
    if (stage == 2) {
        if (state != State::Failed || !navigate(file)) return false;
        const auto& model = session_->model(game);
        auto width = std::ranges::find_if(model.fields, [](const auto& f) { return f.pointer == "/resolution/width"; });
        if (width == model.fields.end() ||
            !session_->property(game, static_cast<std::size_t>(width - model.fields.begin()), Change::Set, "0"))
            return false;
        stage = 3;
        return command(BuildGame);
    }
    if (stage == 3) {
        if (state != State::Failed || !navigate(game) || !session_->undo()) return false;
        if (!session_->edit(file,
            "func start_game():\n\tchange_room(start)\n\twait(0.1)\n"
            "\tif has_save(\"trial\"):\n\t\tvar loaded: bool = load_game(\"trial\")\n\t\treturn\n"
            "\tvar marked: bool = save_game(\"marker\")\n"
            "\tif save_game(\"trial\") and has_save(\"marker\"):\n"
            "\t\tvar deleted: bool = delete_save(\"marker\")\n\t\tprint(\"Save ready\")\n\t\treturn\n"
            "\tprint(\"Save restored\")\n\tquit_game()\n")) return false;
        stage = compileOnly ? 7 : 4;
        return command(compileOnly ? Rebuild : RunGame);
    }
    if (stage == 7) {
        done = true;
        return state == State::Succeeded && build_->events().converted && build_->clean().has_value();
    }
    if (stage == 4) {
        if (state != State::Playing || !available(StopGame) || available(Clean) || available(BuildGame)) return false;
#ifdef __APPLE__
        // Readiness alone does not mean macOS handed the player the foreground.
        // Allow asynchronous activation up to twelve 250 ms smoke-test ticks.
        if (actor && !playtestIsFrontmost(build_->playerPid())) {
            if (++activationChecks_ < 12) return true;
            std::fprintf(stderr, "Playtest did not become the foreground application\n");
            return false;
        }
#endif
        if (!actor && !output_->GetValue().Contains("Save ready")) return true;
        if (!actor && (!show(file) || active()->editor()->GetReadOnly() ||
            !session_->edit(file, session_->source(file) + "\n") || !session_->undo())) return false;
        stage = 5;
        return command(StopGame);
    }
    if (state != State::Stopped || !output_->GetValue().Contains("Game running") ||
        !output_->GetValue().Contains("Resources ready") ||
        !fs::fileInfo(path::join(build_->data(), "Logs/Launcher.log"))) return false;
    if (!actor && stage == 5) { stage = 6; return command(RunGame); }
    if (stage == 6 && !output_->GetValue().Contains("Save restored")) return false;
    done = true;
    return actor || build_->clean().has_value();
}

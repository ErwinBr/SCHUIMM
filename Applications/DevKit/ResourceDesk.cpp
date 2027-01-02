#include "Resource/Image/ImageEncoder.h"
#include "ResourceDesk.h"
#include "AnimationDialogs.h"
#include "SheetDialogs.h"
#include "VisualPanel.h"
#include "Properties.h"
#include "Fields.h"
#include "RigDialogs.h"
#include <wx/choicdlg.h>
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Core/Common/Identifier.h"

#include <wx/artprov.h>
#include <wx/propgrid/propgrid.h>
#include <wx/dnd.h>
#include <wx/imaglist.h>
#include <wx/listctrl.h>
#include <wx/modalhook.h>
#include <wx/progdlg.h>
#include <wx/tokenzr.h>
#include <algorithm>
#include <set>
#include <cstdio>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
namespace {
// Smoke tests only: the canvas of a room, an interface or a definition.
VisualPanel* scenePanel(DocumentPage* page) { return static_cast<VisualPanel*>(page->visual); }
enum Action {
    SaveAll = wxID_HIGHEST + 100, CloseOthers, CloseAll, Jump, OpenResource, ElementProperties, TransformSelection, NewTyped, RegisterExisting, RefreshIndex, NewFolder, NewResource, Import, ImportFolder,
    Rename, MoveResource, Duplicate, Delete, Register, Unregister, External, PhysicalView, ProjectView, Reveal, Resolve, Repair, Recover,
    FindNext, FindPrevious, ReplaceEvery, FindFiles, IndentBlock, UnindentBlock, Complete, Signature, Related
};
// Keep the menu bar stable. A context menu lists only actions for its target.
void resources(wxMenu& menu, const std::function<bool(int)>& include = {})
{
    bool separator = false;
    auto add = [&](int id, const wxString& label) {
        if (include && !include(id)) return;
        if (separator && menu.GetMenuItemCount()) menu.AppendSeparator();
        separator = false;
        menu.Append(id, label);
    };
    add(NewResource, "New Resource…\tCtrl+Shift+N");
    add(NewFolder, "New Folder…");
    add(Import, "Import Files…\tCtrl+I");
    add(ImportFolder, "Import Folder…");
    separator = true;
    add(Register, "Register in Game…");
    add(Unregister, "Unregister from Game…");
    separator = true;
    add(Rename, "Rename…");
    add(MoveResource, "Move…");
    add(Duplicate, "Duplicate…");
    add(Delete, "Delete…");
    separator = true;
    add(External, "Open Externally");
    add(PhysicalView, "Show in File Explorer");
    add(ProjectView, "Show in Project Explorer");
    add(Reveal, "Show Containing Folder");
    add(RefreshIndex, "Refresh and Validate\tCtrl+Shift+V");
}

std::string join(const std::string& folder, const std::string& file)
{
    return folder.empty() || folder == "." ? file : folder + "/" + file;
}

wxString users(const Session& session, const std::string& name)
{
    wxString result;
    for (const auto& file : session.dependents(name)) result += "\n• " + text(file);
    return result;
}

bool confirm(wxWindow* parent, const wxString& message)
{
    return wxMessageBox(message, "Confirm Project Change", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, parent) == wxYES;
}

std::string newIdentifier(wxWindow* parent, const Session& session, Kind kind, const wxString& label, const wxString& title)
{
    return askIdentifier(parent, label, title, {}, [&](const std::string& id) -> std::string {
        if (namesEntity(kind, "/id"))
            if (auto problem = entityNameProblem(id); !problem.empty()) return problem;
        if (!isValidIdentifier(id)) return "Use a letter or underscore followed by letters, digits or underscores.";
        for (const auto& key : session.choices(kind))
            if (session.model(key).id == id) return "Identifier already used by " + key;
        return {};
    });
}
} // namespace

void ResourceDesk::menus(wxMenuBar* bar, wxMenu* file)
{
    file->AppendSeparator();
    file->Append(wxID_SAVE, "&Save\tCtrl+S");
    file->Append(SaveAll, "Save All\tCtrl+Shift+S");
    file->Append(wxID_CLOSE, "Close Document\tCtrl+W");
    file->Append(CloseOthers, "Close Other Documents");
    file->Append(CloseAll, "Close All Documents");
    file->AppendSeparator();
    auto* edit = new wxMenu;
    edit->Append(wxID_UNDO, "Undo\tCtrl+Z");
    edit->Append(wxID_REDO, "Redo\tCtrl+Shift+Z");
    edit->AppendSeparator();
    edit->Append(wxID_CUT);
    edit->Append(wxID_COPY);
    edit->Append(wxID_PASTE);
    edit->Append(wxID_SELECTALL);
    edit->AppendSeparator();
    edit->Append(wxID_FIND, "Find…\tCtrl+F");
    edit->Append(FindNext, "Find Next\tF3");
    edit->Append(FindPrevious, "Find Previous\tShift+F3");
    edit->Append(wxID_REPLACE, "Replace…\tCtrl+Alt+F");
    edit->Append(ReplaceEvery, "Replace All…\tCtrl+Alt+R");
    edit->Append(FindFiles, "Find in Files…\tCtrl+Shift+F");
    edit->Append(IndentBlock, "Indent\tCtrl+]");
    edit->Append(UnindentBlock, "Unindent\tCtrl+[");
#ifdef __WXOSX__
    edit->Append(Complete, "Complete Script Name\tRawCtrl+Space");
    edit->Append(Signature, "Native Signature\tRawCtrl+Shift+Space");
#else
    edit->Append(Complete, "Complete Script Name\tCtrl+Space");
    edit->Append(Signature, "Native Signature\tCtrl+Shift+Space");
#endif
    edit->Append(Related, "Open Related Script or Resource…\tF12");
    edit->Append(Jump, "Go to Line…\tCtrl+G");
    bar->Append(edit, "&Edit");
    auto* menu = new wxMenu;
    resources(*menu);
    menu->AppendSeparator();
    menu->Append(Resolve, "Resolve Active Document…");
    menu->Append(Repair, "Repair External Move…");
    menu->Append(Recover, "Review Recovery Copies…");
    bar->Append(menu, "&Resources");
}

ResourceDesk::ResourceDesk(wxWindow* parent, wxNotebook* book, Preferences& prefs)
    : wxPanel(parent), prefs_(prefs), book_(book), timer_(this)
{
    createExplorers();
    wxGetTopLevelParent(this)->Bind(wxEVT_UPDATE_UI, &ResourceDesk::updateResourceMenu, this, OpenResource, Recover);
    Bind(wxEVT_TIMER, &ResourceDesk::timer, this);
    Bind(wxEVT_FSWATCHER, [this](wxFileSystemWatcherEvent& event) {
        if (!session_) return;
        pending_ = 2;
        session_->cancelScan();
        const auto prefix = session_->project().assetRoot() + "/";
        auto from = path::normalise(utf8(event.GetPath().GetFullPath()));
        if (from.starts_with(prefix) && dirty_.size()<1024) dirty_.push_back(from.substr(prefix.size()));
        else verifyPending_ = true;
        if (event.GetChangeType() != wxFSW_EVENT_RENAME) return;
        auto to = path::normalise(utf8(event.GetNewPath().GetFullPath()));
        if (from != to && from.starts_with(prefix) && to.starts_with(prefix) && hints_.size() < 1024)
            hints_.push_back({from.substr(prefix.size()), to.substr(prefix.size()), true});
    });
}

void ResourceDesk::connect(wxTextCtrl* inspector, wxTextCtrl* problems, wxTextCtrl* output)
{
    output_ = output;
    output_->SetFont(font(*output, Style::Code));
    inspector_ = inspector;
    auto* host = inspector_->GetParent();
    fields_ = new wxPropertyGrid(host,wxID_ANY,wxDefaultPosition,wxDefaultSize,
        wxPG_SPLITTER_AUTO_CENTER | wxPG_TOOLTIPS | wxPG_BOLD_MODIFIED | wxBORDER_NONE);
    fields_->SetName("Room element properties");
    // wxPropertyGrid defaults to small controls on macOS.
    fields_->SetWindowVariant(inspector_->GetWindowVariant());
    fields_->SetFont(inspector_->GetFont());
    fields_->Hide();
    host->GetSizer()->Add(fields_,1,wxEXPAND);
    fields_->Bind(wxEVT_PG_CHANGED,[this](wxPropertyGridEvent& e) {
        auto* page = active();
        if (changingField_ || !session_ || !page || !page->designing() || !commitField_ ||
            inspected_.lock() != page->doc || inspectedNode_!=page->visual->nodeKey() || inspectedKeys_ != page->visual->selected() ||
            page->visual->revision() != inspectedRevision_ || build_->locked()) return;
        // Never destroy an editor while the native grid is dispatching its event.
        changingField_ = true;
        auto commit = commitField_;
        commit(utf8(e.GetPropertyName()),e.GetValue());
        changingField_ = false;
        commitField_ = {};
        CallAfter([this] { if (session_) inspect(); });
    });
    book_->Bind(wxEVT_NOTEBOOK_PAGE_CHANGED,[this](wxBookCtrlEvent& e) {
        // Closing a tab can activate another preview during a command.
        if (session_) {
            for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
                auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i));
                if (page && page->visual && page != active()) page->visual->suspend();
            }
            if (auto* page = active(); page && page->designing()) {
                if (!busy_) page->visual->sync(build_->locked());
                page->visual->resume();
                if (!busy_ && !updating_) visualSelection();
            }
        }
        e.Skip();
    });
    problems_ = problems;
    problems_->Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { showProblem(); });
}

void ResourceDesk::showFields(DesignView* visual)
{
    if (!fields_ || changingField_) return;
    const bool same = visual && inspectedNode_==visual->nodeKey() && inspected_.lock() == active()->doc && inspectedKeys_ == visual->selected() &&
                      fields_->IsShown();
    if (same && commitField_ && inspectedRevision_==visual->revision() && writable_==visual->canModifyEntries()) return;
    if (!visual && !fields_->IsShown()) return;
    // Keep collapsed sections and keyboard navigation when one value changes.
    const auto state = same ? fields_->SaveEditableState() : wxString{};
    fields_->Freeze();
    commitField_ = {};
    fields_->Clear();
    inspected_.reset();
    if (visual) {
        inspected_ = active()->doc;
        inspectedKeys_ = visual->selected();
        inspectedNode_=visual->nodeKey();
        inspectedRevision_ = visual->revision();
        writable_ = visual->canModifyEntries();
        commitField_ = visual->inspect(*fields_);
        fields_->Enable(writable_);
    }
    const bool show = bool(commitField_);
    inspector_->Show(!show);
    fields_->Show(show);
    inspector_->GetParent()->Layout();
    if (show && same) fields_->RestoreEditableState(state);
    else if (show) fields_->Scroll(0,0);
    fields_->Thaw();
}

void ResourceDesk::showProblem()
{
    if (!session_) return;
    long x = 0, y = 0;
    if (!problems_->PositionToXY(problems_->GetInsertionPoint(), &x, &y) || y < 0 ||
        static_cast<std::size_t>(y) >= displayed_.size()) return;
    const auto target = displayed_[static_cast<std::size_t>(y)];
    jumpTo(target);
}

bool ResourceDesk::jumpTo(const Problem& target)
{
    if (!session_ || (!session_->index().contains(target.path) && !session_->documents().contains(target.path))) return false;
    select(target.path);
    if (!editable(target.path) || (session_->index().contains(target.path) &&
        session_->index().at(target.path).kind == Kind::Folder)) return false;
    auto* page = show(target.path);
    if (!page) return false;
    if (target.revision && sourceRevision(page->doc->text) != target.revision) {
        wxMessageBox("The source changed. Refresh the results before navigating.", "Source Changed", wxOK, this);
        return false;
    }
    if (page->designing() && target.hasTrustedLocation() && !target.line &&
        page->visual->navigateGeometry(target.pointer)) return true;
    page->navigate(target);
    return true;
}

bool ResourceDesk::report(Status status)
{
    if (status) return true;
    wxMessageBox(text(status.error().message), "Resource Management", wxOK | wxICON_ERROR, this);
    return false;
}

DocumentPage* ResourceDesk::active() const { return dynamic_cast<DocumentPage*>(book_->GetCurrentPage()); }

void ResourceDesk::label(DocumentPage* page)
{
    const auto& d = *page->doc;
    auto title = text(path::fileName(d.path));
    if (d.modified()) title += " *";
    const auto severity = session_->severity(d.path);
    if (d.conflict || d.missing || !d.model.supported || severity == Severity::Error) title += " !";
    else if (severity == Severity::Warning) title += " [warning]";
    else if (severity == Severity::Info) title += " [info]";
    const auto index = book_->FindPage(page);
    if (index != wxNOT_FOUND) book_->SetPageText(static_cast<std::size_t>(index), title);
    page->SetToolTip(text(d.path));
}

DocumentPage* ResourceDesk::show(const std::string& name)
{
    auto doc = session_->open(name);
    if (!doc) { report(std::unexpected(doc.error())); return nullptr; }
    for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
        auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i));
        if (page && page->doc == *doc) { book_->SetSelection(i); return page; }
    }
    auto* page = new DocumentPage(book_, *session_, *doc, prefs_, [this] {
        idle_ = 2;
        if (auto* current = active()) {
            resourcePending_ |= !current->script();
            label(current);
        }
    }, [this] { visualSelection(); });
    book_->AddPage(page, text(path::fileName(name)), true);
    page->editor()->SetReadOnly(build_->locked());
    if (page->visual) {
        page->visual->clipboard = roomClipboard_;
        page->visual->copiedExposures = exposures_;
        page->visual->openPart=[this](const auto& file,const auto& pointer) { jumpTo({file,"",pointer}); };
        page->visual->openAsset=[this](const auto& file){openAsset(file);};
        page->visual->behaviour=[this](const auto& object){behaviour(object);};
        page->visual->sync(build_->locked());
        idle_ = 1; // Publish initial Design diagnostics outside the explorer event.
    }
    label(page);
    if (page->script()) update();
    return page;
}

void ResourceDesk::revealEdits()
{
    // A reference repair can bring previously closed resources into the session.
    std::set<std::string> missing;
    for (auto& [file,doc] : session_->documents()) if (doc->modified()) missing.insert(file);
    if (missing.empty()) return;
    auto* previous=active();
    for (std::size_t i=0;i<book_->GetPageCount();++i)
        if (auto* page=dynamic_cast<DocumentPage*>(book_->GetPage(i))) missing.erase(page->doc->path);
    for (const auto& file : missing) show(file);
    if (previous && !missing.empty()) book_->SetSelection(static_cast<std::size_t>(book_->FindPage(previous)));
}

void ResourceDesk::update()
{
    if (!session_) return;
    revealEdits();
    build_->observeInputs();
    wxString errors;
    displayed_ = session_->problems();
    for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
        auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i));
        if (!page || !page->visual) continue;
        page->editor()->SetReadOnly(build_->locked());
        page->sync();
        for (auto& issue : page->visual->diagnostics()) {
            const bool reported = !issue.pointer.empty() && std::ranges::any_of(session_->problems(),[&](const auto& prior) {
                return prior.path == issue.path && prior.origin == Origin::Resource &&
                       (prior.pointer == issue.pointer || prior.pointer.starts_with(issue.pointer + "/"));
            });
            if (!reported) displayed_.push_back(std::move(issue));
        }
    }
    for (const auto& problem : displayed_) {
        auto line = text(problem.message);
        line.Replace("\n", " ");
        const wxString origin = problem.origin == Origin::Lexer ? "Lexer" :
                                problem.origin == Origin::Compiler ? "Compiler" : "Resource";
        const wxString severity = problem.severity == Severity::Warning ? "warning" :
                                  problem.severity == Severity::Info ? "info" : "error";
        auto location = problem.path.empty() ? wxString("Project") : text(problem.path);
        if (problem.build && build_->stale()) location = "Out of date  " + location;
        if (problem.build) location = text("Build " + std::to_string(*problem.build) + "  ") + location;
        if (problem.line) location += wxString::Format(":%d:%d", problem.line, problem.column);
        errors += origin + " " + severity + "  " + location + "  " + text(problem.pointer) + "  " + line + "\n";
    }
    for (const auto& move : session_->moves())
        errors += "Missing " + text(move.from) + " → " + text(move.to) + "  ·  Resources → Repair External Move\n";
    problems_->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
    problems_->ChangeValue(errors);
    for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
        if (auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i))) {
            if (!page->visual) page->sync();
            page->editor()->SetReadOnly(build_->locked());
            label(page);
        }
    }
    updateTree();
    watch();
}

bool ResourceDesk::save(DocumentPage* page)
{
    if (!page) return false;
    auto& d = *page->doc;
    if (session_->needsSaveConfirmation(d) &&
        !confirm(this, "Save " + text(d.path) + " with errors? It may not compile.")) return false;
    return report(session_->save(d.path));
}

bool ResourceDesk::saveAffected(const std::string& path, bool includeUsers)
{
    auto files = includeUsers ? session_->dependents(path) : std::vector<std::string>{};
    std::vector<std::string> dirty;
    wxString names;
    for (const auto& [key, document] : session_->documents()) {
        if (!within(key, path) && std::ranges::find(files, key) == files.end()) continue;
        if (includeUsers && classify(key) == Kind::Script) continue;
        if (document->modified()) {
            dirty.push_back(key);
            names += "\n• " + text(key);
        }
    }
    if (dirty.empty()) return true;
    if (!confirm(this, "Save these affected documents before continuing? Saved changes remain on disk even if the operation fails." + names))
        return false;
    for (const auto& key : dirty)
        if (!report(session_->save(key))) return false;
    return true;
}

bool ResourceDesk::closePages(bool all, bool except, bool simulateCancel)
{
    revealEdits();
    std::vector<DocumentPage*> pages;
    session_->validate();
    for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
        auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i));
        if (!page || (!all && page != active()) || (except && page == active())) continue;
        pages.push_back(page);
        if (!page->doc->modified() && !page->doc->missing && !page->doc->conflict) continue;
        wxMessageDialog dialog(this, "Save changes to " + text(page->doc->path) + "?", "Close Document",
                                wxYES_NO | wxCANCEL | wxICON_QUESTION);
        dialog.SetYesNoLabels("Save", "Discard");
        const auto choice = simulateCancel ? wxID_CANCEL : dialog.ShowModal();
        if (choice == wxID_CANCEL || (choice == wxID_YES && !save(page))) return false;
    }
    for (auto* page : pages) {
        if (!report(session_->close(page->doc->path, true))) return false;
        book_->DeletePage(static_cast<std::size_t>(book_->FindPage(page)));
    }
    return true;
}

bool ResourceDesk::release()
{
    if (!session_) return true;
    if (!stopBeforeClosing() || !closePages(true)) return false;
    timer_.Stop();
    watcher_.reset();
    dirty_.clear();
    verifyPending_ = false;
    hints_.clear();
    watched_.clear();
    selected_ = {};
    visualOwner_.reset();
    displayed_.clear();
    idle_ = 0;
    resourcePending_ = false;
    build_.reset();
    showFields(nullptr);
    session_.reset();
    updateTree();
    return true;
}

void ResourceDesk::attach(std::unique_ptr<Session> session)
{
    session_ = std::move(session);
    roomClipboard_ = makeRoomClipboard();
    exposures_ = std::make_shared<visual::ExposureClipboard>();
    auto bin = fs::executableDirectory();
    auto base = fs::userDataDirectory();
    auto tools = bin ? HostTools::beside(*bin) : HostTools{};
    if (wxTheApp->argc > 1 && wxString(wxTheApp->argv[1]).StartsWith("--test-")) tools.smokeFrames = 100000;
    build_ = std::make_unique<Build>(*session_, std::move(tools),
                                     base ? path::join(*base, "org.schuimm.devkit") : std::string{});
    for (auto* side : {&project_, &files_}) {
        side->filter->ChangeValue("");
        side->initial = true;
        side->expanded.clear();
    }
    source_ = &project_;
    selected_ = {session_->project().game, {}};
    idle_ = pending_ = ticks_ = 0;
    recover();
    update();
    highlight(project_, true);
    timer_.Start(50);
}

void ResourceDesk::watch()
{
    std::vector<std::string> folders{session_->project().assetRoot()};
    for (const auto& name : session_->choices(Kind::Folder)) folders.push_back(session_->absolute(name));
    if (folders == watched_) return;
    watched_ = folders;
    wxLogNull quiet;
    watcher_ = std::make_unique<wxFileSystemWatcher>();
    watcher_->SetOwner(this);
    for (const auto& folder : folders) {
        if (!watcher_->Add(wxFileName::DirName(text(folder)), wxFSW_EVENT_CREATE | wxFSW_EVENT_RENAME |
                           wxFSW_EVENT_DELETE | wxFSW_EVENT_MODIFY)) {
            watcher_.reset(); // Polling and focus checks continue.
            break;
        }
    }
}

void ResourceDesk::activated() { if (session_) pending_ = 1; }

void ResourceDesk::timer(wxTimerEvent&)
{
    // Native pipe draining and exit monitoring continue independently. Defer
    // session changes, diagnostic navigation and launches during modal commands.
    if (!session_ || busy_ || files_.tree->HasCapture()) return;
    const auto state = build_->state();
    const auto revision = session_->revision();
    build_->tick();
    flushOutput();
    if (build_->state() != state || session_->revision() != revision) update();
#ifdef __APPLE__
    // Only hand off once, after the player has created its window and reported ready.
    // Later ticks must let the designer switch back to the editor.
    if (state == State::Launching && build_->state() == State::Playing) activatePlaytest(build_->playerPid());
#endif
    if (++pulse_ % 6) return;
    for (auto* window : wxTopLevelWindows) {
        auto* dialog = dynamic_cast<wxDialog*>(window);
        if (dialog && dialog->IsModal()) return;
    }
    ++ticks_;
    bool repaint = false;
    if (idle_ && !--idle_) {
        if (resourcePending_) session_->validate();
        else session_->validateScripts();
        resourcePending_ = false;
        repaint = true;
    }
    if (ticks_ % 200 == 0) verifyPending_ = true;
    if (build_->active()) session_->cancelScan();
    if (session_->scanning()) {
        const auto previous = session_->revision();
        auto status = session_->pollScan(hints_);
        if (!session_->scanning() && !pending_) hints_.clear();
        if (!status) {
            problems_->ChangeValue(text(status.error().message));
            problems_->SetForegroundColour(colour(Role::Error));
            watcher_.reset();
            return;
        }
        repaint |= previous != session_->revision();
    }
    if (!build_->active() && !session_->scanning() &&
        ((pending_ && !--pending_) || verifyPending_ || ticks_ % 30 == 0)) {
        if (session_->startScan(verifyPending_,dirty_)) {
            dirty_.clear();
            verifyPending_ = false;
        }
    }
    if (repaint) {
        build_->observeInputs();
        update();
    }
    if (ticks_ % 15 == 0) {
        if (auto s = session_->checkpoint(); !s) problems_->AppendText("\nRecovery failed. " + text(s.error().message));
    }
}

void ResourceDesk::recover()
{
    auto records = session_->recoveries(true);
    if (!records) { report(std::unexpected(records.error())); return; }
    for (const auto& copy : *records) {
        if (copy.path.empty()) {
            wxMessageBox("Damaged recovery copy. Inspect " + text(copy.record), "Recovery", wxOK | wxICON_WARNING, this);
            continue;
        }
        const bool open = session_->documents().contains(copy.path);
        wxMessageDialog dialog(this, "Recover unsaved work on " + text(copy.path) + "?\n" + text(copy.record),
                                "Document Recovery", wxYES_NO | wxCANCEL | wxICON_QUESTION);
        dialog.SetExtendedMessage("Recovery preview (first 800 characters)\n" + text(copy.text).Left(800));
        dialog.SetYesNoCancelLabels("Recover", "Discard", "Later");
        switch (dialog.ShowModal()) {
            case wxID_YES:
                if (open && !confirm(this, "Replace the open buffer for " + text(copy.path) +
                    "? Unsaved work will remain available under Review Recovery Copies.")) break;
                if (report(session_->recover(copy, open))) show(copy.path);
                break;
            case wxID_NO:
                if (confirm(this, "Discard this recovery copy of " + text(copy.path) + "?"))
                    report(session_->discardRecovery(copy));
                break;
            default: break;
        }
    }
}

void ResourceDesk::resolve()
{
    auto* page = active();
    if (!page) return;
    auto& d = *page->doc;
    if (!d.conflict && !d.missing) return;
    wxArrayString choices;
    choices.Add(d.missing ? "Locate replacement…" : "Keep my version until explicit Save");
    choices.Add("Save my version separately…");
    choices.Add(d.missing ? "Discard missing document" : "Reload external version");
    const auto option = wxGetSingleChoiceIndex(text(d.path), "Resolve Document", choices, this);
    if (option == 0) {
        if (d.missing) relocate(d.path);
        else report(session_->resolve(d.path, true));
    } else if (option == 1) {
        wxFileDialog file(this, "Save a separate copy", "", text(path::fileName(d.path)), "*", wxFD_SAVE);
        if (file.ShowModal() == wxID_OK) {
            fs::AtomicWriteOptions options;
            options.createOnly = true;
            auto status = fs::writeFileAtomically(utf8(file.GetPath()), std::as_bytes(std::span(d.text)), options);
            if (!status) report(std::unexpected(status.error()));
        }
    } else if (option == 2 && confirm(this, "Discard your in-memory copy of " + text(d.path) + "?")) {
        if (d.missing) {
            if (report(session_->close(d.path, true))) book_->DeletePage(static_cast<std::size_t>(book_->FindPage(page)));
        } else report(session_->resolve(d.path, false));
    }
}

void ResourceDesk::relocate(std::string from)
{
    std::vector<std::string> missing;
    for (const auto& hint : session_->moves()) missing.push_back(hint.from);
    for (const auto& [key, file] : session_->index()) {
        for (const auto& ref : session_->model(key).references)
            if (!session_->index().contains(ref.target) && std::ranges::find(missing, ref.target) == missing.end())
                missing.push_back(ref.target);
    }
    if (from.empty()) {
        auto choice = pickResource(this, missing, "Select a missing path");
        if (!choice) return;
        from = *choice;
    }
    std::string to;
    for (const auto& hint : session_->moves()) if (hint.from == from) to = hint.to;
    const auto proposed = wxGetTextFromUser("Confirm or enter the new asset path for " + text(from) +
        "\nConfirming reconnects open tabs. Reference repair is a separate step.", "Locate Replacement", text(to), this);
    if (proposed.empty()) return;
    to = utf8(proposed);
    if (!report(session_->confirmRelocation(from, to))) return;
    update();
    for (const auto& [key, doc] : session_->documents()) {
        if (!within(key, to) || !doc->conflict) continue;
        show(key);
        wxMessageBox("The file also changed on disk. Resolve the document conflict, then use Repair External Move "
                     "to update references. No references have been changed.", "External Changes", wxOK | wxICON_WARNING, this);
        return;
    }
    if (confirm(this, "Update references on disk?\n" + text(from + " → " + to) + users(*session_, from) +
                "\nUndo will only revert reference edits.")) report(session_->move(from, to, true));
}

std::string ResourceDesk::destination() const
{
    const auto name = selection();
    if (name.empty()) return {};
    return session_->index().at(name).kind == Kind::Folder ? name : path::parent(name);
}

void ResourceDesk::moveFile(const std::string& from, const std::string& to)
{
    if (build_->locked()) return;
    if (!confirm(this, "Move " + text(from) + " to " + text(to) + "?\nUpdate these references on disk" +
                 users(*session_, from) + "\nScript strings require manual review.")) return;
    if (saveAffected(from, true) && report(session_->move(from, to))) select(to);
    update();
}

void ResourceDesk::importFiles(const wxArrayString& files)
{
    if (build_->locked()) return;
    auto dir = wxGetTextFromUser("Asset folder (. for the root)", "Import Files",
                                  destination().empty() ? wxString(".") : text(destination()), this);
    if (dir.empty()) return;
    std::set<std::string> taken;
    for (const auto& [key, file] : session_->index()) taken.insert(fold(key));
    std::vector<std::pair<std::string, std::string>> plan;
    for (const auto& file : files) {
        const auto external = utf8(file);
        auto target = join(utf8(dir), path::fileName(external));
        while (taken.contains(fold(target))) {
            wxMessageDialog collision(this, "Destination already exists\n" + text(target), "Import",
                                      wxYES_NO | wxCANCEL | wxICON_WARNING);
            collision.SetYesNoLabels("Rename", "Skip");
            const auto response = collision.ShowModal();
            if (response == wxID_CANCEL) return;
            if (response == wxID_NO) { target.clear(); break; }
            target = utf8(wxGetTextFromUser("New asset path", "Rename Import", text(target), this));
            if (target.empty()) return;
        }
        if (!target.empty()) { taken.insert(fold(target)); plan.emplace_back(external, target); }
    }
    if (!plan.empty() && report(session_->import(plan))) {
        select(plan.front().second);
    }
    update();
}


bool ResourceDesk::resourceAvailable(int id) const
{
    if (!session_ || busy_ || build_->locked()) return false;
    switch (id) {
        case NewFolder: case ImportFolder: case Import: return inFiles();
        case NewTyped: return selected_.group > Kind::Game && selected_.group <= Kind::Font &&
                              source_->rows.contains(selected_);
        case RegisterExisting:
            if (registration(selected_.group).empty() || !source_->rows.contains(selected_)) return false;
            for (const auto& [key, file] : session_->index())
                if (file.kind == selected_.group && !file.registered) return true;
            return false;
        case NewResource: case RefreshIndex: case Repair: case Recover: return true;
        case Resolve: {
            auto* page = active();
            return page && (page->doc->conflict || page->doc->missing);
        }
    }
    const auto name = selection();
    const auto it = session_->index().find(name);
    if (it == session_->index().end()) return false;
    const auto& file = it->second;
    if (id == ElementProperties) return roomChild();
    if (id == TransformSelection)
        return roomChild() && active() && active()->designing() && visualOwner_.lock() == active()->doc &&
               active()->visual->canEdit();
    if (id == OpenResource) return editable(name) || file.kind==Kind::Image || file.kind==Kind::Audio || file.kind==Kind::Font;
    if (id == PhysicalView) return !inFiles();
    if (id == ProjectView) return inFiles() && (inProject(name) || declarations_.contains(name));
    // A named declaration is a property of a game, never a file operation on that game.
    if (!selected_.property.empty()) return false;
    switch (id) {
        case Register: case Unregister:
            return !registration(file.kind).empty() && file.registered == (id == Unregister);
        case Rename: case MoveResource: case Delete: return !within(session_->project().game, name);
        case Duplicate: return file.kind != Kind::Folder;
        case External: return inFiles() && file.kind != Kind::Folder;
        case Reveal: return true;
        default: return false;
    }
}

bool ResourceDesk::fileKey(int key)
{
    const int id = key == WXK_F2 ? int(Rename) : key == WXK_DELETE || key == WXK_BACK ? int(Delete) : 0;
    if (!id || !resourceAvailable(id)) return false;
    command(id);
    return true;
}

void ResourceDesk::updateResourceMenu(wxUpdateUIEvent& event)
{
    event.Enable(resourceAvailable(event.GetId()));
}

void ResourceDesk::contextMenu(wxMenu& menu) const
{
    if (roomChild()) {
        menu.Append(OpenResource,"Open Design");
        menu.Append(ElementProperties,"Show in Properties");
        if (resourceAvailable(TransformSelection)) menu.Append(TransformSelection,"Transform...");
        menu.Append(PhysicalView,"Show Owning File");
        return;
    }
    if (resourceAvailable(NewTyped)) {
        const char* names[] = {"Game", "Room", "Actor", "Inventory Item", "Interface", "Spritesheet",
                               "Sprite Animation", "Rig", "Animation Clip", "Script", "Cursor", "Audio", "Font"};
        const auto name = wxString(names[static_cast<int>(selected_.group)]);
        menu.Append(NewTyped, "New " + name + text("…"));
        if (resourceAvailable(RegisterExisting)) menu.Append(RegisterExisting, "Register Existing " + name + text("…"));
        menu.AppendSeparator();
    }
    if (resourceAvailable(OpenResource)) {
        menu.Append(OpenResource, selected_.property.empty() ? "Open" : "Open Declaration");
        menu.AppendSeparator();
    }
    resources(menu, [this](int id) {
        if (id == NewResource && !inFiles() && (selected_.group != Kind::Other || !selected_.property.empty())) return false;
        return resourceAvailable(id);
    });
}

void ResourceDesk::openAsset(const std::string& file)
{
    if (!session_->index().contains(file)) {
        wxMessageBox(text("Missing resource "+file),"Open Asset");
        return;
    }
    if (editable(file)) { show(file); return; }
    const auto kind=classify(file);
    if (kind!=Kind::Image && kind!=Kind::Font && kind!=Kind::Audio) {
        select(file);
        operation(External);
        return;
    }
    if (auto* page=show(session_->project().game)) {
        page->design();
        page->visual->inspectMedia(file);
        inspect();
    }
}

void ResourceDesk::behaviour(const std::string& object)
{
    if (!active()) return;
    auto doc=active()->doc;
    visual::DefinitionEdit edit(*session_,doc);
    const auto kind=classify(doc->path);
    auto file=visual::stringAt(edit.root,"script");
    const bool link=file.empty();
    if (link) {
        if (build_->locked()) return;
        wxArrayString choices;
        choices.Add("Link an existing script");
        choices.Add("Create a new script");
        int choice=wxGetSingleChoiceIndex("No associated script.","Behaviour",choices,this);
        if (choice<0) return;
        if (!choice) {
            auto picked=pickResource(this,session_->choices(Kind::Script),"Associate Script");
            if (!picked) return;
            file=*picked;
        } else {
            file=utf8(wxGetTextFromUser("New project-relative .sch path","Create Script",text(doc->model.id+".sch"),this));
            if (file.empty()) return;
            if (session_->index().contains(file)) { wxMessageBox("That file already exists."); return; }
        }
    }
    const auto exists=session_->index().contains(file);
    auto find=[&]{return visual::behaviourIndex(inspectScript(file,session_->source(file)),kind,object);};
    auto index=find();
    if (!index) {
        if (build_->locked()) { if (exists) show(file); return; }
        auto prompt=text((exists ? "Add " : "Create "+file+" with ")+visual::behaviourName(kind,object)+"? Enter the first function name.");
        auto name=utf8(wxGetTextFromUser(prompt,"Missing Behaviour",{},this));
        if (name.empty()) { if (exists) show(file); return; }
        if (!report(edit.script(*session_,file,object,name))) return;
        index=find();
    } else if (link) {
        edit.root["script"]=file;
        if (!report(edit.commit(*session_))) return;
    }
    update();
    if (auto* page=show(file); page && index) page->selectSymbol(*index);
}

void ResourceDesk::openEntry()
{
    const auto name = selection();
    if (name.empty()) return;
    if (!editable(name)) { openAsset(name); return; }
    if (classify(name)==Kind::Game && !selected_.property.empty()) {
        auto key=selected_.property;
        if (auto* page=show(name)) {
            page->design();
            page->visual->select(key);
            visualSelection();
        }
        return;
    }
    if (roomChild()) {
        if (auto* page = show(name)) page->design();
        return;
    }
    const auto pointer = selected_.property;
    if (auto* page = show(name); page && !pointer.empty()) page->navigate({name, {}, pointer});
}

void ResourceDesk::dropResource(const std::string& file, Kind group)
{
    if (!session_ || busy_ || build_->locked() || group == Kind::Other || dropGroup(file) != group) return;
    if (group > Kind::Script) {
        busy_ = true;
        newDeclaration(group, file);
        busy_ = false;
    } else {
        const auto it = files_.rows.find({file, {}});
        if (it == files_.rows.end()) return;
        choose(files_, it->second);
        command(Register);
    }
}

void ResourceDesk::operation(int id)
{
    if (build_->locked()) return;
    auto name = selection();
    if (id == ProjectView || id == PhysicalView) {
        revealIn(id == PhysicalView ? files_ : project_);
        return;
    }
    if (id == OpenResource) { openEntry(); return; }
    if (id == ElementProperties) {
        const auto pointer = selected_.property;
        if (auto* page = show(name)) page->focusProperty(pointer);
        return;
    }
    if (id == TransformSelection) { active()->visual->edit(); return; }
    if (id == RegisterExisting) {
        auto choices = session_->choices(selected_.group);
        std::erase_if(choices, [&](const auto& path) { return session_->index().at(path).registered; });
        auto chosen = pickResource(this, choices, "Register Existing Resource");
        if (!chosen) return;
        name = *chosen;
        id = Register;
    }
    if (id == RefreshIndex) { report(session_->refresh()); return; }
    if (id == Resolve) { resolve(); return; }
    if (id == Repair) { relocate(); return; }
    if (id == Recover) { recover(); return; }
    if (id == ImportFolder) {
        wxDirDialog dialog(this, "Import Folder", "", wxDD_DIR_MUST_EXIST);
        if (dialog.ShowModal() == wxID_OK) {
            wxArrayString folders;
            folders.Add(dialog.GetPath());
            importFiles(folders);
        }
        return;
    }
    if (id == Import) {
        wxFileDialog dialog(this, "Import Files", "", "", wxFileSelectorDefaultWildcardStr,
                            wxFD_OPEN | wxFD_MULTIPLE | wxFD_FILE_MUST_EXIST);
        if (dialog.ShowModal() == wxID_OK) {
            wxArrayString files;
            dialog.GetPaths(files);
            importFiles(files);
        }
        return;
    }
    if (id == NewFolder) {
        auto pathName = utf8(wxGetTextFromUser("New folder path relative to Assets", "New Folder",
                                               text(join(destination(), "Folder")), this));
        if (!pathName.empty() && report(session_->folder(pathName))) select(pathName);
        return;
    }
    if (id == NewTyped && selected_.group > Kind::Script) {
        newDeclaration(selected_.group);
        return;
    }
    if (id == NewResource || id == NewTyped) {
        auto kind = selected_.group;
        if (id == NewResource) {
            wxArrayString choices;
            for (int i = 0; i <= static_cast<int>(Kind::Script); ++i) choices.Add(text(category(static_cast<Kind>(i))));
            const int chosen = wxGetSingleChoiceIndex("Resource type", "New Resource", choices, this);
            if (chosen < 0) return;
            kind = static_cast<Kind>(chosen);
        }
        const auto file = utf8(wxGetTextFromUser("New path relative to Assets", "New Resource",
                               text(join(destination(), "New" + suffix(kind))), this));
        if (file.empty()) return;
        if (classify(file) != kind || !file.ends_with(suffix(kind))) {
            wxMessageBox("Use the suffix " + text(suffix(kind)), "New Resource", wxOK | wxICON_ERROR, this);
            return;
        }
        std::string identifier;
        if (kind <= Kind::Interface) {
            identifier = newIdentifier(this, *session_, kind, "Script identifier", "New Resource");
            if (identifier.empty()) return;
        }
        auto contents = initialSource(kind, identifier);
        if (kind==Kind::Actor || kind==Kind::Item || kind==Kind::Interface || kind==Kind::Room) {
            auto initial=createDefinition(this,*session_,kind,file,identifier);
            if (!initial) return;
            contents=*initial;
        } else if (kind == Kind::Sheet) {
            auto initial=createSheet(this,*session_);
            if (!initial) return;
            contents=*initial;
        } else if (kind == Kind::Animation) {
            auto initial=createAnimation(this);
            if (!initial) return;
            contents=*initial;
        } else if (kind == Kind::Rig) {
            auto initial=createRig(this);
            if (!initial) return;
            contents=*initial;
        } else if (kind != Kind::Script) {
            wxTextEntryDialog dialog(this, "Initial properties. Incomplete resources can be repaired later.",
                                     "New Resource", text(contents), wxOK | wxCANCEL | wxTE_MULTILINE);
            dialog.SetSize(FromDIP(wxSize(480, 340)));
            if (dialog.ShowModal() != wxID_OK) return;
            contents = utf8(dialog.GetValue());
        }
        const bool add = !registration(kind).empty() && confirm(this, "Also register this file in " +
                         text(session_->project().game) + " on disk?");
        if (add && !saveAffected(session_->project().game, false)) return;
        if (report(session_->create(file, contents, add))) {
            select(file);
            show(file);
        }
        return;
    }
    if (name.empty() || !session_->index().contains(name)) return;
    const auto& file = session_->index().at(name);
    if (id == External || id == Reveal) {
        auto target = session_->absolute(name);
        if (id == Reveal) target = path::parent(target);
        if (!wxLaunchDefaultApplication(text(target))) wxMessageBox("No application available for " + text(target));
    } else if (id == Register || id == Unregister) {
        if (confirm(this, (id == Register ? "Register " : "Unregister ") + text(name) + " in " +
                    text(session_->project().game) + " on disk?") && saveAffected(session_->project().game, false))
            if (report(session_->enrol(name, id == Register))) select(name);
    } else if (id == Delete) {
        if (confirm(this, "Delete " + text(name) + " and its contents?\nKnown references will break" +
                    users(*session_, name) + "\nInvalid files and script strings may contain other references."))
            if (saveAffected(name, false)) report(session_->erase(name, true));
    } else if (id == Duplicate) {
        auto dest = utf8(wxGetTextFromUser("New asset path", "Duplicate", text(name), this));
        if (dest.empty()) return;
        std::string identifier;
        if (!file.saved.id.empty()) {
            identifier = newIdentifier(this, *session_, file.kind, "New identifier", "Duplicate");
            if (identifier.empty()) return;
        }
        if (saveAffected(name, false) && report(session_->duplicate(name, dest, identifier))) select(dest);
    } else if (id == Rename || id == MoveResource) {
        auto dest = utf8(wxGetTextFromUser(id == Rename ? "New filename" : "New asset path", id == Rename ? "Rename" : "Move Resource",
                                           text(id == Rename ? path::fileName(name) : name), this));
        // A name without an ending keeps the old one, which tells the type of the resource.
        if (id == Rename && !dest.empty() && file.kind != Kind::Folder && dest.find('.') == std::string::npos) {
            const auto old = path::fileName(name);
            const auto ending = suffix(file.kind);
            dest += !ending.empty() && old.ends_with(ending) ? ending : old.substr(std::min(old.rfind('.'), old.size()));
        }
        if (!dest.empty()) moveFile(name, id == Rename ? join(path::parent(name), dest) : dest);
    }
}

bool ResourceDesk::command(int id)
{
    if (session_ && active() && active()->visual && (id == wxID_SAVE || id == SaveAll ||
        id == wxID_UNDO || id == wxID_REDO || (id >= BuildGame && id <= ClearOutput))) {
        auto* visual = active()->visual;
        // History belongs to the unfinished shape until it is saved or cancelled.
        if (visual->drawing() && (id == wxID_UNDO || id == wxID_REDO)) {
            if (id == wxID_UNDO) visual->undoPoint();
            return true;
        }
        visual->interrupt();
    }
    if (id >= OpenResource && id <= Recover && !resourceAvailable(id)) return true;
    if (!session_ || busy_) return false;
    if (id >= BuildGame && id <= ClearOutput) {
        if (available(id)) buildCommand(id);
        return true;
    }
    if (build_->locked() && ((id >= SaveAll && id <= Jump) ||
        id == wxID_SAVE || id == wxID_UNDO || id == wxID_REDO || id == wxID_PASTE || id == wxID_CUT ||
        id == wxID_REPLACE || id == ReplaceEvery || id == IndentBlock || id == UnindentBlock || id == Complete ||
        id == wxID_CLOSE)) return true;
    auto* page = active();
    if (id == wxID_CLOSE && !page) return false;
    if (id == wxID_COPY || id == wxID_CUT || id == wxID_PASTE || id == wxID_SELECTALL) {
        if (page && page->designing() && !page->visual->specialised() && (page->visual->ownsFocus() ||
            (wxWindow::FindFocus() == project_.tree && roomChild() && visualOwner_.lock() == page->doc)) &&
            (id == wxID_COPY || id == wxID_PASTE)) {
            page->visual->transfer(id == wxID_PASTE);
            return true;
        }
        if (id == wxID_SELECTALL && page && page->designing() && page->visual->ownsFocus()) return page->visual->selectAll();
        if (!page || wxWindow::FindFocus() != page->editor()) return false;
        session_->endTyping();
        if (id == wxID_COPY) page->editor()->Copy();
        if (id == wxID_CUT) page->editor()->Cut();
        if (id == wxID_PASTE) page->editor()->Paste();
        session_->endTyping();
        if (id == wxID_SELECTALL) page->editor()->SelectAll();
        return true;
    }
    busy_ = true;
    bool handled = true;
    if (id >= OpenResource && id <= Recover) operation(id);
    else switch (id) {
        case wxID_CLOSE: closePages(false); break;
        case CloseAll: closePages(true); break;
        case CloseOthers:
            if (page) closePages(true, true);
            break;
        case wxID_SAVE: session_->validate(); save(page); break;
        case SaveAll:
            session_->validate();
            if (std::ranges::none_of(session_->documents(), [&](const auto& item) {
                    return session_->needsSaveConfirmation(*item.second);
                }) || confirm(this, "Save All including unfinished documents with errors?"))
                report(session_->saveAll());
            break;
        case wxID_UNDO: report(session_->undo()); break;
        case wxID_REDO: report(session_->redo()); break;
        case Related: related(); break;
        case FindFiles: findFiles(); break;
        case Complete: if (page) page->complete(); break;
        case Signature: if (page) page->signature(); break;
        case IndentBlock: case UnindentBlock: if (page) page->indent(id == UnindentBlock); break;
        case FindNext: case FindPrevious: if (page) page->repeat(id == FindPrevious); break;
        case ReplaceEvery: if (page) page->find(true, true); break;
        case wxID_FIND: case wxID_REPLACE: if (page) page->find(id == wxID_REPLACE); break;
        case Jump: if (page) page->goTo(); break;
        default: handled = false; break;
    }
    busy_ = false;
    if (handled && id != Complete && id != Signature) { session_->validate(); update(); }
    return handled;
}

bool ResourceDesk::inspectDemo()
{
    if (!session_ || !session_->problems().empty()) return false;
    const auto& game = session_->project().game;
    if (!declarationSmoke()) return false;
    const auto& declarations = session_->model(game).declarations;
    if (declarations.empty()) return false;
    // Exercise both trees through idle processing, when wx can select an empty tree's root.
    auto sticks = [&](Explorer& side, const Target& key, Explorer& other) {
        side.tree->SelectItem(side.rows.at(key));
        other.tree->OnInternalIdle();
        side.tree->OnInternalIdle();
        if (source_ != &side || selected_ != key || side.tree->GetSelection() != side.rows.at(key) ||
            other.tree->GetSelection().IsOk()) return false;
        updateTree();
        other.tree->OnInternalIdle();
        return source_ == &side && selected_ == key && side.tree->GetSelection() == side.rows.at(key) &&
               !other.tree->GetSelection().IsOk();
    };
    if (!sticks(project_, {{}, {}, Kind::Room}, files_)) return false;
    for (auto kind : {Kind::Folder, Kind::Image}) {
        const auto it = std::ranges::find_if(session_->index(), [&](const auto& pair) {
            return pair.second.kind == kind && !declarations_.contains(pair.first);
        });
        if (it == session_->index().end() || !sticks(files_, {it->first, {}}, project_)) return false;
        select(game);
    }
    select(game, declarations.front().first);
    updateTree();
    wxMenu declaration;
    contextMenu(declaration);
    if (selection() != game || !declaration.FindItem(OpenResource) || declaration.FindItem(Duplicate) ||
        declaration.FindItem(External) || declaration.FindItem(Delete)) return false;
    select(game);
    if (project_.tree->GetCount() < session_->choices(Kind::Room).size() ||
        files_.tree->GetSelection() != files_.rows.at({game, {}})) return false;
    for (int i = 0; i <= static_cast<int>(Kind::Clip); ++i) {
        const auto files = session_->choices(static_cast<Kind>(i));
        if (files.empty()) return false;
        auto* page = show(files.front());
        if (!page || !page->doc->model.supported) return false;
        page->showSource(true);
        if (utf8(page->editor()->GetText()) != page->doc->baseline) return false;
        page->showSource(false);
        if (page->doc->modified()) return false;
    }
    const auto scripts = session_->choices(Kind::Script);
    if (scripts.empty()) return false;
    for (const auto& file : scripts) {
        auto* page = show(file);
        if (!page || !page->script() || page->doc->modified() || !page->doc->script.issues.empty()) return false;
        if (!page->doc->script.outline.empty() && !page->selectSymbol(0)) return false;
        if (!session_->close(file)) return false;
        book_->DeletePage(static_cast<std::size_t>(book_->FindPage(page)));
    }
    notifyAppearance();
    return closePages(true);
}

bool ResourceDesk::smoke()
{
    if (!session_) return false;
    revealIn(files_);
    const auto game = session_->project().game;
    if (selection() != game || resourceAvailable(Rename) || resourceAvailable(MoveResource) ||
        resourceAvailable(Delete) || !resourceAvailable(NewFolder) || !resourceAvailable(ImportFolder)) return false;
    const std::string folder = "Rooms/Artwork";
    if (!session_->folder(folder)) return false;
    select(folder);
    wxMenu physical;
    contextMenu(physical);
    wxUpdateUIEvent registerFolder(Register);
    if (!wxGetTopLevelParent(this)->GetEventHandler()->ProcessEvent(registerFolder) ||
        !registerFolder.GetSetEnabled() || registerFolder.GetEnabled()) return false;
    if (selection() != folder || !physical.FindItem(NewFolder) || !physical.FindItem(Rename) ||
        physical.FindItem(Register) || physical.FindItem(Unregister) || physical.FindItem(Duplicate) ||
        physical.FindItem(PhysicalView)) return false;
    if (!session_->undo()) return false;
    select(game);
    auto* first = show(game);
    revealIn(files_);
    if (!first || !inFiles() || show(selection()) != first) return false;
    updateTree();
    const auto rooms = session_->choices(Kind::Room);
    if (rooms.empty() || !pickerSmoke(this)) return false;
    select(rooms.front());
    wxMenu logical;
    contextMenu(logical);
    wxUpdateUIEvent unregisterRoom(Unregister);
    if (!wxGetTopLevelParent(this)->GetEventHandler()->ProcessEvent(unregisterRoom) ||
        !unregisterRoom.GetSetEnabled() || !unregisterRoom.GetEnabled()) return false;
    if (logical.FindItem(NewFolder) || logical.FindItem(ImportFolder) || logical.FindItem(Register) ||
        !logical.FindItem(Unregister) || !logical.FindItem(PhysicalView) || !logical.FindItem(Rename) ||
        !logical.FindItem(MoveResource) || !logical.FindItem(Delete)) return false;
    const Target roomKey{rooms.front(), {}};
    if (project_.tree->GetItemText(project_.rows.at(roomKey)) != "start" ||
        files_.tree->GetItemText(files_.rows.at(roomKey)) != "Start.room.json") return false;
    files_.filter->SetValue("start.room");
    if (!files_.rows.contains(roomKey) || !files_.rows.contains({"Rooms", {}}) || files_.rows.contains({session_->project().game, {}})) return false;
    files_.filter->SetValue("notpresent");
    if (files_.rows.contains(roomKey) || !project_.rows.contains(roomKey)) return false;
    project_.filter->SetValue("start");
    if (!command(PhysicalView) || !inFiles() || selection() != rooms.front() ||
        !files_.filter->IsEmpty() || project_.filter->GetValue() != "start") return false;
    if (!command(ProjectView) || inFiles() || selection() != rooms.front()) return false;
    project_.filter->SetValue("");
    if (!session_->duplicate(rooms.front(), "Rooms/Extra.room.json", "extra")) return false;
    select("Rooms/Extra.room.json");
    if (!resourceAvailable(Register) || resourceAvailable(Unregister) || resourceAvailable(ProjectView) ||
        project_.tree->GetSelection().IsOk()) return false;
    const Target extra{"Rooms/Extra.room.json", {}};
    if (project_.rows.contains(extra) || !files_.rows.contains(extra) ||
        dropGroup(extra.path) != Kind::Room || dropGroup(rooms.front()) != Kind::Other) return false;
    dropResource(extra.path, Kind::Item);
    if (session_->index().at(extra.path).registered) return false;
    choose(project_, project_.rows.at({{}, {}, Kind::Room}));
    wxMenu categoryMenu;
    contextMenu(categoryMenu);
    if (!categoryMenu.FindItem(NewTyped) || !categoryMenu.FindItem(RegisterExisting)) return false;
    {
        struct RegistrationPrompt final : wxModalDialogHook {
            int answer = wxID_NO;
            int Enter(wxDialog* dialog) override
            {
                auto* prompt = dynamic_cast<wxMessageDialog*>(dialog);
                if (!prompt || !prompt->GetMessage().StartsWith("Register Rooms/Extra.room.json")) return wxID_CANCEL;
                return answer;
            }
        } prompt;
        prompt.Register();
        dropResource(extra.path, Kind::Room);
        if (project_.rows.contains(extra)) return false;
        prompt.answer = wxID_YES;
        dropResource(extra.path, Kind::Room);
        if (dropGroup(extra.path) != Kind::Other || selection() != extra.path || inFiles()) return false;
    }
    if (!project_.rows.contains(extra) || !session_->undo() || !session_->undo()) return false;
    updateTree();
    files_.tree->SelectItem(files_.tree->GetRootItem());
    if (resourceAvailable(Delete) || resourceAvailable(Register) || resourceAvailable(Rename)) return false;
    select(rooms.front());
    auto* page = show(rooms.front());
    if (!page || first == page) return false;
    page->showSource(true);
    page->editor()->SetText("{");
    if (page->doc->model.syntax.empty() || !session_->undo() || page->doc->modified()) return false;
    page->sync();
    page->navigate({page->doc->path, {}, "/id"});
    if (page->editor()->GetSelectedText() != "\"start\"") return false;
    const auto broken = R"({"version":1,"id":"start","size":{"width":320,"height":200},
        "objects":[{"id":"a","position":[0,0]},{"id":"b","position":[1,"bad"]}]})";
    if (!session_->edit(page->doc->path, broken)) return false;
    session_->validate();
    const auto& diagnostics = session_->problems();
    const auto problem = std::ranges::find_if(diagnostics, [](const auto& p) { return p.pointer == "/objects/1/position/1"; });
    if (problem == diagnostics.end()) return false;
    page->sync();
    page->navigate(*problem);
    if (page->editor()->GetSelectedText() != "\"bad\"" || !session_->undo()) return false;
    page->sync();
    page->showSource(false);
    if (!session_->property(page->doc->path, 0, Change::Append, "true", "pauseable") ||
        !session_->undo() || !session_->redo() || !session_->saveAll()) return false;
    const auto dest = "Rooms/Renamed.room.json";
    if (!session_->move(rooms.front(), dest) || page->doc->path != dest || first->doc->text.find(dest) == std::string::npos)
        return false;
    if (!session_->undo()) return false;
    update();
    if (page->doc->path != rooms.front() || page->doc->modified()) return false;
    const auto copy = page->doc->text;
    if (!session_->edit(page->doc->path, copy + "\n")) return false;
    const auto count = book_->GetPageCount();
    if (closePages(true, false, true) || book_->GetPageCount() != count || !page->doc->modified()) return false;
    const auto external = copy + " ";
    if (!fs::writeFileAtomically(session_->absolute(page->doc->path), std::as_bytes(std::span(external))) ||
        !session_->refresh() || !page->doc->conflict || page->doc->text != copy + "\n") return false;
    if (!session_->resolve(page->doc->path, false)) return false;
    update();
    return page->doc->text == external && !page->doc->modified();
}
bool ResourceDesk::scriptSmoke()
{
    auto check = [](bool ok, const char* stage) {
        if (!ok) std::fprintf(stderr, "Script check failed at %s\n", stage);
        return ok;
    };
    const std::string file = "Scripts/Game.sch";
    select(file);
    wxTreeEvent activate(wxEVT_TREE_ITEM_ACTIVATED, project_.tree, project_.tree->GetSelection());
    project_.tree->GetEventHandler()->ProcessEvent(activate);
    auto* page = active();
    if (!check(page && page->script() && page == show(file), "explorer")) return false;
    auto* view = page->editor();
    if (!check(page->selectSymbol(0) && view->GetSelectedText() == "start_game" &&
               view->GetStyleAt(0) == static_cast<int>(Ink::Keyword), "outline")) return false;
    if (!check(show(session_->project().game) != page, "resource")) return false;
    related();
    if (!check(active() == page, "reference")) return false;
    view->GotoPos(view->GetTextLength());
    view->AddText("change_ro");
    command(Complete);
    if (!check(view->AutoCompActive(), "completion")) return false;
    view->AutoCompCancel();
    if (!page->doc->text.ends_with("change_ro")) return false;
    command(Complete);
    view->AutoCompSelect("change_room");
    view->AutoCompComplete();
    if (!check(page->doc->text.ends_with("change_room") && session_->undo() &&
               page->doc->text.ends_with("change_ro"), "accept and undo completion")) return false;
    update();
    if (!check(session_->undo().has_value() && !page->doc->modified(), "undo")) return false;
    update();
    if (!session_->redo() || !page->doc->modified()) return false;
    update();
    if (!session_->undo()) return false;
    update();
    const std::string extra = "Scripts/Example file.sch";
    if (!session_->create(extra, "")) return false;
    auto* added = show(extra);
    if (!added || !added->script()) return false;
    added->editor()->SetText(text("func example():\n\tprint(\"星 café\")\n"));
    session_->validateScripts();
    update();
    auto* code = added->editor();
    if (!check((code->GetFoldLevel(0) & wxSTC_FOLDLEVELHEADERFLAG) != 0, "fold header")) return false;
    code->SetSelection(0, code->GetLineEndPosition(1));
    added->indent(false);
    if (!check(added->doc->text.starts_with("\tfunc example():\n\t\tprint") && session_->undo(), "indent")) return false;
    session_->validateScripts();
    update();
    auto hits = session_->search("café", true, false);
    if (!check(hits.size() == 1 && jumpTo(hits.front()) && utf8(added->editor()->GetSelectedText()) == "café", "search"))
        return false;
    auto report = hits.front();
    report.message = "Synthetic diagnostic";
    report.severity = Severity::Warning;
    Problem resource{session_->project().game, "Check ID", "/id"};
    resource.revision = sourceRevision(session_->source(resource.path));
    auto unsafe = report;
    unsafe.path = "../Outside.sch";
    session_->setCompilerProblems(1, {report, resource, unsafe, {{}, "Build failed", {}}});
    update();
    const auto warnings = displayed_;
    const auto warning = std::ranges::find_if(warnings, [](const auto& p) { return p.origin == Origin::Compiler; });
    if (!check(warning != warnings.end() && jumpTo(*warning) &&
               utf8(added->editor()->GetSelectedText()) == "café", "diagnostic")) return false;
    const auto json = std::ranges::find_if(warnings, [&](const auto& p) {
        return p.origin == Origin::Compiler && p.path == resource.path;
    });
    if (!check(json != warnings.end() && jumpTo(*json) && !active()->editor()->GetSelectedText().empty() &&
               !jumpTo(unsafe) && jumpTo(*warning), "compiler resource navigation")) return false;
    if (supportsAppearance()) {
        for (const auto* theme : {"dark", "light"}) {
            applyAppearance(theme);
            notifyAppearance();
            if (!check(code->StyleGetForeground(static_cast<int>(Ink::Keyword)) == colour(Role::Modified),
                       "keyword colour")) return false;
        }
        applyAppearance("system");
    }
    notifyAppearance();
    if (closePages(true, false, true) || !added->doc->modified()) return false;
    command(SaveAll);
    if (added->doc->modified() || !session_->edit(extra, std::string(256 * 1024 + 1, ' '))) return false;
    session_->validateScripts();
    update();
    if (!check(session_->severity(extra) == Severity::Info && active() == added, "analysis limit")) return false;
    command(wxID_SAVE);
    return !added->doc->modified();
}

void ResourceDesk::related()
{
    auto* page = active();
    if (!page) return;
    std::vector<std::string> paths;
    if (page->script()) paths = session_->dependents(page->doc->path);
    else {
        for (const auto& ref : page->doc->model.references)
            if (ref.expected == Kind::Script && session_->index().contains(ref.target)) paths.push_back(ref.target);
    }
    if (paths.empty()) { wxMessageBox("No related files found.", "Related Files", wxOK, this); return; }
    if (paths.size() == 1) show(paths.front());
    else if (auto name = pickResource(this, paths, "Related Files")) show(*name);
}

void ResourceDesk::findFiles()
{
    wxDialog dialog(this, wxID_ANY, "Find in Files", wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    const int pad = FromDIP(gap);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    auto* term = new wxTextCtrl(&dialog, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    auto* exact = new wxCheckBox(&dialog, wxID_ANY, "Match case");
    auto* whole = new wxCheckBox(&dialog, wxID_ANY, "Whole word");
    auto* find = new wxButton(&dialog, wxID_FIND, "Find");
    bar->Add(term, 1, wxALIGN_CENTER_VERTICAL);
    bar->Add(exact, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, pad);
    bar->Add(whole, 0, wxLEFT | wxALIGN_CENTER_VERTICAL, pad);
    bar->Add(find, 0, wxLEFT, pad);
    layout->Add(bar, 0, wxALL | wxEXPAND, pad);
    auto* list = new wxListCtrl(&dialog, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(760, 340)),
                                wxLC_REPORT | wxLC_SINGLE_SEL);
    list->InsertColumn(0, "Asset", wxLIST_FORMAT_LEFT, FromDIP(250));
    list->InsertColumn(1, "Line", wxLIST_FORMAT_RIGHT, FromDIP(60));
    list->InsertColumn(2, "Source", wxLIST_FORMAT_LEFT, FromDIP(430));
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, pad);
    auto* count = new wxStaticText(&dialog, wxID_ANY, "Search scripts and JSON, including open edits.");
    layout->Add(count, 0, wxALL, pad);
    auto* buttons = dialog.CreateButtonSizer(wxOK | wxCANCEL);
    dialog.FindWindow(wxID_OK)->SetLabel("Open");
    layout->Add(buttons, 0, wxEXPAND | wxALL, pad);
    std::vector<Problem> hits;
    auto run = [&](wxCommandEvent&) {
        bool cancelled = false;
        {
            wxProgressDialog progress("Find in Files", "Searching project documents…", 100, &dialog,
                                      wxPD_APP_MODAL | wxPD_CAN_ABORT);
            hits = session_->search(utf8(term->GetValue()), exact->GetValue(), whole->GetValue(),
                                    [&] { cancelled = !progress.Pulse(); return cancelled; });
        }
        list->Freeze();
        list->DeleteAllItems();
        for (const auto& hit : hits) {
            const auto row = list->InsertItem(list->GetItemCount(), text(hit.path));
            list->SetItem(row, 1, wxString::Format("%d", hit.line));
            list->SetItem(row, 2, text(hit.message));
        }
        list->Thaw();
        if (!hits.empty()) list->SetItemState(0, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED);
        count->SetLabel(cancelled ? wxString("Cancelled. Showing partial results.") :
                        hits.size() == 2000 ? wxString("Showing the first 2,000 matches.") :
                        wxString::Format("%d matches", list->GetItemCount()));
        dialog.Layout();
    };
    find->Bind(wxEVT_BUTTON, run);
    term->Bind(wxEVT_TEXT_ENTER, run);
    list->Bind(wxEVT_LIST_ITEM_ACTIVATED, [&](wxListEvent&) { dialog.EndModal(wxID_OK); });
    dialog.SetSizerAndFit(layout);
    term->SetFocus();
    if (dialog.ShowModal() == wxID_OK) {
        const auto row = list->GetNextItem(-1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED);
        if (row >= 0) jumpTo(hits.at(static_cast<std::size_t>(row)));
    }
}
} // namespace kit

bool kit::ResourceDesk::designSmoke(int& stage, bool failure, bool& done)
{
    const std::string room = "Rooms/Start.room.json", other = "Rooms/Other.room.json";
    const auto image = session_->absolute("Design.png");
    auto write = [&](bool replace) {
        auto sprite = Image::create({16,16});
        if (!sprite) return false;
        auto data = sprite->pixels();
        for (std::size_t i = 0; i < data.size(); i+=4) {
            data[i] = replace ? 221 : 17;
            data[i+1] = replace ? 23 : 185;
            data[i+2] = replace ? 85 : 71;
            data[i+3] = 255;
        }
        auto png = encodePng(*sprite);
        return png && fs::writeFileAtomically(image,*png) && session_->refresh();
    };
    if (!stage) {
        if (!write(false) || !session_->open(room) || !session_->edit(room,R"({
            "version":1,"id":"start","size":{"width":128,"height":96},
            "layers":[{"id":"back","sprite":"Design.png","position":[8,8]}],
            "objects":[{"id":"box","sprite":"Design.png","position":[38,38]}]})") ||
            !session_->save(room)) return false;
        update();
        const Target box{room,"/objects/0"};
        const Target environment{room,"/environment"};
        if (!project_.rows.contains(environment)) return false;
        if (!failure) {
            project_.tree->SelectItem(project_.rows.at(environment));
            if (!active() || !active()->designing() || !fields_->GetPropertyByName("mapType") ||
                fields_->GetPropertyByLabel("New Linear Scale Map")) return false;
            for (auto key : {visual::lightingNode,visual::perspectiveNode,visual::cameraNode}) {
                Target target{room,key};
                if (!project_.rows.contains(target)) return false;
                choose(project_,project_.rows.at(target));
                if (active()->visual->nodeKey()!=key) return false;
                if (key==visual::lightingNode && (!fields_->GetPropertyByName("temporary") ||
                    !fields_->GetPropertyByName("light_map"))) return false;
            }
            if (!fields_->GetPropertyByName("preview0") || fields_->GetPropertyByName("temporary") ||
                !fields_->ChangePropertyValue("preview0",wxVariant(wxString("30"))) || active()->doc->modified()) return false;
            const auto doc=active()->doc;
            const auto scale=visual::roomSource(R"({"type":"linear","points":[{"y":0,"scale":0.5},{"y":96,"scale":1}]})");
            if (!visual::RoomEdit(doc,visual::Selection{}).setting(*session_,"scale_map",scale)) return false;
            update();
            const Target mapTarget{room,visual::mapNode};
            const Target guide{room,visual::pointKey(visual::mapNode,1)};
            if (!project_.rows.contains(mapTarget)) return false;
            project_.tree->Expand(project_.rows.at(mapTarget));
            if (!project_.rows.contains(guide)) return false;
            choose(project_,project_.rows.at(guide));
            if (!fields_->GetPropertyByName("/points/1/scale") ||
                !fields_->ChangePropertyValue("/points/1/scale",wxVariant(wxString("75"))) ||
                visual::roomSource(doc->text).at("scale_map").at("points").at(1).at("scale")!=0.75 ||
                active()->visual->nodeKey()!=guide.property || !session_->undo() || !session_->undo() ||
                doc->modified()) return false;
            update();
            if (project_.rows.contains(mapTarget) || !project_.rows.contains({room,visual::perspectiveNode})) return false;
        }
        if (!project_.rows.contains(box)) return false;
        project_.tree->SelectItem(project_.rows.at(box));
        auto* page = active();
        if (!page || !page->designing() || !roomChild() || !inspector_->GetValue().Contains("box")) return false;
        page->showSource(false);
        if (page->designing()) return false;
        page->showSource(true);
        if (!page->editor()->GetText().Contains("Design.png")) return false;
        page->design();
        if (failure) {
            done = true;
            return page->visual->unavailable() && !page->visual->diagnostics().empty() && fs::remove(image);
        }
        visualSelection();
        if (fields_->GetFont().GetPointSize() != inspector_->GetFont().GetPointSize() ||
            !fields_->GetPropertyByName("space_Appearance") || !fields_->GetPropertyByName("space_Environment") ||
            !fields_->IsShown() || !fields_->GetPropertyByName("depth_line/shape") ||
            !fields_->GetPropertyByName("hit_area/shape") || !fields_->GetPropertyByName("speech/shape") ||
            !fields_->GetPropertyByName("x") || !fields_->GetPropertyByName("tint") ||
            !fields_->GetPropertyValueAsString("interactive").Contains("Default (True)") ||
            !fields_->ChangePropertyValue("x",wxVariant(wxString("43"))) || !page->doc->modified() ||
            !session_->undo() || page->doc->modified()) return false;
        update();
        page->visual->select(box.property);
        visualSelection();
        if (!fields_->ChangePropertyValue("tint",wxVariant(wxString("#7A93CB"))) ||
            !page->doc->text.contains("#7A93CB") || !session_->undo() || page->doc->modified()) return false;
        update();
        page->visual->select(box.property);
        visualSelection();
        auto* tree = project_.tree;
        tree->EnsureVisible(project_.rows.at(box));
        wxRect bounds;
        if (!tree->GetBoundingRect(project_.rows.at(box),bounds,true)) return false;
        auto at = flags_->ScreenToClient(tree->ClientToScreen(wxPoint(0,bounds.y+bounds.height/2)));
        at.x = flags_->GetClientSize().x*3/4;
        flagRows(nullptr,at,true);
        if (fields_->IsEnabled() || page->visual->flag(box.property,true) != 1) return false;
        flagRows(nullptr,at,true);
        if (!fields_->IsEnabled() || page->visual->flag(box.property,true) != 0) return false;
        ++stage;
        return true;
    }
    auto* page = active();
    const auto before = stage;
    if (stage == 1) {
        auto* tree = project_.tree;
        const auto corner = tree->ClientToScreen(wxPoint(tree->GetClientSize().x,0));
        if (flags_->GetSize().x <= 0 || flags_->ClientToScreen(wxPoint(flags_->GetSize().x,0)) != corner)
            return false;
    }
    if (!page || !page->designing() || !scenePanel(page)->smoke(stage)) return false;
    if (before == stage) return true;
    if (stage == 2) {
        const auto edited = page->doc->text;
        if (!session_->undo() || page->doc->modified() || !session_->redo() || edited != page->doc->text ||
            !session_->save(room) || !session_->duplicate(room,other,"other")) return false;
        update();
        return show(other) != nullptr;
    }
    if (stage == 3) {
        if (!write(true)) return false;
        update();
        return true;
    }
    const auto saved = session_->source(room);
    if (!closePages(true)) return false;
    auto* reopened = show(room);
    done = true;
    return reopened && reopened->designing() && reopened->doc->text == saved && closePages(true) &&
           fs::remove(session_->absolute(other)) && fs::remove(image);
}

bool kit::ResourceDesk::compositionSmoke(int& stage)
{
    if (stage == 0 || stage == 2) {
        auto* page = show(stage == 0 ? "Rooms/Kitchen.room.json" : "Rooms/Hall.room.json");
        if (!page || !page->visual) return false;
        page->design();
        ++stage;
    } else if (stage == 4) {
        // Kitchen has been inactive for at least one test timer interval.
        for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
            auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i));
            if (!page || page->doc->path != "Rooms/Kitchen.room.json") continue;
            if (!page->visual || page == active() ||
                !scenePanel(page)->resumeSmoke([this,i] { book_->SetSelection(i); })) return false;
            ++stage;
            return true;
        }
        return false;
    } else if (stage>=5 && stage<14) {
        static constexpr const char* names[]={"MainMenu","VerbBar","VerbCoin","PauseMenu","Notice",
                                               "Preview","Dialogue","Inventory","Saves"};
        const auto path=std::string("Interface/")+names[stage-5]+".interface.json";
        auto* page=show(path);
        if (!page || !page->designing() || page->doc->modified()) return false;
        visualSelection();
        const Target first{path,"/objects/0"};
        if (!project_.rows.contains(first) || project_.rows.contains({path,"/environment"}) ||
            project_.rows.contains({path,"/actors"}) || !fields_->GetPropertyByName("sceneX") ||
            !fields_->GetPropertyByName("order")) return false;
        if (stage==5) {
            const auto before=page->doc->text;
            if (!fields_->ChangePropertyValue("order",wxVariant(wxString("-9223372036854775808"))) ||
                !page->doc->text.contains("-9223372036854775808") || !session_->undo()) return false;
            update();
            choose(project_,project_.rows.at(first));
            if (!fields_->GetPropertyByName("value") || fields_->GetPropertyByName("depth") ||
                fields_->GetPropertyByName("flip_x") || !fields_->ChangePropertyValue("x",wxVariant(wxString("-2.5"))) ||
                !page->doc->modified() || !session_->undo() || !session_->redo() || !session_->undo()) return false;
            update();
            // Properties refuses a name of the script language before it asks to confirm a rename.
            struct Refusals final : wxModalDialogHook {
                int shown = 0;
                int Enter(wxDialog* dialog) override
                {
                    auto* warning = dynamic_cast<wxMessageDialog*>(dialog);
                    if (warning && warning->GetMessage().Contains("'object' is a reserved word")) ++shown;
                    return wxID_NO;
                }
            } refusals;
            refusals.Register();
            for (const auto& target : {first,Target{path,{}}}) {
                choose(project_,project_.rows.at(target));
                if (!fields_->GetPropertyByName("id")) return false;
                fields_->ChangePropertyValue("id",wxVariant(wxString("object")));
                update();
            }
            refusals.Unregister();
            if (refusals.shown!=2 || page->doc->text!=before) return false;
            choose(project_,project_.rows.at({path,"/objects/1/hit_area"}));
            if (!fields_->GetPropertyByName("hit_area/p1/0") ||
                !fields_->ChangePropertyValue("hit_area/p1/0",wxVariant(wxString("145"))) ||
                !page->doc->modified() || !session_->undo() || page->doc->text!=before) return false;
            update();
            page->showSource(false);
            if (page->designing()) return false;
            page->showSource(true);
            if (!page->editor()->GetText().Contains("menu_new_game")) return false;
            page->design();
        }
        if (page->doc->path.ends_with("VerbBar.interface.json")) {
            const auto before=page->doc->text;
            const auto objects=visual::roomSource(before).at("objects");
            const auto lamp=std::ranges::find_if(objects,[](const auto& o) { return o.at("id")=="status_lamp"; });
            const Target target{page->doc->path,"/objects/"+std::to_string(lamp-objects.begin())};
            if (lamp==objects.end() || !project_.rows.contains(target)) return false;
            auto change=[&](const char* name,const wxVariant& value,const std::string& member,const schuimm::json::Json& expected) {
                choose(project_,project_.rows.at(target));
                visualSelection();
                if (!fields_->GetPropertyByName(name) || !fields_->ChangePropertyValue(name,value)) return false;
                const auto source=visual::roomSource(page->doc->text);
                const schuimm::json::Json::json_pointer at(target.property+member);
                const bool stored=source.contains(at) && source.at(at)==expected;
                if (!stored || !session_->undo() || page->doc->text!=before) return false;
                update();
                return true;
            };
            if (!change("channels",wxVariant(wxString("face arm")),"/channels",{"face","arm"}) ||
                !change("finish/pulse",wxVariant(2L),"/animations/pulse/on_finish","release")) return false;
        }
        if (!scenePanel(page)->interfaceSmoke(true)) return false;
        ++stage;
    } else if (stage>=15 && stage<=18) {
        static constexpr const char* names[]={"Actors/Strider/strider.actor.json","Actors/Puppet/puppet.actor.json",
                                             "Items/Coins.item.json","Items/Orb/Orb.item.json"};
        auto* page=show(names[stage-15]);
        if (!page || !page->designing() || page->doc->modified()) return false;
        if (!scenePanel(page)->mediaReady(stage)) return true;
        visualSelection();
        if (!fields_->GetPropertyByName("name") || !fields_->ChangePropertyValue("name",wxVariant(wxString("Changed name"))) ||
            !page->doc->modified() || !session_->undo() || page->doc->modified()) return false;
        update();
        if (stage<17) {
            const Target animation{page->doc->path,"/animations/idle"};
            if (!project_.rows.contains(animation)) return false;
            choose(project_,project_.rows.at(animation));
            if (!fields_->GetPropertyByName("face/west")) return false;
        }
        ++stage;
    } else if (stage==19 || stage==28) {
        auto* page=show(session_->project().game);
        if (!page || !page->visual) return false;
        page->design();
        page->visual->select(stage==19?"/fonts/0/id":"/audio/3/id");
        visualSelection();
        if (stage==19) {
            if (!fields_->GetPropertyByName("size")) return false;
            ++stage;
        } else if (scenePanel(page)->mediaReady(stage)) ++stage;
    } else if (stage>=20) {
        auto* page=active();
        if (!page || !page->designing() || page->doc->modified()) return false;
        if (!scenePanel(page)->mediaReady(stage)) return true;
        if (stage==20) page->visual->select("/cursors/0/id");
        if (stage==21) page->visual->select("/cursors/2/id");
        if (stage==22) page->visual->inspectMedia("Items/coins.png");
        if (stage==23) page->visual->select("/audio/0/id");
        if (stage==20 || stage==21 || stage==23) visualSelection();
        if (stage==31) {
            for (std::size_t i=0;i<book_->GetPageCount();++i) {
                auto* tab=dynamic_cast<DocumentPage*>(book_->GetPage(i));
                if (!tab || !tab->visual || !tab->visual->specialised()) continue;
                for (const auto& issue : tab->visual->diagnostics())
                    if (issue.pointer=="/navigation/walkable_areas") return false;
            }
        }
        ++stage;
    } else if (stage==14) {
        if (active() && active()->visual && scenePanel(active())->interfaceSmoke(false)) ++stage;
    } else if (active() && active()->visual && scenePanel(active())->appearanceReady(stage == 3)) {
        ++stage;
    }
    return true;
}

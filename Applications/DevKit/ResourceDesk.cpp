#include "ResourceDesk.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Core/Common/Identifier.h"

#include <wx/artprov.h>
#include <wx/dnd.h>
#include <wx/imaglist.h>
#include <wx/listctrl.h>
#include <wx/progdlg.h>
#include <wx/tokenzr.h>
#include <algorithm>
#include <set>
#include <cstdio>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
namespace {
enum Action {
    SaveAll = wxID_HIGHEST + 100, CloseOthers, CloseAll, Jump, RefreshIndex, NewFolder, NewResource, Import, ImportFolder,
    Rename, MoveResource, Duplicate, Delete, Register, Unregister, External, Reveal, Resolve, Repair, Recover,
    FindNext, FindPrevious, ReplaceEvery, FindFiles, IndentBlock, UnindentBlock, Complete, Signature, Related
};
void resources(wxMenu& menu)
{
    menu.Append(NewResource, "New Resource…\tCtrl+Shift+N");
    menu.Append(NewFolder, "New Folder…");
    menu.Append(Import, "Import Files…\tCtrl+I");
    menu.Append(ImportFolder, "Import Folder…");
    menu.AppendSeparator();
    menu.Append(Register, "Register in Game…");
    menu.Append(Unregister, "Unregister from Game…");
    menu.AppendSeparator();
    menu.Append(Rename, "Rename…");
    menu.Append(MoveResource, "Move…");
    menu.Append(Duplicate, "Duplicate…");
    menu.Append(Delete, "Delete…");
    menu.AppendSeparator();
    menu.Append(External, "Open Externally");
    menu.Append(Reveal, "Show Containing Folder");
    menu.Append(RefreshIndex, "Refresh and Validate\tCtrl+Shift+V");
}

struct Node final : wxTreeItemData {
    std::string path, property;
    Node(std::string name, std::string at = {}) : path(std::move(name)), property(std::move(at)) {}
};

struct Drop final : wxFileDropTarget {
    std::function<void(const wxArrayString&)> import;
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& names) override { import(names); return true; }
};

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
    auto* layout = new wxBoxSizer(wxVERTICAL);
    view_ = new wxChoice(this, wxID_ANY);
    view_->Append("Logical");
    view_->Append("Physical");
    view_->SetSelection(0);
    search_ = new wxSearchCtrl(this, wxID_ANY);
    search_->SetDescriptiveText("Filter resources");
    tree_ = new wxTreeCtrl(this, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTR_DEFAULT_STYLE | wxTR_SINGLE);
    auto* icons = new wxImageList(FromDIP(icon), FromDIP(icon), true);
    for (const auto& art : {wxART_FOLDER, wxART_NORMAL_FILE, wxART_LIST_VIEW, wxART_EXECUTABLE_FILE, wxART_REPORT_VIEW})
        icons->Add(wxArtProvider::GetBitmap(art, wxART_OTHER, FromDIP(wxSize(icon, icon))));
    tree_->AssignImageList(icons);
    layout->Add(view_, 0, wxEXPAND | wxALL, FromDIP(gap));
    layout->Add(search_, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(gap));
    layout->Add(tree_, 1, wxEXPAND);
    SetSizer(layout);
    view_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { updateTree(); });
    search_->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { updateTree(); });
    tree_->Bind(wxEVT_TREE_SEL_CHANGED, [this](wxTreeEvent&) {
        if (!updating_) { selected_ = selection(); inspect(); }
    });
    tree_->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& e) {
        auto* item = static_cast<Node*>(tree_->GetItemData(e.GetItem()));
        if (!item || !session_) return;
        const auto name = item->path;
        const auto pointer = item->property;
        if (editable(name)) {
            if (auto* page = show(name); page && !pointer.empty()) page->navigate({name, {}, pointer});
        } else if (session_->index().at(name).kind == Kind::Folder) tree_->Toggle(e.GetItem());
        else operation(External);
    });
    tree_->Bind(wxEVT_TREE_ITEM_MENU, [this](wxTreeEvent& e) {
        if (e.GetItem().IsOk()) tree_->SelectItem(e.GetItem());
        wxMenu menu;
        resources(menu);
        PopupMenu(&menu);
    });
    tree_->Bind(wxEVT_TREE_BEGIN_DRAG, [this](wxTreeEvent& e) {
        if (view_->GetSelection() != 1) return;
        auto* item = static_cast<Node*>(tree_->GetItemData(e.GetItem()));
        if (item) { dragged_ = item->path; e.Allow(); }
    });
    tree_->Bind(wxEVT_TREE_END_DRAG, [this](wxTreeEvent& e) {
        if (!session_ || !e.GetItem().IsOk() || dragged_.empty()) return;
        auto* item = static_cast<Node*>(tree_->GetItemData(e.GetItem()));
        if (item && session_->index().at(item->path).kind != Kind::Folder) return;
        moveFile(dragged_, join(item ? item->path : "", path::fileName(dragged_)));
    });
    auto* drop = new Drop;
    drop->import = [this](const wxArrayString& paths) { if (session_) importFiles(paths); };
    tree_->SetDropTarget(drop);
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
    problems_ = problems;
    problems_->Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { showProblem(); });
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
    page->navigate(target);
    return true;
}

std::string ResourceDesk::selection() const
{
    auto item = tree_->GetSelection();
    auto* node = item.IsOk() ? static_cast<Node*>(tree_->GetItemData(item)) : nullptr;
    return node ? node->path : std::string{};
}

void ResourceDesk::select(const std::string& path, const std::string&)
{
    selected_ = path;
    updateTree();
}

void ResourceDesk::updateTree()
{
    updating_ = true;
    std::set<std::string> expanded;
    for (auto item = tree_->GetRootItem(); item.IsOk(); item = tree_->GetNextVisible(item)) {
        if (tree_->IsExpanded(item)) {
            auto* data = static_cast<Node*>(tree_->GetItemData(item));
            expanded.insert(data ? data->path : utf8(tree_->GetItemText(item)));
        }
    }
    tree_->Freeze();
    tree_->DeleteAllItems();
    const auto root = tree_->AddRoot(session_ ? "Assets" : "No project", 0);
    wxTreeItemId highlight;
    std::map<std::string, wxTreeItemId> groups;
    const bool physical = view_->GetSelection() == 1;
    const auto filter = search_->GetValue().Lower();
    auto group = [&](const std::string& key) {
        if (!groups.contains(key)) groups[key] = tree_->AppendItem(root, text(key), 0);
        return groups.at(key);
    };
    if (session_) for (const auto& [key, file] : session_->index()) {
        const auto& model = session_->model(key);
        if (!physical) {
            for (const auto& [pointer, id] : model.declarations) {
                if (!text(id).Lower().Contains(filter)) continue;
                auto label = pointer.starts_with("/audio/") ? "Named Audio" :
                             pointer.starts_with("/fonts/") ? "Named Fonts" : "Cursors";
                tree_->AppendItem(group(label), text(id + "  ·  " + key), 2, -1, new Node(key, pointer));
            }
        }
        const bool folder = file.kind == Kind::Folder;
        if (!physical && folder) continue;
        if (!folder && !text(key + " " + model.id).Lower().Contains(filter)) continue;
        auto parent = root;
        if (physical) {
            const auto directory = path::parent(key);
            if (groups.contains(directory)) parent = groups.at(directory);
        } else parent = group(category(file.kind));
        auto label = text(physical ? path::fileName(key) : key);
        if (!model.id.empty()) label += "  ·  " + text(model.id);
        if (!folder && key != session_->project().game) {
            if (file.registered) label += "  [registered]";
            else if (!file.reachable) label += "  [unused]";
        }
        if (session_->documents().contains(key) && session_->documents().at(key)->modified()) label += " *";
        const int image = folder ? 0 : file.kind <= Kind::Clip ? 4 : file.kind == Kind::Script ? 3 : 1;
        auto row = tree_->AppendItem(parent, label, image, -1, new Node(key));
        if (folder) groups[key] = row;
        if (key == selected_) highlight = row;
    }
    tree_->Expand(root);
    for (const auto& [key, item] : groups)
        if (!filter.empty() || expanded.contains(key) || (!physical && expanded.empty())) tree_->Expand(item);
    if (highlight.IsOk()) { tree_->SelectItem(highlight); tree_->EnsureVisible(highlight); }
    tree_->Thaw();
    updating_ = false;
    inspect();
}

void ResourceDesk::inspect()
{
    if (!inspector_ || !session_) return;
    const auto name = selection();
    if (!session_->index().contains(name)) { inspector_->ChangeValue(text(session_->project().assetRoot())); return; }
    const auto& e = session_->index().at(name);
    auto value = text(name + "\n" + category(e.kind) + "\n" + std::to_string(e.size) + " bytes\n" + e.details);
    value += "\n\nReferences";
    for (const auto& ref : session_->model(name).references) value += "\n" + text(ref.pointer + " → " + ref.target);
    value += "\n\nUsed by" + users(*session_, name);
    inspector_->ChangeValue(value);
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
    auto* page = new DocumentPage(book_, *session_, *doc, prefs_.source, [this] {
        idle_ = 2;
        if (auto* current = active()) {
            resourcePending_ |= !current->script();
            label(current);
        }
    });
    book_->AddPage(page, text(path::fileName(name)), true);
    page->editor()->SetReadOnly(build_->locked());
    label(page);
    if (page->script()) update();
    return page;
}

void ResourceDesk::update()
{
    if (!session_) return;
    build_->observeInputs();
    wxString errors;
    displayed_ = session_->problems();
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
            page->sync();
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
    selected_.clear();
    displayed_.clear();
    idle_ = 0;
    resourcePending_ = false;
    build_.reset();
    session_.reset();
    updateTree();
    return true;
}

void ResourceDesk::attach(std::unique_ptr<Session> session)
{
    session_ = std::move(session);
    auto bin = fs::executableDirectory();
    auto base = fs::userDataDirectory();
    auto tools = bin ? HostTools::beside(*bin) : HostTools{};
    if (wxTheApp->argc > 1 && wxString(wxTheApp->argv[1]).StartsWith("--test-")) tools.smokeFrames = 100000;
    build_ = std::make_unique<Build>(*session_, std::move(tools),
                                     base ? path::join(*base, "org.schuimm.devkit") : std::string{});
    search_->ChangeValue("");
    selected_ = session_->project().game;
    idle_ = pending_ = ticks_ = 0;
    recover();
    update();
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
    if (!session_ || busy_) return;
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
    if (saveAffected(from, true) && report(session_->move(from, to))) selected_ = to;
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
    if (!plan.empty() && report(session_->import(plan))) selected_ = plan.front().second;
    update();
}


void ResourceDesk::operation(int id)
{
    if (build_->locked()) return;
    const auto name = selection();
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
        if (!pathName.empty() && report(session_->folder(pathName))) selected_ = pathName;
        return;
    }
    if (id == NewResource) {
        wxArrayString choices;
        for (int i = 0; i <= static_cast<int>(Kind::Script); ++i) choices.Add(text(category(static_cast<Kind>(i))));
        const int chosen = wxGetSingleChoiceIndex("Resource type", "New Resource", choices, this);
        if (chosen < 0) return;
        const auto kind = static_cast<Kind>(chosen);
        const auto file = utf8(wxGetTextFromUser("New path relative to Assets", "New Resource",
                               text(join(destination(), "New" + suffix(kind))), this));
        if (file.empty()) return;
        if (classify(file) != kind || !file.ends_with(suffix(kind))) {
            wxMessageBox("Use the suffix " + text(suffix(kind)), "New Resource", wxOK | wxICON_ERROR, this);
            return;
        }
        std::string identifier;
        if (kind <= Kind::Interface) {
            identifier = utf8(wxGetTextFromUser("Script identifier", "New Resource", "", this));
            if (identifier.empty()) return;
            if (!isValidIdentifier(identifier)) {
                wxMessageBox("Use a letter or underscore followed by letters, digits or underscores.", "Invalid Identifier");
                return;
            }
            for (const auto& key : session_->choices(kind)) if (session_->model(key).id == identifier) {
                wxMessageBox("Identifier already used by " + text(key), "New Resource");
                return;
            }
        }
        auto contents = initialSource(kind, identifier);
        if (kind != Kind::Script) {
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
            selected_ = file;
            show(file);
        }
        return;
    }
    if (name.empty() || !session_->index().contains(name)) return;
    const auto& file = session_->index().at(name);
    if (id == External || id == Reveal) {
        auto target = session_->absolute(name);
        if (id == Reveal && file.kind != Kind::Folder) target = path::parent(target);
        if (!wxLaunchDefaultApplication(text(target))) wxMessageBox("No application available for " + text(target));
    } else if (id == Register || id == Unregister) {
        if (confirm(this, (id == Register ? "Register " : "Unregister ") + text(name) + " in " +
                    text(session_->project().game) + " on disk?") && saveAffected(session_->project().game, false))
            report(session_->enrol(name, id == Register));
    } else if (id == Delete) {
        if (confirm(this, "Delete " + text(name) + " and its contents?\nKnown references will break" +
                    users(*session_, name) + "\nInvalid files and script strings may contain other references."))
            if (saveAffected(name, false)) report(session_->erase(name, true));
    } else if (id == Duplicate) {
        auto dest = utf8(wxGetTextFromUser("New asset path", "Duplicate", text(name), this));
        if (dest.empty()) return;
        std::string identifier;
        if (!file.saved.id.empty()) {
            identifier = utf8(wxGetTextFromUser("New identifier", "Duplicate", "", this));
            if (identifier.empty()) return;
        }
        if (saveAffected(name, false) && report(session_->duplicate(name, dest, identifier))) selected_ = dest;
    } else if (id == Rename || id == MoveResource) {
        auto dest = utf8(wxGetTextFromUser(id == Rename ? "New filename" : "New asset path", "Move Resource",
                                           text(id == Rename ? path::fileName(name) : name), this));
        if (!dest.empty()) moveFile(name, id == Rename ? join(path::parent(name), dest) : dest);
    }
}

bool ResourceDesk::command(int id)
{
    if (!session_ || busy_) return false;
    if (id >= BuildGame && id <= ClearOutput) {
        if (available(id)) buildCommand(id);
        return true;
    }
    if (build_->locked() && ((id >= SaveAll && id <= Recover && id != RefreshIndex) ||
        id == wxID_SAVE || id == wxID_UNDO || id == wxID_REDO || id == wxID_PASTE || id == wxID_CUT ||
        id == wxID_REPLACE || id == ReplaceEvery || id == IndentBlock || id == UnindentBlock || id == Complete ||
        id == wxID_CLOSE)) return true;
    auto* page = active();
    if (id == wxID_CLOSE && !page) return false;
    if (id == wxID_COPY || id == wxID_CUT || id == wxID_PASTE || id == wxID_SELECTALL) {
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
    if (id >= NewFolder && id <= Recover) operation(id);
    else switch (id) {
        case RefreshIndex: operation(id); break;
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
    for (int view : {0, 1}) {
        view_->SetSelection(view);
        updateTree();
        if (tree_->GetCount() < session_->choices(Kind::Room).size()) return false;
    }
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
    view_->SetSelection(1);
    updateTree();
    const auto game = session_->project().game;
    if (selection() != game) return false;
    auto* first = show(game);
    if (!first || show(game) != first) return false;
    view_->SetSelection(0);
    updateTree();
    const auto rooms = session_->choices(Kind::Room);
    if (rooms.empty() || !pickerSmoke(this)) return false;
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
    wxTreeEvent activate(wxEVT_TREE_ITEM_ACTIVATED, tree_, tree_->GetSelection());
    tree_->GetEventHandler()->ProcessEvent(activate);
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

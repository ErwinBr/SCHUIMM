#include "ResourceDesk.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Platform/FileSystem/Path.h"
#include "Core/Common/Identifier.h"

#include <wx/artprov.h>
#include <wx/dnd.h>
#include <wx/imaglist.h>
#include <wx/tokenzr.h>
#include <algorithm>
#include <set>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
namespace {
enum Action {
    SaveAll = wxID_HIGHEST + 100, CloseOthers, CloseAll, Jump, RefreshIndex, NewFolder, NewResource, Import, ImportFolder,
    Rename, MoveResource, Duplicate, Delete, Register, Unregister, External, Reveal, Resolve, Repair, Recover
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
    menu.Append(RefreshIndex, "Refresh and Validate\tF5");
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
    edit->Append(wxID_REPLACE, "Replace All…\tCtrl+Shift+F");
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

ResourceDesk::ResourceDesk(wxWindow* parent, wxNotebook* book)
    : wxPanel(parent), book_(book), timer_(this)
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
        if (fold(name).ends_with(".json")) {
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
        if (event.GetChangeType() != wxFSW_EVENT_RENAME) return;
        const auto prefix = session_->project().assetRoot() + "/";
        auto from = path::normalise(utf8(event.GetPath().GetFullPath()));
        auto to = path::normalise(utf8(event.GetNewPath().GetFullPath()));
        if (from != to && from.starts_with(prefix) && to.starts_with(prefix) && hints_.size() < 1024)
            hints_.push_back({from.substr(prefix.size()), to.substr(prefix.size()), true});
    });
}

void ResourceDesk::connect(wxTextCtrl* inspector, wxTextCtrl* problems)
{
    inspector_ = inspector;
    problems_ = problems;
    problems_->Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { showProblem(); });
}

void ResourceDesk::showProblem()
{
    if (!session_) return;
    long x = 0, y = 0;
    if (!problems_->PositionToXY(problems_->GetInsertionPoint(), &x, &y) || y < 0 ||
        static_cast<std::size_t>(y) >= session_->problems().size()) return;
    const auto problem = session_->problems()[static_cast<std::size_t>(y)];
    select(problem.path);
    if (fold(problem.path).ends_with(".json")) {
        if (auto* page = show(problem.path)) page->navigate(problem);
    }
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
    if (d.conflict || d.missing || !d.model.supported || std::ranges::any_of(session_->problems(),
        [&](const auto& issue) { return issue.path == d.path; })) title += " !";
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
    auto* page = new DocumentPage(book_, *session_, *doc, [this] {
        idle_ = 2;
        if (auto* current = active()) label(current);
    });
    book_->AddPage(page, text(path::fileName(name)), true);
    label(page);
    return page;
}

void ResourceDesk::update()
{
    if (!session_) return;
    wxString errors;
    for (const auto& problem : session_->problems()) {
        auto line = text(problem.message);
        line.Replace("\n", " ");
        errors += text(problem.path) + "  " + text(problem.pointer) + "  " + line + "\n";
    }
    for (const auto& move : session_->moves())
        errors += "Missing " + text(move.from) + " → " + text(move.to) + "  ·  Resources → Repair External Move\n";
    if (!errors.empty()) problems_->SetForegroundColour(colour(Role::Error));
    problems_->ChangeValue(errors);
    for (std::size_t i = 0; i < book_->GetPageCount(); ++i) {
        if (auto* page = dynamic_cast<DocumentPage*>(book_->GetPage(i))) {
            page->sync();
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
    if (d.modified() && std::ranges::any_of(session_->problems(), [&](const auto& p) { return p.path == d.path; }) &&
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
    if (!closePages(true)) return false;
    timer_.Stop();
    watcher_.reset();
    hints_.clear();
    watched_.clear();
    selected_.clear();
    session_.reset();
    updateTree();
    return true;
}

void ResourceDesk::attach(std::unique_ptr<Session> session)
{
    session_ = std::move(session);
    search_->ChangeValue("");
    selected_ = session_->project().game;
    idle_ = pending_ = ticks_ = 0;
    recover();
    update();
    timer_.Start(300);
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
    if (!session_ || busy_) return;
    for (auto* window : wxTopLevelWindows) {
        auto* dialog = dynamic_cast<wxDialog*>(window);
        if (dialog && dialog->IsModal()) return;
    }
    ++ticks_;
    bool repaint = false;
    if (idle_ && !--idle_) { session_->validate(); repaint = true; }
    if ((pending_ && !--pending_) || ticks_ % 30 == 0) {
        const auto previous = session_->revision();
        auto status = session_->refresh(ticks_ % 200 == 0, hints_);
        hints_.clear();
        if (!status) {
            problems_->ChangeValue(text(status.error().message));
            problems_->SetForegroundColour(colour(Role::Error));
            watcher_.reset();
            return;
        }
        repaint |= previous != session_->revision();
    }
    if (repaint) update();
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
    if (!confirm(this, "Move " + text(from) + " to " + text(to) + "?\nUpdate these references on disk" +
                 users(*session_, from) + "\nScript strings require manual review.")) return;
    if (saveAffected(from, true) && report(session_->move(from, to))) selected_ = to;
    update();
}

void ResourceDesk::importFiles(const wxArrayString& files)
{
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
            if (kind != Kind::Script) show(file);
            else wxLaunchDefaultApplication(text(session_->absolute(file)));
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
    auto* page = active();
    if (id == wxID_CLOSE && !page) return false;
    if (id == wxID_COPY || id == wxID_CUT || id == wxID_PASTE || id == wxID_SELECTALL) {
        if (!page || wxWindow::FindFocus() != page->editor()) return false;
        if (id == wxID_COPY) page->editor()->Copy();
        if (id == wxID_CUT) page->editor()->Cut();
        if (id == wxID_PASTE) page->editor()->Paste();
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
            if (session_->problems().empty() || confirm(this, "Save All including unfinished documents with errors?"))
                report(session_->saveAll());
            break;
        case wxID_UNDO: report(session_->undo()); break;
        case wxID_REDO: report(session_->redo()); break;
        case wxID_FIND: case wxID_REPLACE: if (page) page->find(id == wxID_REPLACE); break;
        case Jump: if (page) page->goTo(); break;
        default: handled = false; break;
    }
    busy_ = false;
    if (handled) { session_->validate(); update(); }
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
} // namespace kit


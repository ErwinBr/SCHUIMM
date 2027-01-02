#include "DocumentPage.h"
#include "AnimationPanel.h"
#include "RigPanel.h"
#include "SheetPanel.h"
#include <wx/numdlg.h>
#include <wx/splitter.h>
#include <algorithm>
#include <wx/wrapsizer.h>

namespace kit {
using namespace schuimm::editor;
namespace {
struct Row final : wxTreeItemData {
    std::size_t index;
    std::string pointer;
    Row(std::size_t i, std::string p) : index(i), pointer(std::move(p)) {}
};
}

DocumentPage::DocumentPage(wxWindow* parent, Session& owner, std::shared_ptr<Document> document,
                           Preferences& prefs, std::function<void()> changed, std::function<void()> picked)
    : wxPanel(parent), doc(std::move(document)), session_(owner), changed_(std::move(changed)), prefs_(prefs.source),
      script_(classify(doc->path) == Kind::Script)
{
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* header = new wxBoxSizer(wxHORIZONTAL);
    if (!script_) {
        mode_ = new wxChoice(this, wxID_ANY);
        mode_->Append("Properties");
        mode_->Append("JSON");
        mode_->SetSelection(doc->model.supported ? 0 : 1);
        header->Add(mode_, 0, wxALIGN_CENTER_VERTICAL);
    } else {
        header->Add(new wxStaticText(this, wxID_ANY, "Script"), 0, wxALIGN_CENTER_VERTICAL);
    }
    position_ = new wxStaticText(this, wxID_ANY, "Ln 1   Col 1");
    header->Add(position_, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(gap));
    state_ = diagnostic(this, Role::Error, "");
    state_->SetWindowStyleFlag(wxST_ELLIPSIZE_END);
    header->Add(state_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(gap));
    header->Add(new wxButton(this, wxID_CLOSE, "Close", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT));
    layout->Add(header, 0, wxEXPAND | wxALL, FromDIP(gap));
    pages_ = new wxSimplebook(this, wxID_ANY);
    if (script_) {
        auto* split = new wxSplitterWindow(pages_, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxSP_LIVE_UPDATE);
        tree_ = new wxTreeCtrl(split, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTR_DEFAULT_STYLE | wxTR_SINGLE);
        source_ = new wxStyledTextCtrl(split, wxID_ANY);
        split->SetMinimumPaneSize(FromDIP(60));
        split->SplitVertically(tree_, source_, FromDIP(180));
        pages_->AddPage(split, "Script");
        tree_->Bind(wxEVT_TREE_SEL_CHANGED, [this](wxTreeEvent& e) {
            if (choosing_) return;
            const auto it = std::ranges::find(symbols_, e.GetItem());
            if (it != symbols_.end()) selectSymbol(static_cast<std::size_t>(it - symbols_.begin()));
        });
    } else {
        auto* properties = new wxPanel(pages_);
        auto* column = new wxBoxSizer(wxVERTICAL);
        tree_ = new wxTreeCtrl(properties, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxTR_DEFAULT_STYLE | wxTR_SINGLE);
        column->Add(tree_, 1, wxEXPAND);
        auto* buttons = new wxWrapSizer(wxHORIZONTAL);
        for (const auto& [title, action] : std::initializer_list<std::pair<const char*, Change>>{
                 {"Edit", Change::Set}, {"Add", Change::Append}, {"Remove", Change::Remove},
                 {"Up", Change::Up}, {"Down", Change::Down}, {"Set null", Change::Set}}) {
            auto* button = new wxButton(properties, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
            button->Bind(wxEVT_BUTTON, [this, action, clear = std::string_view(title) == "Set null"](wxCommandEvent&) {
                modify(action, clear);
            });
            buttons->Add(button, 0, wxRIGHT, FromDIP(gap));
        }
        column->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(gap));
        properties->SetSizer(column);
        tree_->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent&) { modify(Change::Set); });
        source_ = new wxStyledTextCtrl(pages_, wxID_ANY);
        const auto kind = classify(doc->path);
        auto edited = [this] { sync(); changed_(); };
        if (kind == Kind::Sheet) visual = new SheetPanel(pages_,owner,doc,edited,picked);
        else if (kind == Kind::Animation) visual = new AnimationPanel(pages_,owner,doc,edited,picked);
        else if (kind == Kind::Rig) visual = new RigPanel(pages_,owner,doc,prefs.visual,edited,picked);
        else if (visual::visualDocument(kind) || visual::definition(kind))
            visual = new VisualPanel(pages_,owner,doc,prefs.visual,visual::readScene,edited,picked);
        if (visual) {
            pages_->AddPage(visual,"Design");
            mode_->Insert("Design",0);
        }
        pages_->AddPage(properties, "Properties");
        pages_->AddPage(source_, "JSON");
        mode_->Bind(wxEVT_CHOICE,[this,picked=std::move(picked)](wxCommandEvent&) {
            if (visual && mode_->GetSelection() == 0) design();
            else showSource(mode_->GetSelection() == (visual ? 2 : 1));
            if (visual) picked();
        });
    }
    setupSource();
    layout->Add(pages_, 1, wxEXPAND);
    SetSizer(layout);
    if (visual && doc->model.supported && classify(doc->path)!=Kind::Game) design();
    else showSource(!doc->model.supported);
}

void DocumentPage::design()
{
    if (!visual || !doc->model.supported) { showSource(!doc->model.supported); return; }
    position_->Hide();
    mode_->SetSelection(0);
    pages_->SetSelection(0);
    sync();
    visual->resume();
}

void DocumentPage::focusProperty(const std::string& pointer)
{
    pendingProperty_ = pointer;
    rendered_.clear();
    showSource(false);
}

void DocumentPage::showSource(bool visible)
{
    if (script_) { sync(); source_->SetFocus(); return; }
    if (!doc->model.supported) visible = true;
    if (visual) visual->suspend();
    if (!visible && visual && visual->specialised() && pendingProperty_.empty()) pendingProperty_=visual->nodeKey();
    if (!visible && visual && !visual->specialised() && pendingProperty_.empty() && !visual->primary().empty()) {
        pendingProperty_ = visual->primary();
        rendered_.clear();
    }
    position_->Show(visible);
    const int index = (visual ? 1 : 0) + (visible ? 1 : 0);
    mode_->SetSelection(index);
    pages_->SetSelection(index);
    sync();
    if (visible) source_->SetFocus();
}

void DocumentPage::sync()
{
    const auto& a = doc->model;
    std::string status = doc->missing ? "File missing" : doc->conflict ? "External conflict" :
                         !a.syntax.empty() ? a.syntax : !a.supported ? "Unsupported version. Use JSON." : "";
    if (status.empty()) {
        const auto highest = session_.severity(doc->path);
        for (const auto& p : session_.problems()) {
            if (p.path != doc->path || p.severity != highest) continue;
            status = (p.severity == Severity::Error ? "Error: " :
                      p.severity == Severity::Warning ? "Warning: " : "Info: ") + p.message;
            break;
        }
    }
    state_->SetLabelText(text(status));
    state_->SetToolTip(text(status));
    if (utf8(source_->GetText()) != doc->text) {
        syncing_ = true;
        const int pos = source_->GetCurrentPos(), top = source_->GetFirstVisibleLine();
        source_->SetEOLMode(doc->text.contains("\r\n") ? wxSTC_EOL_CRLF :
                            doc->text.contains('\r') ? wxSTC_EOL_CR : wxSTC_EOL_LF);
        const bool locked = source_->GetReadOnly();
        if (locked) source_->SetReadOnly(false);
        source_->SetTextRaw(doc->text.c_str());
        if (locked) source_->SetReadOnly(true);
        if (script_) rendered_.clear();
        source_->GotoPos(std::min(pos, source_->GetTextLength()));
        source_->SetFirstVisibleLine(top);
        syncing_ = false;
    }
    if (script_) { renderScript(); return; }
    if (visual) visual->sync(source_->GetReadOnly());
    if (!a.supported) {
        mode_->SetSelection(visual ? 2 : 1);
        pages_->SetSelection(visual ? 2 : 1);
        return;
    }
    if (mode_->GetSelection() != (visual ? 1 : 0) || rendered_ == doc->text) return;
    rendered_ = doc->text;
    std::string selected;
    if (tree_->GetSelection().IsOk()) selected = static_cast<Row*>(tree_->GetItemData(tree_->GetSelection()))->pointer;
    if (!pendingProperty_.empty()) selected = std::exchange(pendingProperty_,{});
    tree_->Freeze();
    tree_->DeleteAllItems();
    std::vector<wxTreeItemId> rows;
    wxTreeItemId highlight;
    for (std::size_t i = 0; i < a.fields.size(); ++i) {
        const auto& f = a.fields[i];
        auto* data = new Row(i, f.pointer);
        wxString label = text(f.name);
        if (f.type == Value::Object) label += "  {…}";
        else if (f.type == Value::Array) label += "  […]";
        else label += "    " + text(doc->text.substr(f.begin, f.end - f.begin)).Left(120);
        rows.push_back(i ? tree_->AppendItem(rows[f.parent], label, -1, -1, data) :
                       tree_->AddRoot(text(category(classify(doc->path))), -1, -1, data));
        if (selected == f.pointer) highlight = rows.back();
    }
    tree_->Expand(rows.front());
    if (highlight.IsOk()) { tree_->SelectItem(highlight); tree_->EnsureVisible(highlight); }
    tree_->Thaw();
}

void DocumentPage::modify(Change action, bool setNull)
{
    if (source_->GetReadOnly()) return;
    auto item = tree_->GetSelection();
    if (!item.IsOk() || !doc->model.supported) return;
    const auto index = static_cast<Row*>(tree_->GetItemData(item))->index;
    if (rendered_ != doc->text || index >= doc->model.fields.size()) return;
    const auto& f = doc->model.fields.at(index);
    std::string value, key;
    if (setNull) value = "null";
    else if (action == Change::Set) {
        auto result = editValue(this, session_, *doc, index);
        if (!result) return;
        value = *result;
    } else if (action == Change::Append) {
        if (f.type == Value::Object) {
            key = utf8(wxGetTextFromUser("Property name", "Add property", "", this));
            if (key.empty()) return;
        }
        const auto group = f.pointer.empty() ? "/" + key : f.pointer;
        Kind picker = Kind::Other;
        for (auto k : {Kind::Room, Kind::Interface, Kind::Item, Kind::Script})
            if (group == "/" + registration(k) && classify(doc->path) == Kind::Game) picker = k;
        if (f.pointer == "/pages" || f.pointer == "/light_maps") picker = Kind::Image;
        if (f.pointer == "/spritesheets") picker = Kind::Sheet;
        if (f.pointer.ends_with("/animation_resources")) picker = Kind::Animation;
        if (picker != Kind::Other) {
            auto result = pickResource(this, session_.choices(picker), "Select resource");
            if (!result) return;
            value = quote(*result);
            if (f.pointer.empty()) value = "[" + value + "]";
        } else {
            std::string sample = "{}";
            if (group == "/fonts") sample = R"({"id":"font","file":"","size":16})";
            if (group == "/audio") sample = R"({"id":"sound","file":""})";
            if (group == "/cursors") sample = R"({"id":"cursor","image":"","hotspot":[0,0]})";
            if (f.pointer.empty() && sample != "{}") sample = "[" + sample + "]";
            value = utf8(wxGetTextFromUser("Initial JSON value", "Add", text(sample), this));
            if (value.empty()) return;
        }
    }
    auto status = session_.property(doc->path, index, action, value, key);
    if (!status) wxMessageBox(text(status.error().message), "Cannot edit property", wxOK | wxICON_ERROR, this);
    else { sync(); changed_(); }
}

void DocumentPage::navigate(const Problem& problem)
{
    showSource(true);
    if (problem.path != doc->path || !problem.hasTrustedLocation() ||
        (problem.revision && sourceRevision(doc->text) != problem.revision)) return;
    if (problem.line) {
        if (auto offset = sourceOffset(doc->text, problem)) {
            const int pos = static_cast<int>(*offset);
            source_->EnsureVisible(source_->LineFromPosition(pos));
            source_->GotoPos(pos);
            source_->SetSelection(pos, pos + static_cast<int>(problem.length));
        }
        return;
    }
    for (const auto& field : doc->model.fields) {
        if (!problem.pointer.empty() && field.pointer == problem.pointer) {
            source_->GotoPos(static_cast<int>(field.begin));
            source_->SetSelection(static_cast<int>(field.begin), static_cast<int>(field.end));
            return;
        }
    }
}

void DocumentPage::goTo()
{
    showSource(true);
    const auto line = wxGetNumberFromUser("Line number", "", "Go to Line", source_->GetCurrentLine() + 1,
                                          1, source_->GetLineCount(), this);
    if (line > 0) source_->GotoLine(static_cast<int>(line - 1));
}

} // namespace kit

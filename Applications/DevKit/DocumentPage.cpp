#include "DocumentPage.h"
#include <wx/numdlg.h>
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
void styleSource(wxStyledTextCtrl* view)
{
    view->StyleSetFont(wxSTC_STYLE_DEFAULT, font(*view, Style::Code));
    view->StyleSetBackground(wxSTC_STYLE_DEFAULT, wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW));
    view->StyleSetForeground(wxSTC_STYLE_DEFAULT, wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
    view->StyleClearAll();
    view->SetCaretForeground(wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT));
    view->SetSelBackground(true, colour(Role::Selection));
    view->SetSelForeground(true, wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT));
    view->StyleSetForeground(wxSTC_JSON_PROPERTYNAME, colour(Role::Modified));
    view->StyleSetForeground(wxSTC_JSON_STRING, colour(Role::Success));
    view->StyleSetForeground(wxSTC_JSON_NUMBER, colour(Role::Warning));
    view->StyleSetForeground(wxSTC_JSON_KEYWORD, colour(Role::Modified));
    view->StyleSetForeground(wxSTC_JSON_ERROR, colour(Role::Error));
    view->SetMarginWidth(0, view->TextWidth(wxSTC_STYLE_LINENUMBER, " 000000 "));
    view->Colourise(0, -1);
}
}

DocumentPage::DocumentPage(wxWindow* parent, Session& owner, std::shared_ptr<Document> document,
                           std::function<void()> changed)
    : wxPanel(parent), doc(std::move(document)), session_(owner), changed_(std::move(changed))
{
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* header = new wxBoxSizer(wxHORIZONTAL);
    mode_ = new wxChoice(this, wxID_ANY);
    mode_->Append("Properties");
    mode_->Append("JSON");
    mode_->SetSelection(doc->model.supported ? 0 : 1);
    header->Add(mode_, 0, wxALIGN_CENTER_VERTICAL);
    state_ = diagnostic(this, Role::Error, "");
    state_->SetWindowStyleFlag(wxST_ELLIPSIZE_END);
    header->Add(state_, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(gap));
    header->Add(new wxButton(this, wxID_CLOSE, "Close", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT));
    layout->Add(header, 0, wxEXPAND | wxALL, FromDIP(gap));
    pages_ = new wxSimplebook(this, wxID_ANY);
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
    source_->SetCodePage(wxSTC_CP_UTF8);
    source_->SetLexer(wxSTC_LEX_JSON);
    source_->SetKeyWords(0, "true false null");
    source_->SetUndoCollection(false);
    source_->SetUseTabs(false);
    source_->SetTabWidth(2);
    source_->SetMarginType(0, wxSTC_MARGIN_NUMBER);
    onAppearance(*source_, [view = source_] { styleSource(view); });
    source_->Bind(wxEVT_STC_CHANGE, [this](wxStyledTextEvent&) {
        if (syncing_) return;
        auto status = session_.edit(doc->path, utf8(source_->GetText()), true);
        if (!status) {
            sync();
            wxMessageBox(text(status.error().message), "Cannot edit", wxOK | wxICON_ERROR, this);
        }
        changed_();
    });
    source_->Bind(wxEVT_STC_CHARADDED, [this](wxStyledTextEvent& event) {
        const int line = source_->GetCurrentLine();
        if (event.GetKey() != '\n' || !line) return;
        auto before = source_->GetLine(line - 1);
        before.Trim();
        const int indent = source_->GetLineIndentation(line - 1) +
                           (before.EndsWith("{") || before.EndsWith("[") ? 2 : 0);
        source_->SetLineIndentation(line, indent);
        source_->GotoPos(source_->GetLineIndentPosition(line));
    });
    pages_->AddPage(properties, "Properties");
    pages_->AddPage(source_, "JSON");
    mode_->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { showSource(mode_->GetSelection() == 1); });
    layout->Add(pages_, 1, wxEXPAND);
    SetSizer(layout);
    showSource(!doc->model.supported);
}

void DocumentPage::showSource(bool visible)
{
    if (!doc->model.supported) visible = true;
    mode_->SetSelection(visible ? 1 : 0);
    pages_->SetSelection(visible ? 1 : 0);
    sync();
    if (visible) source_->SetFocus();
}

void DocumentPage::sync()
{
    const auto& a = doc->model;
    std::string status = doc->missing ? "File missing" : doc->conflict ? "External conflict" :
                         !a.syntax.empty() ? a.syntax : !a.supported ? "Unsupported version. Use JSON." : "";
    if (status.empty()) {
        for (const auto& p : session_.problems())
            if (p.path == doc->path) { status = p.message; break; }
    }
    state_->SetLabelText(text(status));
    state_->SetToolTip(text(status));
    if (utf8(source_->GetText()) != doc->text) {
        syncing_ = true;
        const int pos = source_->GetCurrentPos(), top = source_->GetFirstVisibleLine();
        source_->SetEOLMode(doc->text.find("\r\n") == doc->text.npos ? wxSTC_EOL_LF : wxSTC_EOL_CRLF);
        source_->SetTextRaw(doc->text.c_str());
        source_->GotoPos(std::min(pos, source_->GetTextLength()));
        source_->SetFirstVisibleLine(top);
        syncing_ = false;
    }
    if (!a.supported) {
        mode_->SetSelection(1);
        pages_->SetSelection(1);
        return;
    }
    if (mode_->GetSelection() == 1 || rendered_ == doc->text) return;
    rendered_ = doc->text;
    std::string selected;
    if (tree_->GetSelection().IsOk()) selected = static_cast<Row*>(tree_->GetItemData(tree_->GetSelection()))->pointer;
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
    auto item = tree_->GetSelection();
    if (!item.IsOk() || !doc->model.supported) return;
    const auto index = static_cast<Row*>(tree_->GetItemData(item))->index;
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
    if (problem.line) {
        source_->GotoPos(source_->PositionFromLine(problem.line - 1) + std::max(0, problem.column - 1));
        return;
    }
    for (const auto& field : doc->model.fields) {
        if (!problem.property.empty() && (field.pointer == problem.property || field.name == problem.property)) {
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

void DocumentPage::find(bool replace)
{
    showSource(true);
    term_ = wxGetTextFromUser("Find text", replace ? "Replace" : "Find", term_, this);
    if (term_.empty()) return;
    if (replace) {
        wxTextEntryDialog dialog(this, "Replace all occurrences with", "Replace All");
        if (dialog.ShowModal() != wxID_OK) return;
        auto value = text(doc->text);
        if (value.Replace(term_, dialog.GetValue())) {
            auto status = session_.edit(doc->path, utf8(value));
            if (!status) wxMessageBox(text(status.error().message), "Replace", wxOK | wxICON_ERROR, this);
            sync();
            changed_();
            return;
        }
    } else {
        const int end = source_->GetTextLength();
        int at = source_->FindText(source_->GetSelectionEnd(), end, term_, wxSTC_FIND_MATCHCASE);
        if (at < 0) at = source_->FindText(0, end, term_, wxSTC_FIND_MATCHCASE);
        if (at >= 0) {
            source_->GotoPos(at);
            source_->SetSelection(at, at + static_cast<int>(utf8(term_).size()));
            return;
        }
    }
    wxBell();
}
} // namespace kit

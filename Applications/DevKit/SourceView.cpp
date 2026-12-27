#include "DocumentPage.h"

#include <algorithm>
#include <wx/textdlg.h>

namespace kit {
using namespace schuimm::editor;
namespace {
int style(Ink ink) { return static_cast<int>(ink); }
std::string prefix(wxStyledTextCtrl& view, int end)
{
    int first = end;
    while (first > 0) {
        const int c = view.GetCharAt(first - 1);
        if (!(c == '.' || c == '_' || (c >= '0' && c <= '9') ||
              (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
        --first;
    }
    return utf8(view.GetTextRange(first, end));
}
}

void DocumentPage::setupSource()
{
    auto& view = *source_;
    view.SetCodePage(wxSTC_CP_UTF8);
    view.SetLexer(script_ ? wxSTC_LEX_CONTAINER : wxSTC_LEX_JSON);
    if (!script_) view.SetKeyWords(0, "true false null");
    view.SetUndoCollection(false);
    view.SetUseTabs(script_);
    view.SetMarginType(0, wxSTC_MARGIN_NUMBER);
    view.SetMarginWidth(1, 0);
    view.SetMarginType(2, wxSTC_MARGIN_SYMBOL);
    view.SetMarginMask(2, static_cast<int>(wxSTC_MASK_FOLDERS));
    view.SetMarginSensitive(2, true);
    view.SetAutomaticFold(wxSTC_AUTOMATICFOLD_SHOW | wxSTC_AUTOMATICFOLD_CLICK | wxSTC_AUTOMATICFOLD_CHANGE);
    view.AutoCompSetAutoHide(true);
    view.AutoCompSetMaxHeight(10);
    view.Bind(wxEVT_STC_CHANGE, [this](wxStyledTextEvent&) {
        if (syncing_) return;
        auto status = session_.edit(doc->path, utf8(source_->GetText()), true);
        if (!status) {
            sync();
            wxMessageBox(text(status.error().message), "Cannot edit", wxOK | wxICON_ERROR, this);
        }
        if (script_) {
            for (int i : {8, 9}) {
                source_->SetIndicatorCurrent(i);
                source_->IndicatorClearRange(0, source_->GetTextLength());
            }
        }
        changed_();
    });
    view.Bind(wxEVT_STC_CHARADDED, [this](wxStyledTextEvent& event) {
        const int key = event.GetKey();
        const int line = source_->GetCurrentLine();
        if (script_ && key == '(') signature();
        if (key == ')' && source_->CallTipActive()) source_->CallTipCancel();
        if (!line || key != (source_->GetEOLMode() == wxSTC_EOL_CR ? '\r' : '\n')) return;
        const auto before = source_->GetTextRange(source_->PositionFromLine(line - 1), source_->GetLineEndPosition(line - 1));
        if (script_) {
            const auto indentText = text(nextIndent(utf8(before)));
            if (!indentText.empty()) source_->AddText(indentText);
        } else {
            auto trimmed = before;
            trimmed.Trim();
            const int amount = source_->GetLineIndentation(line - 1) +
                               (trimmed.EndsWith("{") || trimmed.EndsWith("[") ? 2 : 0);
            source_->SetLineIndentation(line, amount);
            source_->GotoPos(source_->GetLineIndentPosition(line));
        }
    });
    view.Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { session_.endTyping(); e.Skip(); });
    view.Bind(wxEVT_STC_UPDATEUI, [this](wxStyledTextEvent&) { updateCaret(); });
    view.Bind(wxEVT_STC_AUTOCOMP_SELECTION, [this](wxStyledTextEvent& e) { session_.endTyping(); e.Skip(); });
    view.Bind(wxEVT_STC_AUTOCOMP_COMPLETED, [this](wxStyledTextEvent& e) { session_.endTyping(); e.Skip(); });
    view.Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_TAB && !source_->AutoCompActive() &&
            (e.ShiftDown() || source_->GetSelectionStart() != source_->GetSelectionEnd())) {
            indent(e.ShiftDown());
            return;
        }
        const int key = e.GetKeyCode();
        if (key == WXK_RETURN || (key >= WXK_LEFT && key <= WXK_DOWN) || e.CmdDown() || source_->GetSelectionStart() != source_->GetSelectionEnd())
            session_.endTyping();
        e.Skip();
    });
    onAppearance(view, [this] { refreshStyle(); });
}

void DocumentPage::refreshStyle()
{
    auto& v = *source_;
    auto code = font(v, Style::Code);
    code.SetPointSize(prefs_.points);
    v.StyleSetFont(wxSTC_STYLE_DEFAULT, code);
    const auto fg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT);
    const auto bg = wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOW);
    v.StyleSetBackground(wxSTC_STYLE_DEFAULT, bg);
    v.StyleSetForeground(wxSTC_STYLE_DEFAULT, fg);
    v.StyleClearAll();
    v.SetCaretForeground(fg);
    v.SetSelBackground(true, colour(Role::Selection));
    v.SetSelForeground(true, wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT));
    v.SetCaretLineBackground(colour(Role::Modified));
    v.SetCaretLineBackAlpha(32);
    v.SetCaretLineVisible(prefs_.current);
    v.StyleSetBackground(wxSTC_STYLE_BRACELIGHT, colour(Role::Selection));
    v.StyleSetForeground(wxSTC_STYLE_BRACELIGHT, wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHTTEXT));
    v.SetTabWidth(prefs_.tabs);
    v.SetIndent(script_ ? prefs_.tabs : 2);
    v.SetViewWhiteSpace(prefs_.whitespace ? wxSTC_WS_VISIBLEALWAYS : wxSTC_WS_INVISIBLE);
    v.SetWrapMode(prefs_.wrap ? wxSTC_WRAP_WORD : wxSTC_WRAP_NONE);
    v.SetMarginWidth(0, prefs_.numbers ? v.TextWidth(wxSTC_STYLE_LINENUMBER, " 000000 ") : 0);
    if (script_) {
        v.SetMarginWidth(2, prefs_.folding ? FromDIP(16) : 0);
        for (int i = wxSTC_MARKNUM_FOLDEREND; i <= wxSTC_MARKNUM_FOLDEROPEN; ++i)
            v.MarkerDefine(i, wxSTC_MARK_EMPTY);
        for (int i : {wxSTC_MARKNUM_FOLDER, wxSTC_MARKNUM_FOLDEREND})
            v.MarkerDefine(i, wxSTC_MARK_ARROW, fg, fg);
        for (int i : {wxSTC_MARKNUM_FOLDEROPEN, wxSTC_MARKNUM_FOLDEROPENMID})
            v.MarkerDefine(i, wxSTC_MARK_ARROWDOWN, fg, fg);
        if (!prefs_.folding) v.FoldAll(wxSTC_FOLDACTION_EXPAND);
        for (int i : {8, 9}) {
            v.IndicatorSetStyle(i, i == 8 ? wxSTC_INDIC_SQUIGGLE : wxSTC_INDIC_DOTS);
            v.IndicatorSetForeground(i, colour(i == 8 ? Role::Error : Role::Warning));
        }
        for (auto k : {Ink::Keyword, Ink::Declaration, Ink::Native}) v.StyleSetBold(style(k), true);
        for (auto k : {Ink::Keyword, Ink::Native, Ink::Type, Ink::Literal})
            v.StyleSetForeground(style(k), colour(Role::Modified));
        v.StyleSetForeground(style(Ink::Number), colour(Role::Warning));
        v.StyleSetForeground(style(Ink::Operator), colour(Role::Focus));
        v.StyleSetForeground(style(Ink::String), colour(Role::Success));
        v.StyleSetForeground(style(Ink::Comment), colour(Role::Disabled));
        v.StyleSetItalic(style(Ink::Comment), true);
    } else {
        v.StyleSetForeground(wxSTC_JSON_PROPERTYNAME, colour(Role::Modified));
        v.StyleSetForeground(wxSTC_JSON_STRING, colour(Role::Success));
        v.StyleSetForeground(wxSTC_JSON_NUMBER, colour(Role::Warning));
        v.StyleSetForeground(wxSTC_JSON_KEYWORD, colour(Role::Modified));
        v.StyleSetForeground(wxSTC_JSON_ERROR, colour(Role::Error));
        v.Colourise(0, -1);
    }
}

void DocumentPage::renderScript()
{
    const auto& info = doc->script;
    if (info.revision != sourceRevision(doc->text)) return;
    auto& v = *source_;
    if (rendered_ != doc->text || !tree_->GetRootItem().IsOk() || symbols_.size() != info.outline.size()) {
        rendered_ = doc->text;
        v.StartStyling(0);
        int last = 0;
        for (const auto& span : info.spans) {
            v.SetStyling(span.begin - last, 0);
            v.SetStyling(span.end - span.begin, style(span.ink));
            last = span.end;
        }
        v.SetStyling(v.GetTextLength() - last, 0);
        for (int i = 0; i < v.GetLineCount(); ++i) {
            const auto fold = info.folds.empty() ? FoldLine{} : info.folds[static_cast<std::size_t>(i)];
            v.SetFoldLevel(i, (wxSTC_FOLDLEVELBASE + std::min(fold.level, 2047)) |
                              (fold.header ? wxSTC_FOLDLEVELHEADERFLAG : 0));
        }
        choosing_ = true;
        tree_->Freeze();
        tree_->DeleteAllItems();
        symbols_.clear();
        const auto root = tree_->AddRoot("Outline");
        for (const auto& entry : info.outline) {
            const auto parent = entry.parent < 0 ? root : symbols_.at(static_cast<std::size_t>(entry.parent));
            symbols_.push_back(tree_->AppendItem(parent, text(entry.kind + "  " + entry.name)));
        }
        tree_->ExpandAll();
        tree_->Thaw();
        choosing_ = false;
    }
    for (int i : {8, 9}) {
        v.SetIndicatorCurrent(i);
        v.IndicatorClearRange(0, v.GetTextLength());
    }
    for (const auto& p : session_.problems()) {
        if (p.path != doc->path || p.severity == Severity::Info) continue;
        if (auto pos = sourceOffset(doc->text, p)) {
            v.SetIndicatorCurrent(p.severity == Severity::Error ? 8 : 9);
            v.IndicatorFillRange(static_cast<int>(*pos), static_cast<int>(std::max<std::size_t>(1, p.length)));
        }
    }
    updateCaret();
}

bool DocumentPage::selectSymbol(std::size_t index)
{
    if (index >= doc->script.outline.size() || doc->script.revision != sourceRevision(doc->text)) return false;
    const auto& symbol = doc->script.outline[index];
    source_->EnsureVisible(symbol.line - 1);
    source_->GotoPos(symbol.offset);
    source_->SetSelection(symbol.offset, symbol.offset + static_cast<int>(symbol.name.size()));
    source_->SetFocus();
    return true;
}

void DocumentPage::updateCaret()
{
    auto& v = *source_;
    const int pos = v.GetCurrentPos();
    const auto location = wxString::Format("Ln %d   Col %d", v.GetCurrentLine() + 1, v.GetColumn(pos) + 1);
    if (position_->GetLabel() != location) { position_->SetLabel(location); Layout(); }
    int brace = pos;
    auto bracket = [&](int at) {
        return at >= 0 && at < v.GetTextLength() && wxString("[](){}").Find(static_cast<wxChar>(v.GetCharAt(at))) != wxNOT_FOUND;
    };
    if (!bracket(brace)) --brace;
    if (bracket(brace)) v.BraceHighlight(brace, v.BraceMatch(brace));
    else v.BraceHighlight(-1, -1);
    if (!script_ || choosing_ || symbols_.size() != doc->script.outline.size()) return;
    const auto& items = doc->script.outline;
    auto next = std::upper_bound(items.begin(), items.end(), v.GetCurrentLine() + 1,
                                 [](int line, const Symbol& symbol) { return line < symbol.line; });
    if (next != items.begin()) {
        const auto id = symbols_[static_cast<std::size_t>(next - items.begin() - 1)];
        if (id != tree_->GetSelection()) {
            choosing_ = true;
            tree_->SelectItem(id);
            choosing_ = false;
        }
    }
}

void DocumentPage::complete()
{
    if (!script_) return;
    const auto typed = prefix(*source_, source_->GetCurrentPos());
    wxString options;
    for (const auto& candidate : suggestions(doc->script, typed)) {
        if (!options.empty()) options += " ";
        options += text(candidate);
    }
    if (!options.empty()) source_->AutoCompShow(static_cast<int>(typed.size()), options);
}

void DocumentPage::signature()
{
    if (!script_) return;
    int pos = source_->GetCurrentPos();
    if (pos && source_->GetCharAt(pos - 1) == '(') --pos;
    else pos = source_->WordEndPosition(pos, true);
    auto label = signatures(prefix(*source_, pos));
    if (label.empty()) {
        const auto start = source_->PositionFromLine(source_->GetCurrentLine());
        while (pos > start && source_->GetCharAt(pos - 1) != '(') --pos;
        if (pos > start) label = signatures(prefix(*source_, --pos));
    }
    if (!label.empty()) source_->CallTipShow(pos, text(label));
}

void DocumentPage::indent(bool out)
{
    if (source_->GetReadOnly()) return;
    showSource(true);
    int first = source_->LineFromPosition(source_->GetSelectionStart());
    int last = source_->LineFromPosition(source_->GetSelectionEnd());
    if (last > first && source_->PositionFromLine(last) == source_->GetSelectionEnd()) --last;
    auto value = doc->text;
    for (int line = last; line >= first; --line) {
        const auto pos = static_cast<std::size_t>(source_->PositionFromLine(line));
        if (!out) value.insert(pos, script_ ? "\t" : "  ");
        else if (value.substr(pos, 1) == "\t") value.erase(pos, 1);
        else if (!script_ && value.substr(pos, 2) == "  ") value.erase(pos, 2);
    }
    if (auto result = session_.edit(doc->path, std::move(value)); !result) {
        wxMessageBox(text(result.error().message), "Indent", wxOK | wxICON_ERROR, this);
        return;
    }
    sync();
    source_->SetSelection(source_->PositionFromLine(first), source_->GetLineEndPosition(last));
    changed_();
}

void DocumentPage::repeat(bool backwards)
{
    if (term_.empty()) { find(false); return; }
    showSource(true);
    const int end = source_->GetTextLength();
    const int start = backwards ? source_->GetSelectionStart() : source_->GetSelectionEnd();
    int at = source_->FindText(start, backwards ? 0 : end, term_, wxSTC_FIND_MATCHCASE);
    if (at < 0) at = source_->FindText(backwards ? end : 0, backwards ? 0 : end, term_, wxSTC_FIND_MATCHCASE);
    if (at < 0) { wxBell(); return; }
    source_->EnsureVisible(source_->LineFromPosition(at));
    source_->GotoPos(at);
    source_->SetSelection(at, at + static_cast<int>(utf8(term_).size()));
}

void DocumentPage::find(bool replace, bool all)
{
    showSource(true);
    wxTextEntryDialog search(this, "Find text", replace ? "Replace" : "Find", term_);
    if (search.ShowModal() != wxID_OK) return;
    term_ = search.GetValue();
    if (term_.empty()) return;
    if (!replace) { repeat(false); return; }
    wxTextEntryDialog dialog(this, all ? "Replace all occurrences with" : "Replace current or next occurrence with", "Replace");
    if (dialog.ShowModal() != wxID_OK) return;
    const auto term = utf8(term_);
    if (!doc->text.contains(term)) { wxBell(); return; }
    schuimm::Status status;
    if (all) {
        status = session_.replaceAll(doc->path, term, utf8(dialog.GetValue()));
    } else {
        if (source_->GetSelectedText() != term_) repeat(false);
        if (source_->GetSelectedText() != term_) return;
        auto value = doc->text;
        value.replace(static_cast<std::size_t>(source_->GetSelectionStart()), term.size(), utf8(dialog.GetValue()));
        status = session_.edit(doc->path, std::move(value));
    }
    if (!status) wxMessageBox(text(status.error().message), "Replace", wxOK | wxICON_ERROR, this);
    sync();
    changed_();
}
} // namespace kit
